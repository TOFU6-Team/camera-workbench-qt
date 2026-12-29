#pragma once

#include "video/VideoChannel.h"
#include "video/HttpRecording.h"
#include <QScopeGuard>
#include <QtEndian>
#include <qt_windows.h>
#include <fcntl.h>
#include <io.h>
#include "recording_mjpeg.h"

// Let the test executable supply either a silent JPEG preview or an exact
// prefix of a real MP4. The recorder exits abruptly at each chosen boundary.
constexpr auto recordingFixture = "TOFU6_TEST_RECORDING_PREFIX";
constexpr auto recordingGate = "TOFU6_TEST_RECORDING_GATE";
static int runRecordingFixture() {
    const auto args = QCoreApplication::arguments();
    if (args.contains("-version"))
        return 1;
    _setmode(_fileno(stdout), _O_BINARY);
    QFile pipe;
    if (!pipe.open(stdout, QIODevice::WriteOnly))
        return 2;
    if (args.contains("mp4") || args.contains("segment")) {
        if (qgetenv(recordingFixture) == "overflow") {
            const QByteArray block(1024 * 1024, 'x');
            for (int i = 0; i < 17; ++i)
                if (pipe.write(block) != block.size() || !pipe.flush())
                    break;
            return 0;
        }
        const auto prefix = QByteArray::fromHex(qgetenv(recordingFixture).mid(1));
        if (qEnvironmentVariableIsSet(recordingGate)) {
            const auto first = prefix.indexOf("mdat");
            const auto next = prefix.indexOf("moof", first) - 4;
            if (first < 0 || next <= first + 5)
                return 5;
            // Split the JPEG signature across pipe reads. Gate the next
            // two fragments so they arrive together only after Stop.
            pipe.write(prefix.left(first + 5));
            pipe.flush();
            QThread::msleep(30);
            pipe.write(prefix.mid(first + 5, next - first - 5));
            pipe.flush();
            QFile gate(qEnvironmentVariable(recordingGate));
            if (!gate.open(QIODevice::NewOnly | QIODevice::WriteOnly))
                return 6;
            gate.close();
            QElapsedTimer elapsed;
            elapsed.start();
            while (gate.exists() && elapsed.elapsed() < 2500)
                QThread::msleep(1);
            pipe.write(prefix.mid(next));
            pipe.flush();
            QThread::sleep(2);
            return 7;
        }
        pipe.write(prefix);
        pipe.flush();
        return 3;
    }
    QImage image(80, 48, QImage::Format_RGB32);
    image.fill(Qt::blue);
    if (!image.save(&pipe, "JPEG") || !pipe.flush())
        return 4;
    QThread::sleep(12);
    return 0;
}

static int checkRecordingFiles() {
    QTemporaryDir folder;
    REQUIRE(folder.isValid());
    QProcess encode;
    encode.setProcessEnvironment(media::toolEnvironment());
    encode.start(media::tool("ffmpeg"),
                 {"-nostdin", "-loglevel", "error", "-f", "lavfi", "-i", "color=black:s=80x48:r=25",
                  "-an", "-frames:v", "3", "-c:v", "mjpeg", "-threads", "1", "-movflags",
                  "+frag_keyframe+empty_moov+default_base_moof", "-f", "mp4", "pipe:1"});
    REQUIRE(encode.waitForFinished(8000) && encode.exitCode() == 0);
    const auto complete = encode.readAllStandardOutput();
    const int first = complete.indexOf("moof") - 4;
    const int data = complete.indexOf("mdat") - 4;
    const int second = complete.indexOf("moof", data) - 4;
    const int third = complete.indexOf("moof", second + 8) - 4;
    REQUIRE(first > 0 && data > first && second > data + 12 && third > second && complete.size() < 12000);
    QFile existing(folder.filePath("existing.mp4"));
    REQUIRE(existing.open(QIODevice::WriteOnly | QIODevice::NewOnly) && existing.write(complete) == complete.size());
    existing.close();

    const auto clear = qScopeGuard([] { qunsetenv(recordingFixture); });
    REQUIRE(qputenv(recordingFixture, "x"));
    int warnings = 0;
    QStringList saved;
    media::Channel channel;
    QObject::connect(&channel, &media::Channel::status, [&](const QString &, bool bad) { warnings += bad; });
    QObject::connect(&channel, &media::Channel::saved, [&](const QString &file) { saved << file; });
    REQUIRE(channel.start({media::Source::Demo, {}, 3}, QCoreApplication::applicationFilePath()));
    REQUIRE(waitFor([&] { return channel.ready(); }));
    const QList<QPair<QByteArray, QByteArray>> cases{
        {{}, {}}, {complete.left(first), {}}, {complete.left(data + 12), {}},
        {complete.left(second + 9), complete.left(second)}, {complete, complete}};
    for (const auto &test : cases) {
        warnings = 0;
        saved.clear();
        REQUIRE(qputenv(recordingFixture, "x" + test.first.toHex()));
        REQUIRE(channel.record(folder.path()));
        const auto path = channel.writingFile();
        REQUIRE(!path.isEmpty() && path != existing.fileName() && channel.lastMovie().isEmpty());
        QFile target(path);
        REQUIRE(target.exists() && !target.open(QIODevice::Append));
        const auto other = QDir::toNativeSeparators(existing.fileName());
        const auto active = QDir::toNativeSeparators(path);
        REQUIRE(!MoveFileExW(reinterpret_cast<LPCWSTR>(other.utf16()), reinterpret_cast<LPCWSTR>(active.utf16()),
                             MOVEFILE_REPLACE_EXISTING));
        REQUIRE(waitFor([&] { return !channel.recording(); }) && channel.ready() && channel.writingFile().isEmpty());
        if (test.second.isEmpty()) {
            REQUIRE(!target.exists() && warnings == 1 && saved.isEmpty() && channel.lastMovie().isEmpty());
        } else {
            REQUIRE(warnings == 0 && saved == QStringList{path} && channel.lastMovie() == path);
            REQUIRE(target.open(QIODevice::ReadOnly) && target.readAll() == test.second);
        }
        REQUIRE(existing.open(QIODevice::ReadOnly) && existing.readAll() == complete);
        existing.close();
    }
    channel.stop();
    channel.waitForStop(0);
    REQUIRE(QDir(folder.path()).entryList({"*.mp4"}).size() == 3);
    qInfo() << "PASS Windows empty and short MP4 cleanup, complete fragment recovery and replacement protection";

    // The child fixture supplies both pipes. No network request is made.
    const auto resetGate = qScopeGuard([] { qunsetenv(recordingGate); });
    REQUIRE(qputenv(recordingFixture, "x" + complete.toHex()));
    REQUIRE(channel.start({media::Source::Http, "http://127.0.0.1/camera", 3},
                          QCoreApplication::applicationFilePath()));
    REQUIRE(waitFor([&] { return channel.ready(); }));
    // At 25 fps the muxer's default is 512 ticks on its 12800 Hz clock.
    // Compare the entire file to catch edits outside the last duration.
    const auto duration = complete.indexOf("tfhd", second) + 12;
    const auto timestamp = complete.indexOf("tfdt", second) + 8;
    const auto codec = complete.indexOf("esds") + 21;
    const auto jpeg = complete.indexOf("mdat", second) + 4;
    REQUIRE(duration > second && duration + 4 < third && timestamp > second && timestamp + 8 < third);
    REQUIRE(codec > 20 && codec < first && complete.at(codec) == 0x6c && jpeg > second && jpeg < third);
    REQUIRE(qFromBigEndian<quint32>(complete.constData() + duration) == 512);
    REQUIRE(qFromBigEndian<quint64>(complete.constData() + timestamp) == 512);
    warnings = 0;
    REQUIRE(!channel.record(existing.fileName()) && warnings == 1 && !channel.recording());
    REQUIRE(existing.open(QIODevice::ReadOnly) && existing.readAll() == complete);
    existing.close();
    // A genuine MPEG-4 Part 2 stream shares the mp4v sample entry with
    // MJPEG. Even with independent draining its bytes must stay unchanged.
    encode.start(media::tool("ffmpeg"),
                 {"-nostdin", "-loglevel", "error", "-f", "lavfi", "-i", "color=black:s=80x48:r=25",
                  "-an", "-frames:v", "3", "-c:v", "mpeg4", "-g", "1", "-threads", "1", "-movflags",
                  "+frag_keyframe+empty_moov+default_base_moof", "-f", "mp4", "pipe:1"});
    REQUIRE(encode.waitForFinished(8000) && encode.exitCode() == 0);
    const auto otherVideo = encode.readAllStandardOutput();
    REQUIRE(otherVideo.contains("mp4v") && otherVideo.contains("mdat") && otherVideo.size() < 12000);
    REQUIRE(qputenv(recordingFixture, "x" + otherVideo.toHex()));
    warnings = 0;
    saved.clear();
    REQUIRE(channel.record(folder.path()));
    REQUIRE(waitFor([&] { return !channel.recording(); }) && warnings == 0 && saved.size() == 1);
    QFile unchanged(saved.first());
    REQUIRE(unchanged.open(QIODevice::ReadOnly) && unchanged.readAll() == otherVideo);
    unchanged.close();
    for (int i = 0; i < 3; ++i) {
        warnings = 0;
        saved.clear();
        REQUIRE(qputenv(recordingFixture, "x"));
        REQUIRE(channel.record(folder.path()));
        const auto file = channel.writingFile();
        channel.stopRecording();
        channel.stopRecording();
        REQUIRE(waitFor([&] { return !channel.recording(); }, 1500));
        REQUIRE(channel.ready() && warnings == 1 && saved.isEmpty() && !QFile::exists(file));
    }
    enum Case { Normal, Busy, Delayed, Stalled, VariableRate, OtherCodec, InvalidMarker, NoJpeg };
    for (const auto test : {Normal, Busy, Delayed, Stalled, VariableRate, OtherCodec, InvalidMarker, NoJpeg}) {
        auto input = complete;
        if (test == VariableRate)
            qToBigEndian<quint64>(513, input.data() + timestamp);
        if (test == OtherCodec)
            input[codec] = 0x20;
        if (test == InvalidMarker)
            input[jpeg] = 0;
        if (test == NoJpeg)
            input[data + 8] = 0;
        REQUIRE(qputenv(recordingFixture, "x" + input.toHex()));
        const bool stalled = test == Stalled || test == NoJpeg;
        auto expected = input.left(stalled ? second : third);
        if (test == Normal || test == Busy || test == Delayed)
            qToBigEndian<quint32>(1, expected.data() + duration);
        const auto gate = folder.filePath(QString("gate-%1").arg(int(test)));
        REQUIRE(qputenv(recordingGate, gate.toLocal8Bit()));
        warnings = 0;
        saved.clear();
        REQUIRE(channel.record(folder.path()));
        if (test == Busy) {
            // No event processing on the owner thread until Stop. The worker
            // must still capture the first fragment before releasing the rest.
            QElapsedTimer wait;
            wait.start();
            while (!QFileInfo::exists(gate) && wait.elapsed() < 2000)
                QThread::msleep(1);
            REQUIRE(QFileInfo::exists(gate));
            QThread::msleep(80);
        } else {
            REQUIRE(waitFor([&] { return QFileInfo::exists(gate); }));
            spin(40);
        }
        const auto file = channel.writingFile();
        channel.stopRecording();
        channel.stopRecording();
        if (test == Delayed) {
            // Keep processing timers while the next input is unavailable.
            // Once released the child sends two fragments; only one belongs.
            spin(115);
            REQUIRE(channel.recording());
        }
        if (!stalled)
            REQUIRE(QFile::remove(gate));
        REQUIRE(waitFor([&] { return !channel.recording(); }, 1000));
        REQUIRE(channel.ready() && !warnings && saved == QStringList{file});
        QFile closed(file);
        REQUIRE(closed.open(QIODevice::ReadOnly) && closed.readAll() == expected);
    }
    channel.stop();
    channel.waitForStop(0);
    qunsetenv(recordingGate);
    REQUIRE(qputenv(recordingFixture, "overflow"));
    for (const auto &program : {folder.filePath("missing.exe"), QCoreApplication::applicationFilePath()}) {
        media::HttpRecording job(nullptr, program, {"mp4"}, {}, media::toolEnvironment());
        job.start();
        const bool joined = job.wait(5000);
        if (!joined) {
            job.cancel();
            job.wait(1000);
        }
        REQUIRE(joined && job.failed);
        qsizetype size = 0;
        for (const auto &item : job.take())
            size += item.bytes.size();
        REQUIRE(size <= 16 * 1024 * 1024);
    }
    REQUIRE(qputenv(recordingFixture, "x"));
    QElapsedTimer lifetime;
    {
        media::Channel temporary;
        REQUIRE(temporary.start({media::Source::Http, "http://127.0.0.1/camera", 4},
                                QCoreApplication::applicationFilePath()));
        REQUIRE(waitFor([&] { return temporary.ready(); }));
        REQUIRE(temporary.record(folder.path()));
        lifetime.start();
    }
    REQUIRE(lifetime.elapsed() < 3000);
    qunsetenv(recordingFixture);
    REQUIRE(checkMjpegStopBoundary() == 0);
    qInfo() << "PASS Windows HTTP MPEG-4, busy owner, early stop, failed launch, bounded queue and active teardown";
    qInfo() << "PASS Windows MJPEG single pending frame, excess bytes discarded, stalled stop bounded";
    qInfo() << "PASS Windows MJPEG one-tick tail, unchanged variable timing, codec and marker mismatches";
    return 0;
}
