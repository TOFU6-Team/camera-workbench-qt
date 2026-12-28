#include "VideoPage.h"
#include "VideoChannel.h"

#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QImageReader>
#include <array>

namespace {
using media::Channel;
using media::Source;

// Filter strictly to a numeric loopback port. No device URL is accepted from the test runner.
int exercise(const QString &directory, quint16 port, bool allChannels = false) {
    const QString program = media::tool("ffmpeg");
    if (program.isEmpty() || directory.isEmpty() || !QDir().mkpath(directory)) {
        qWarning() << "FFmpeg or output directory unavailable";
        return 1;
    }
    const QString folder = QDir(directory).absolutePath();
    std::array<Channel, 16> channels;
    const int count = port ? 1 : (allChannels ? 16 : 4);
    const bool auth = port && qEnvironmentVariableIntValue("CAMERA_TEST_RTSP_AUTH") == 1;
    QString loopback = QString("rtsp://127.0.0.1:%1/camera").arg(port);
    if (auth) {
        const Source url{Source::Tcp, loopback + "?sample=local"};
        loopback = url.withCredentials("view@er", "stream@check").location;
    }
    const Source base{Source::Tcp, "rtsp://127.0.0.1/live?ch=1"};
    const auto encoded = base.withCredentials("old", "unused").withCredentials("view@er", "ab@%#/?'c");
    if (!encoded.valid() || !encoded.manifest().contains("view%40er:ab%40%25%23%2F%3F%27c@127.0.0.1") ||
        encoded.manifest().contains("unused") || !encoded.manifest().contains("?ch=1") ||
        base.withCredentials("new", "not\nvalid").valid())
        return 22;
    for (const QString &invalid :
         QStringList{"file:///example", "rtsp://a/a\nfile 'x'", "rtsp://a/x%0d", "rtsp://a:65536/test"}) {
        if (Source{Source::Tcp, invalid}.valid())
            return 2;
    }
    const Source exact{Source::Tcp, "rtsp://127.0.0.1:8554/live?alias=127.0.0.2"};
    if (!exact.matchesIPv4("127.0.0.1") || exact.matchesIPv4("127.0.0.2") ||
        exact.matchesIPv4("127.0.0.10") || exact.matchesIPv4("127.1") ||
        Source{Source::Demo, exact.location}.matchesIPv4("127.0.0.1") ||
        Source{Source::Http, "http://example.invalid/live"}.matchesIPv4("127.0.0.1"))
        return 14;
    Source privateStream{Source::Tcp, loopback + "?id=fixture"};
    if (privateStream.arguments(false).join(" ").contains("fixture"))
        return 19;
    privateStream.legacy = true;
    if (!privateStream.arguments(false).isEmpty() || !privateStream.arguments(true).isEmpty())
        return 20;
    QEventLoop wait;
    QTimer poll;
    QElapsedTimer elapsed, recording;
    QStringList snapshots;
#ifdef Q_OS_WIN
    constexpr bool extendsClip = false;
#else
    constexpr bool extendsClip = true;
#endif
    bool failed = false, repeated = false, checked = false;
    int before = 0;
    for (int i = 0; i < count; ++i) {
        auto &ch = channels[i];
        QObject::connect(&ch, &Channel::status, &wait, [&](const QString &message, bool warning) {
            if (warning) {
                failed = true;
                qWarning().noquote() << message;
            }
        });
        const Source src{port ? Source::Tcp : Source::Demo, port ? loopback : QString(), i + 1};
        if (src.arguments(true).join(" ").contains("127.0.0.1") ||
            src.arguments(false).join(" ").contains("127.0.0.1"))
            return 3;
        if (!ch.start(src, program))
            return 4;
    }
    elapsed.start();
    QObject::connect(&poll, &QTimer::timeout, &wait, [&] {
        if (failed || elapsed.elapsed() > 22000) {
            wait.exit(5);
            return;
        }
        for (int i = 0; i < count; ++i)
            if (!channels[i].ready())
                return;
        if (!recording.isValid()) {
            qInfo() << "First frame(s) after" << elapsed.elapsed() << "ms";
            before = channels[0].frameCount();
            for (int i = 0; i < count; ++i) {
                if (!port && i == 0) {
                    const auto action = channels[i].react(folder, true, 2);
                    const auto again = channels[i].react(folder, true, 2);
                    if (action.photo.isEmpty() || !action.started || !again.photo.isEmpty() ||
                        again.started || again.extended != extendsClip || !channels[i].automatic()) {
                        wait.exit(15);
                        return;
                    }
                    snapshots << action.photo;
                } else {
                    snapshots << channels[i].snapshot(folder);
                    if (!channels[i].record(folder)) {
                        wait.exit(6);
                        return;
                    }
                    const auto manual = channels[i].react(folder, false, 1);
                    if (manual.started || manual.extended || channels[i].automatic()) {
                        wait.exit(16);
                        return;
                    }
                    channels[i].cancelAlarm();
                }
            }
            recording.start();
        } else if (!port && !repeated && recording.elapsed() >= 1200) {
            const auto again = channels[0].react(folder, false, 2);
            repeated = true;
            if (again.started || again.extended != extendsClip || !channels[0].automatic())
                wait.exit(17);
        } else if (!port && !checked && recording.elapsed() >= 2400) {
            // The original two-second deadline has passed, but a renewed deadline has not.
            checked = extendsClip ? channels[0].recording() && channels[0].automatic()
                                  : !channels[0].automatic();
            if (!checked)
                wait.exit(18);
        } else if (recording.elapsed() >= (port ? 6000 : 3600)) {
            if (!port && channels[0].recording() && recording.elapsed() < 6500)
                return;
            for (int i = 0; i < count; ++i) {
                qInfo() << "Channel" << i + 1 << "frames" << channels[i].frameCount();
                const bool shouldBeRecording = port || i != 0;
                if (channels[i].recording() != shouldBeRecording || channels[i].frameCount() < 10) {
                    wait.exit(7);
                    return;
                }
            }
            wait.exit(port && channels[0].frameCount() - before < 47 ? 8 : 0);
        }
    });
    poll.start(40);
    const int result = wait.exec();
    poll.stop();
    for (int i = 0; i < count; ++i)
        channels[i].stop();
    for (int i = 0; i < count; ++i)
        channels[i].waitForStop(1800);
    if (result || failed)
        return result ? result : 9;
    for (int i = 0; i < count; ++i) {
        if (channels[i].lastMovie().isEmpty() ||
            QImageReader(snapshots.at(i)).read().size() != QSize(640, 360))
            return 10;
        if (allChannels) {
            QProcess check;
            check.start(program, {"-nostdin", "-v", "error", "-xerror", "-threads", "2", "-i",
                                  channels[i].lastMovie(), "-map", "0:v:0", "-f", "null", "-"});
            if (!check.waitForFinished(5000) || check.exitStatus() != QProcess::NormalExit ||
                check.exitCode() != 0) {
                qWarning() << "Video decode failed for channel" << i + 1 << check.readAllStandardError();
                return 21;
            }
        }
    }
    if (allChannels)
        qInfo() << "PASS 16 JPEG snapshots and full decoding of all 16 recordings";
    if (!port) {
        if (extendsClip)
            qInfo() << "PASS alarm IPv4 match, snapshot throttle, extension, auto-stop and manual recording";
        else
            qInfo() << "PASS alarm IPv4 match, snapshot throttle, fixed alarm deadline, auto-stop and manual recording";
    }
    // Seek into the newly recorded stream and decode it through the same local playback path.
    Channel playback;
    QEventLoop replay;
    QTimer::singleShot(6500, &replay, [&replay] { replay.exit(11); });
    QObject::connect(&playback, &Channel::frame, &replay, [&replay](const QImage &image) {
        replay.exit(image.size() == QSize(640, 360) ? 0 : 12);
    });
    if (!playback.start({Source::Local, channels[0].lastMovie(), 1, 350}, program))
        return 13;
    const int replayResult = replay.exec();
    playback.stop();
    playback.waitForStop(100);
    if (!replayResult)
        qInfo() << "PASS video preview, JPEG, fragmented MP4 and playback";
    return replayResult;
}
} // namespace

int VideoPage::selfTest(const QString &directory, bool allChannels) {
    return exercise(directory, 0, allChannels);
}

int VideoPage::rtspTest(const QString &directory, quint16 port) {
    return port ? exercise(directory, port) : 2;
}
