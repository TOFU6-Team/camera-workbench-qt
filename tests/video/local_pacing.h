#pragma once
#include "video/VideoChannel.h"

// A real local MP4 and the same optional-audio AVI path as Review::play.
static int checkLocalPacing() {
    using media::Source;
    const auto ffmpeg = media::tool("ffmpeg");
    QTemporaryDir folder;
    REQUIRE(!ffmpeg.isEmpty() && folder.isValid());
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
