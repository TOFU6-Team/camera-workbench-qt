#pragma once

#include <QBuffer>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtEndian>
#include <qt_windows.h>

// Feed the preview and recorder through two independent, local HTTP requests.
// Keep the stream open across Stop so FFmpeg cannot finish on server EOF.
static int checkMjpegStopBoundary() {
    QTemporaryDir folder;
    REQUIRE(folder.isValid());
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    REQUIRE(server.listen(QHostAddress::LocalHost, 0));
    const auto url = QString("http://127.0.0.1:%1/stream.mjpg").arg(server.serverPort());
    auto accept = [&]() -> QTcpSocket * {
        if (!waitFor([&] { return server.hasPendingConnections(); }, 5000))
            return nullptr;
        auto *peer = server.nextPendingConnection();
        QByteArray request;
        if (!waitFor([&] {
                request += peer->readAll();
                return request.contains("\r\n\r\n");
            }, 3000) || !request.startsWith("GET /stream.mjpg HTTP/"))
            return nullptr;
        peer->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        peer->write("HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n"
                    "Connection: close\r\n\r\n");
        return peer;
    };
    auto part = [](const QByteArray &jpeg) {
        return "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " + QByteArray::number(jpeg.size()) +
               "\r\n\r\n" + jpeg + "\r\n";
    };
    auto encode = [](const QImage &image) {
        QByteArray bytes;
        QBuffer output(&bytes);
        if (!output.open(QIODevice::WriteOnly) || !image.save(&output, "JPEG", 92))
            return QByteArray();
        return bytes;
    };
    QImage preview(80, 48, QImage::Format_RGB32);
    preview.fill(Qt::blue);
    const auto small = encode(preview);
    REQUIRE(!small.isEmpty());
    // Different, incompressible pictures so one sample is larger than QFile's
    // write buffer. FFmpeg copies the original JPEG packets into the MP4.
    QList<QByteArray> frames;
    QRandomGenerator noise(613);
    for (int i = 0; i < 6; ++i) {
        QImage picture(320, 192, QImage::Format_RGB32);
        for (int y = 0; y < picture.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(picture.scanLine(y));
            for (int x = 0; x < picture.width(); ++x)
                row[x] = noise.generate() | 0xff000000u;
        }
        const auto bytes = encode(picture);
        REQUIRE(bytes.size() > 32768 && !frames.contains(bytes));
        frames.append(bytes);
    }
    QStringList saved;
    int warnings = 0;
    media::Channel channel;
    QObject::connect(&channel, &media::Channel::saved, [&](const QString &path) { saved << path; });
    QObject::connect(&channel, &media::Channel::status, [&](const QString &, bool bad) { warnings += bad; });
    REQUIRE(channel.start({media::Source::Http, url, 5}, media::tool("ffmpeg")));
    auto *viewer = accept();
    REQUIRE(viewer);
    const auto sample = part(small);
    viewer->write(sample.repeated(64));
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, viewer, [=] {
        if (viewer->state() == QAbstractSocket::ConnectedState && viewer->bytesToWrite() < 65536)
            viewer->write(sample);
    });
    timer.start(40);
    REQUIRE(waitFor([&] { return channel.ready(); }));
    for (int count : {2, 4}) {
        saved.clear();
        REQUIRE(channel.record(folder.path()));
        const auto file = channel.writingFile();
        auto *peer = accept();
        REQUIRE(peer && peer != viewer && !file.isEmpty());
        // Break a header field, the blank-line delimiter, and the JPEG SOI
        // across writes. Coalesce the following samples in one write.
        const auto first = part(frames.first());
        const auto start = first.indexOf("\r\n\r\n") + 4;
        qsizetype sent = 0;
        for (auto edge : {first.indexOf("Length") + 3, start - 1, start + 1}) {
            REQUIRE(edge > sent && peer->write(first.mid(sent, edge - sent)) == edge - sent);
            peer->flush();
            spin(15);
            sent = edge;
        }
        auto body = first.mid(sent);
        qint64 preceding = 0;
        for (int i = 1; i < count; ++i)
            body += part(frames[i]);
        for (int i = 0; i < count - 2; ++i)
            preceding += frames[i].size();
        // Leave out the EOI and the final CRLF of the next part until Stop.
        const auto partial = part(frames[count]);
        body += partial.chopped(4);
        REQUIRE(peer->write(body) == body.size());
        peer->flush();
        // The fragmented muxer publishes sample N-1 only after receiving N.
        // Inspect the live handle size, not cached directory metadata.
        const auto local = QDir::toNativeSeparators(file);
        REQUIRE(waitFor([&] {
            const HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(local.utf16()), FILE_READ_ATTRIBUTES,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
                return false;
            LARGE_INTEGER length{};
            const bool available = GetFileSizeEx(h, &length);
            CloseHandle(h);
            return available && length.QuadPart > preceding + 8192 && !peer->bytesToWrite();
        }, 5000));
        REQUIRE(channel.recording() && peer->state() == QAbstractSocket::ConnectedState);
        channel.stopRecording();
        if (count == 4)
            channel.stopRecording();
        const auto late = partial.right(4) + part(frames[count + 1]);
        REQUIRE(peer->write(late) == late.size());
        peer->flush();
        REQUIRE(waitFor([&] { return !channel.recording(); }, 3000));
        REQUIRE(channel.ready() && !warnings && saved == QStringList{file} && channel.lastMovie() == file);
        QFile movie(file);
        REQUIRE(movie.open(QIODevice::ReadOnly));
        const auto bytes = movie.readAll();
        QList<QByteArray> samples;
        int fragments = 0;
        for (qsizetype pos = 0; pos < bytes.size();) {
            REQUIRE(bytes.size() - pos >= 8);
            const auto size = qFromBigEndian<quint32>(bytes.constData() + pos);
            REQUIRE(size >= 8 && size <= bytes.size() - pos);
            const auto type = bytes.mid(pos + 4, 4);
            if (type == "moof")
                ++fragments;
            if (type == "mdat")
                samples.append(bytes.mid(pos + 8, size - 8));
            pos += size;
        }
        REQUIRE(fragments == count && samples == frames.mid(0, count));
        qInfo() << "PASS Windows loopback MJPEG exact ordered samples, incomplete and late frames excluded"
                << count;
    }
    timer.stop();
    channel.stop();
    channel.waitForStop(1000);
    return 0;
}
