#pragma once

#include "video/VideoChannel.h"
#include <QScopeGuard>
#include <qt_windows.h>
#include <fcntl.h>
#include <io.h>

// Let the test executable supply either a silent JPEG preview or an exact
// prefix of a real MP4. The recorder exits abruptly at each chosen boundary.
constexpr auto recordingFixture = "TOFU6_TEST_RECORDING_PREFIX";
static int runRecordingFixture() {
    const auto args = QCoreApplication::arguments();
    if (args.contains("-version"))
        return 1;
    _setmode(_fileno(stdout), _O_BINARY);
    QFile pipe;
    if (!pipe.open(stdout, QIODevice::WriteOnly))
        return 2;
    if (args.contains("mp4") || args.contains("segment")) {
        const auto prefix = QByteArray::fromHex(qgetenv(recordingFixture).mid(1));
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
                  "-an", "-frames:v", "2", "-c:v", "mjpeg", "-threads", "1", "-movflags",
                  "+frag_keyframe+empty_moov+default_base_moof", "-f", "mp4", "pipe:1"});
    REQUIRE(encode.waitForFinished(8000) && encode.exitCode() == 0);
    const auto complete = encode.readAllStandardOutput();
    const int first = complete.indexOf("moof") - 4;
    const int data = complete.indexOf("mdat") - 4;
    const int second = complete.indexOf("moof", data) - 4;
    REQUIRE(first > 0 && data > first && second > data + 12 && complete.size() < 12000);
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
    return 0;
}
