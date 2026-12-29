#pragma once
#include "video/VideoChannel.h"
#include "video/PlaybackTools.h"
#include <QScopeGuard>
#include <QtEndian>
#include <fcntl.h>
#include <io.h>

// Send all four pictures in one pipe write. No dependency on FFmpeg scheduling.
static constexpr auto batchFixture = "TOFU6_TEST_PLAYBACK_BATCH";
static int writePlaybackBatch() {
    if (QCoreApplication::arguments().contains("-version")) {
        puts("ffmpeg version 8.0-test");
        return 0;
    }
    const bool avi = qgetenv(batchFixture) == "avi";
    QByteArray output;
    if (avi)
        output = QByteArray::fromHex("52494646ffffffff415649204c495354ffffffff6d6f7669");
    for (int level : {0, 80, 160, 240}) {
        QImage image(12, 12, QImage::Format_RGB32);
        image.fill(qRgb(level, level, level));
        QBuffer jpg;
        if (!jpg.open(QIODevice::WriteOnly) || !image.save(&jpg, "JPEG"))
            return 1;
        if (avi) {
            char size[4];
            qToLittleEndian<quint32>(quint32(jpg.size()), size);
            output += "00dc";
            output.append(size, 4);
        }
        output += jpg.data();
        if (avi && jpg.size() % 2)
            output += '\0';
    }
    _setmode(_fileno(stdout), _O_BINARY);
    return fwrite(output.constData(), 1, size_t(output.size()), stdout) == size_t(output.size()) ? 0 : 1;
}

static int checkPlaybackBatch(const QString &file) {
    const auto clear = qScopeGuard([] { qunsetenv(batchFixture); });
    for (bool audio : {false, true}) {
        for (bool cancel : {false, true}) {
            REQUIRE(qputenv(batchFixture, audio ? "avi" : "jpeg"));
            media::Channel channel;
            media::Source source{media::Source::Local, file};
            source.audio = audio;
            QList<int> seen;
            bool ended = false, natural = false;
            QObject::connect(&channel, &media::Channel::frame, [&](const QImage &image) {
                seen << qRed(image.pixel(0, 0));
                if (cancel && seen.size() == 2)
                    channel.stop();
            });
            QObject::connect(&channel, &media::Channel::ended, [&](bool normal) {
                ended = true;
                natural = normal;
            });
            REQUIRE(channel.start(source, QCoreApplication::applicationFilePath()));
            REQUIRE(waitFor([&] { return ended; }) && natural != cancel);
            channel.waitForStop(400);
            REQUIRE(seen.size() == (cancel ? 2 : 4));
            for (int i = 0; i < seen.size(); ++i)
                REQUIRE(qAbs(seen.at(i) - 80 * i) <= 2);
        }
    }
    qInfo() << "PASS Windows batched local JPEG and AVI frames in order, cancel during delivery";
    return 0;
}

static int checkToolCache(const QString &folder) {
    using namespace media::playback;
    ToolCache cache;
    const auto path = folder + "/test player.exe";
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly) && file.write("A", 1) == 1);
    file.close();
    QList<QStringList> calls;
    auto current = [&](const QStringList &args) {
        calls << args;
        return QByteArray("ffmpeg version 8.0-test");
    };
    // Opening a network preview and then a recording share the probe.
    REQUIRE(!cache.lookup(path, current).legacy && cache.lookup(path, current).burst);
    const QStringList combined{"-hide_banner", "-loglevel", "error", burstOption, initialBurst, "-version"};
    REQUIRE(calls.size() == 1 && calls.first() == combined);
    REQUIRE(file.open(QIODevice::Append) && file.write("B", 1) == 1);
    file.close();
    auto old = [&](const QStringList &args) {
        calls << args;
        return args.size() == 1 ? QByteArray("ffmpeg version n4.4") : QByteArray{};
    };
    REQUIRE(cache.lookup(path, old).legacy && !cache.lookup(path, old).burst);
    REQUIRE(calls.size() == 3 && calls.at(1) == combined && calls.at(2) == QStringList{"-version"});
    auto failed = [&](const QStringList &args) {
        calls << args;
        return QByteArray("unavailable");
    };
    REQUIRE(!cache.lookup(path + ".other", failed).burst);
    REQUIRE(cache.lookup(path + ".other", current).burst && calls.size() == 6);
    auto noBurst = [](const QStringList &args) {
        return args.size() == 1 ? QByteArray("ffmpeg version 5.1") : QByteArray{};
    };
    const auto v5 = cache.lookup(path + ".v5", noBurst);
    REQUIRE(!v5.legacy && !v5.burst);
    qInfo() << "PASS Windows shared preview and playback probe, legacy fallback, file replacement and retry";
    return 0;
}

// A real local MP4 and the same optional-audio AVI path as Review::play.
static int checkLocalPacing() {
    using media::Source;
    const auto ffmpeg = media::tool("ffmpeg");
    QTemporaryDir folder;
    REQUIRE(!ffmpeg.isEmpty() && folder.isValid());
    REQUIRE(checkToolCache(folder.path()) == 0);
    const auto file = folder.filePath("local pacing.mp4");
    const QString option = "-readrate_initial_burst";
    QProcess tool;
    tool.setProcessEnvironment(media::toolEnvironment());
    tool.start(ffmpeg, {"-hide_banner", "-h", "full"});
    REQUIRE(tool.waitForFinished(8000) && tool.exitCode() == 0);
    const bool supported = tool.readAllStandardOutput().contains("-readrate_initial_burst ");
    tool.start(ffmpeg, {"-nostdin", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc2=size=160x90:rate=25",
                        "-an", "-frames:v", "50", "-c:v", "mjpeg", "-threads", "1", "-q:v", "3", file});
    REQUIRE(tool.waitForFinished(8000) && tool.exitCode() == 0);

    REQUIRE(checkPlaybackBatch(file) == 0);
    Source source{Source::Local, file};
    source.audio = true;
    REQUIRE(!source.arguments(false).contains(option));
    int frames = 0, ends = 0;
    qint64 last = 0;
    bool natural = false, warning = false;
    media::Channel channel;
    QObject::connect(&channel, &media::Channel::status, [&](const QString &, bool bad) { warning |= bad; });
    QObject::connect(&channel, &media::Channel::frame, [&](const QImage &) {
        ++frames;
        last = channel.playbackMs();
    });
    QObject::connect(&channel, &media::Channel::ended, [&](bool clean) {
        natural = clean;
        ++ends;
    });
    REQUIRE(channel.start(source, ffmpeg));
    const auto args = channel.source().arguments(false);
    REQUIRE(args.contains("-re") && args.contains(option) == supported);
    REQUIRE(waitFor([&] { return ends == 1; }) && natural && !warning && frames == channel.frameCount());
    REQUIRE(frames > 1);
    if (supported) {
        // At 25 fps the last PTS is 1960 ms. The default burst ends near 1460 ms.
        REQUIRE(args.value(args.indexOf(option) + 1) == "0.001" && last >= 1650);
        for (double rate : {.5, 2.}) {
            source.rate = rate;
            source.offsetMs = 1480;
            frames = ends = 0;
            REQUIRE(channel.start(source, ffmpeg));
            const auto seek = channel.source().arguments(false);
            REQUIRE(seek.contains(option) && seek.contains("-readrate") &&
                    seek.value(seek.indexOf("-readrate") + 1).toDouble() == rate);
            REQUIRE(waitFor([&] { return ends == 1; }) && natural && !warning && frames > 1);
        }
    }
    source.singleFrame = true;
    source.audio = false;
    source.rate = 1.;
    source.offsetMs = 1999;
    source.limitInitialBurst = true; // Cannot carry over a previous player's resolved capability.
    frames = ends = 0;
    REQUIRE(channel.start(source, ffmpeg));
    REQUIRE(!channel.source().limitInitialBurst && !channel.source().arguments(false).contains(option));
    REQUIRE(waitFor([&] { return ends == 1; }) && natural && !warning && frames == 1 && last == 1999);
    Source demo{Source::Demo};
    demo.limitInitialBurst = true;
    REQUIRE(demo.arguments(true).contains(option) && !demo.arguments(false).contains(option) &&
            !demo.arguments(true, 0, 3).contains(option));
    for (auto mode : {Source::Tcp, Source::Udp, Source::Http}) {
        Source live{mode};
        live.limitInitialBurst = true;
        REQUIRE(!live.arguments(false).contains(option) && !live.arguments(true).contains(option));
    }
    qInfo() << "PASS Windows local playback pacing, seek and single frame, burst control supported" << supported;
    return 0;
}
