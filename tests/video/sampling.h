#pragma once
#include "video/MediaReview.h"
#include <QTcpServer>
#include <QTcpSocket>

static bool chooseAcquisition(QWidget *source, bool accept, VideoPage *monitor = nullptr,
                              std::function<bool()> prepare = {}) {
    const bool linked = bool(prepare);
    bool shown = false;
    QTimer response;
    response.setSingleShot(true);
    QObject::connect(&response, &QTimer::timeout, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *interval = dialog->findChild<QSpinBox *>("videoAcquisitionSeconds");
        if (!interval)
            return dialog->reject();
        auto *setup = dialog->findChild<QCheckBox *>("videoAcquisitionPrepare");
        if (linked) {
            if (!setup || setup->isChecked())
                return dialog->reject();
            setup->click();
        } else if (setup)
            return dialog->reject();
        interval->setValue(0);
        shown = interval->value() == 1;
        interval->setValue(accept ? 1 : 6);
        dialog->findChild<QPushButton *>(accept ? "videoAcquisitionStart" : "videoAcquisitionCancel")
            ->click();
    });
    response.start(100);
    return (monitor ? monitor->toggleAcquisition(prepare) : context(source, "videoAcquisition")) && shown;
}

static QStringList collectedImages(const QString &directory) {
    const QDir base(directory);
    QDirIterator it(directory, {"*.jpg"}, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    QStringList paths;
    while (it.hasNext())
        paths.append(base.relativeFilePath(it.next()));
    paths.sort();
    return paths;
}

static bool collectionName(const QString &path, int channel) {
    const auto filename = QFileInfo(path).fileName();
    const auto prefix = QString("Ch%1_").arg(channel);
    const QString format = "yyyy-MM-dd-HH-mm-ss";
    const auto stamp = QDateTime::fromString(filename.mid(prefix.size(), format.size()), format);
    return stamp.isValid() &&
           path == QString("%1/Ch%2/collect/Ch%2_%3.jpg")
                       .arg(stamp.toString("yyyy-MM-dd"), QString::number(channel), stamp.toString(format));
}

#ifdef Q_OS_WIN
// Inspect the rendered camera strokes, not the tile's separate capture badge.
static bool captureInk(QWidget *tile, QColor expected) {
    auto *panel = hoverTools(tile);
    auto *snap = panel ? panel->findChild<QToolButton *>("btnFlowSnap") : nullptr;
    if (!snap || !snap->isVisible() || !snap->isEnabled() || snap->isCheckable())
        return false;
    const auto image = snap->grab().toImage();
    int strokes = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const auto color = image.pixelColor(x, y);
            // Pale video and the translucent toolbar can be close to white.
            // Count only the fully painted interior of the glyph strokes.
            if (color.rgb() == expected.rgb() && ++strokes >= 8)
                return true;
        }
    }
    return false;
}
#endif

static int checkCollectionFiles() {
    QTemporaryDir tmp, outside;
    REQUIRE(tmp.isValid() && outside.isValid());
    media::Channel source;
    REQUIRE(source.collect(tmp.path()).isEmpty());
    REQUIRE(source.start({media::Source::Demo, {}, 12}, media::tool("ffmpeg")));
    REQUIRE(waitFor([&] { return source.ready(); }));
    const auto root = tmp.filePath("photos");
    const auto first = source.collect(root);
    REQUIRE(collectionName(QDir(root).relativeFilePath(first), 12));
    REQUIRE(QImage(first).size() == QSize(640, 360));
    // Keep an altered first capture to detect overwrite, even when the next
    // request still holds the same JPEG data. A second boundary is harmless.
    QFile original(first);
    REQUIRE(original.open(QIODevice::Append) && original.write("retain") == 6);
    original.close();
    QStringList images{first};
    bool collision = false;
    for (int i = 0; i < 3 && !collision; ++i) {
        const auto file = source.collect(root);
        REQUIRE(!images.contains(file) && QImage(file).size() == QSize(640, 360));
        images.append(file);
        collision = QFileInfo(file).completeBaseName().count('_') == 2;
    }
    REQUIRE(collision && original.open(QIODevice::ReadOnly) && original.readAll().endsWith("retain"));
    original.close();
#ifndef Q_OS_WIN
    // Qt on Windows creates .lnk files here rather than POSIX directory links.
    const auto date = QDate::currentDate().toString("yyyy-MM-dd");
    const auto alias = tmp.filePath("root-alias");
    REQUIRE(QFile::link(outside.path(), alias) && source.collect(alias).isEmpty());
    for (const auto &part : {date, date + "/Ch12", date + "/Ch12/collect"}) {
        const auto link = tmp.filePath("nested/" + part);
        REQUIRE(QDir().mkpath(QFileInfo(link).absolutePath()));
        REQUIRE(QFile::link(outside.path(), link) && source.collect(tmp.filePath("nested")).isEmpty());
        REQUIRE(QFile::remove(link));
    }
    REQUIRE(QDir(outside.path()).isEmpty());
    const auto other = QDir(root).filePath(date + "/Ch13");
    REQUIRE(QDir().mkpath(other));
    REQUIRE(QFile::copy(first, outside.filePath("Ch13_outside.jpg")));
    REQUIRE(QFile::link(outside.path(), other + "/collect"));
    REQUIRE(QFile::link(first, QFileInfo(first).dir().filePath("Ch12_link.jpg")));
#endif
    source.stop();
    source.waitForStop(2000);
    media::Review review;
    review.resize(1000, 600);
    review.setFolder(root);
    review.show();
    auto *kind = review.findChild<QComboBox *>("playbackKind");
    auto *channel = review.findChild<QComboBox *>("playbackChannel");
    auto *table = review.findChild<QTableWidget *>();
    auto *search = review.findChild<QPushButton *>("playbackSearch");
    REQUIRE(kind && channel && table && search && search->isEnabled());
    kind->setCurrentIndex(kind->findData(2));
    search->click();
    REQUIRE(table->rowCount() == images.size());
    channel->setCurrentIndex(12);
    applyPendingPlaybackFilters(review);
    REQUIRE(table->rowCount() == images.size());
    for (int row = 0; row < table->rowCount(); ++row) {
        REQUIRE(images.contains(table->item(row, 0)->data(Qt::UserRole).toString()));
        table->setCurrentCell(row, 0);
        REQUIRE(waitFor([&] { return review.previewFrame().size() == QSize(640, 360); }));
    }
    channel->setCurrentIndex(13);
    applyPendingPlaybackFilters(review);
    REQUIRE(!table->rowCount() && review.previewFrame().isNull());
    kind->setCurrentIndex(kind->findData(0));
    qInfo() << "PASS collect paths, same-second collision, image decode, channel filter and playback";
    return 0;
}

// Use the actual context menu, dialog and a private screenshot directory.
static int checkSamplingControls() {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    QSettings().clear();
    QSettings().setValue("video/folder", tmp.path());
    REQUIRE(checkCollectionFiles() == 0);
    const auto files = [&] { return collectedImages(tmp.path()); };
    VideoPage page;
    page.resize(810, 540);
    page.show();
    spin(60);
    auto combo = [&](QString id) { return page.findChild<QComboBox *>(id); };
    auto button = [&](QString id) { return page.findChild<QPushButton *>(id); };
    auto tool = [&](QString id) { return page.findChild<QToolButton *>(id); };
    auto tile = [&](int ch) { return page.findChild<QWidget *>(QString("videoTile%1").arg(ch)); };
    tool("videoConfigure")->click();
    auto *period = combo("videoCheckInterval");
    auto *gap = combo("videoOpenInterval");
    REQUIRE(period->currentData().toInt() == 10 && gap->currentData().toInt() == 2000);
    for (int secs : {5, 8, 10, 30, 60, 0}) {
        period->setCurrentIndex(period->findData(secs));
        REQUIRE(period->currentIndex() >= 0 && QSettings().value("video/checkInterval").toInt() == secs);
    }
    for (int ms : {100, 300, 500, 1000, 2000, 3000, 5000, 0}) {
        gap->setCurrentIndex(gap->findData(ms));
        REQUIRE(gap->currentIndex() >= 0 && QSettings().value("video/openInterval").toInt() == ms);
    }
    bool rejected = false;
    QTimer::singleShot(50, &page, [&] {
        auto *batchRetry = page.findChild<QCheckBox *>("videoBatchRetry");
        batchRetry->click();
        auto *address = page.findChild<QLineEdit *>("videoBatchAddress1");
        address->setText("rtsp://127.0.0.1/not-connected");
        button("videoBatchStart")->click();
        rejected =
            !batchRetry->isChecked() && address->isVisible() && page.channelIdle(1) && page.channelIdle(2);
        button("videoBatchCancel")->click();
    });
    button("videoBatch")->click();
    REQUIRE(rejected && page.channelIdle(1) && page.channelIdle(2));
    gap->setCurrentIndex(gap->findData(1000));
    QList<qint64> starts;
    QElapsedTimer launchClock;
    const auto watch = QObject::connect(&page, &VideoPage::activity, [&](const QString &text) {
        if (text.contains("正在缓冲"))
            starts.append(launchClock.elapsed());
    });
    QTimer::singleShot(50, &page, [&] {
        page.findChild<QSpinBox *>("videoBatchCount")->setValue(3);
        page.findChild<QCheckBox *>("videoBatchDemo")->click();
        launchClock.start();
        button("videoBatchStart")->click();
    });
    button("videoBatch")->click();
    REQUIRE(!page.channelIdle(1) && !page.channelIdle(2) && !page.channelIdle(3));
    page.selectChannel(3);
    tool("videoEnd")->click();
    REQUIRE(page.channelIdle(3));
    REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull() && !page.previewFrame(2).isNull(); }));
    REQUIRE(waitFor([&] { return launchClock.elapsed() >= 2200; }));
    REQUIRE(starts.size() == 2 && starts[1] - starts[0] >= 900 && page.channelIdle(3));
    QObject::disconnect(watch);
    page.stopAll();
    page.selectChannel(1);
    tool("videoConfigure")->click();
    combo("videoMode")->setCurrentIndex(0);
    qInfo() << "PASS 8 opening intervals, 6 inspection periods, invalid address rollback, queue spacing and "
               "cancellation";
    REQUIRE(combo("videoTransport")->currentText() == "TCP");
    combo("videoTransport")->setCurrentIndex(1);
    REQUIRE(combo("videoMode")->currentIndex() == media::Source::Udp);
    REQUIRE(QSettings().value("video/transport").toString() == "UDP");
    for (const int ms : {500, 1000, 3000, 5000, 8000, 10000, 15000, 30000}) {
        auto *check = combo("videoCheckTime");
        check->setCurrentIndex(check->findData(ms));
        REQUIRE(check->currentData().toInt() == ms);
        media::Source source{media::Source::Udp, "rtsp://127.0.0.1/media"};
        source.networkTimeoutMs = check->currentData().toInt();
        const auto value = QByteArray::number(ms * 1000);
        REQUIRE(source.manifest().contains("rtsp_transport udp") &&
                source.manifest().contains("timeout " + value));
        source.mode = media::Source::Http;
        source.location = "http://127.0.0.1/local";
        REQUIRE(source.manifest().contains("rw_timeout " + value));
        source.mode = media::Source::Tcp;
        source.location = "rtsp://127.0.0.1/media";
        source.legacy = true;
        REQUIRE(source.arguments(false).contains(QString::fromLatin1(value)));
    }
    const QStringList flags{"fast_bilinear", "bicubic", "bilinear", "fast_bilinear"};
    auto *quality = combo("videoImageFlag");
    REQUIRE(quality && quality->count() == 4 && quality->itemText(3) == "最快速度");
    for (int i = 0; i < flags.size(); ++i) {
        quality->setCurrentIndex(i);
        REQUIRE(media::selectedImageFlag() == i);
        for (auto mode : {media::Source::Demo, media::Source::Local, media::Source::Http, media::Source::Tcp,
                          media::Source::Udp}) {
            media::Source src{mode, "rtsp://127.0.0.1/live"};
            src.imageFlag = quality->currentIndex();
            const auto args = src.arguments(false);
            REQUIRE(args.join(' ').contains("flags=" + flags[i]));
            const bool live = i == 3 && (mode == media::Source::Tcp || mode == media::Source::Udp);
            REQUIRE(args.contains("-thread_type:v") == live && args.contains("slice") == live);
            if (live)
                REQUIRE(args.indexOf("-thread_type:v") < args.indexOf("-i"));
            if (mode == media::Source::Local)
                REQUIRE(args.contains("-re"));
            src.audio = true;
            REQUIRE(src.arguments(false).contains("-max_interleave_delta") == live);
            const auto archive = src.arguments(true);
            src.replay = true;
            REQUIRE(!src.arguments(false).contains("slice"));
            REQUIRE(!src.arguments(false).contains("-max_interleave_delta"));
            src.imageFlag = 0;
            REQUIRE(src.arguments(true) == archive);
        }
    }
    {
        VideoPage restored;
        REQUIRE(restored.findChild<QComboBox *>("videoImageFlag")->currentIndex() == 3);
    }
    // Decode the exact same still through each FFmpeg playback path. No camera, audio or wall-clock race.
    const auto path = tmp.filePath("scaling.png");
    QImage pattern(1600, 900, QImage::Format_RGB32);
    for (int y = 0; y < pattern.height(); ++y) {
        auto *row = reinterpret_cast<QRgb *>(pattern.scanLine(y));
        for (int x = 0; x < pattern.width(); ++x)
            row[x] = qRgb((x * 47 + y) % 256, (y * 71 + x) % 256, (x * y) % 256);
    }
    REQUIRE(pattern.save(path));
    QList<QImage> scaled;
    for (int i = 0; i < flags.size(); ++i) {
        quality->setCurrentIndex(i);
        media::Channel playback;
        QObject::connect(&playback, &media::Channel::frame, [&](const QImage &f) { scaled.append(f); });
        REQUIRE(playback.start({media::Source::Local, path}, media::tool("ffmpeg")));
        REQUIRE(playback.source().imageFlag == i);
        REQUIRE(waitFor([&] { return !playback.active(); }));
        REQUIRE(scaled.size() == i + 1 && scaled.last().size() == QSize(1280, 720));
    }
    REQUIRE(scaled[0] != scaled[1] && scaled[1] != scaled[2] && scaled[0] != scaled[2]);
    REQUIRE(scaled[0] == scaled[3]);
    qInfo() << "PASS all four image flags, persisted choice, distinct FFmpeg scaling, live-only low delay";
    for (int px = 0; px <= 5; ++px) {
        combo("videoBorder")->setCurrentIndex(px);
        const auto pic = tile(1)->grab().toImage();
        REQUIRE((pic.pixelColor(pic.width() / 2, 0) == QColor("#65b8e2")) == (px > 0));
    }
    REQUIRE(QSettings().value("video/border").toInt() == 5 &&
            QSettings().value("video/checkTime").toInt() == 30000);
    REQUIRE(QSettings().value("video/imageFlag").toInt() == 3);
    button("videoCloseSettings")->click();
    page.openSource("rtsp://127.0.0.1/not-opened");
    REQUIRE(combo("videoMode")->currentIndex() == media::Source::Udp);
    combo("videoTransport")->setCurrentIndex(0);
    REQUIRE(combo("videoMode")->currentIndex() == media::Source::Tcp);
    combo("videoMode")->setCurrentIndex(3);
    button("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull(); }));
    int calls = 0;
    auto denied = [&] {
        ++calls;
        return false;
    };
    REQUIRE(chooseAcquisition(tile(1), false, &page, denied));
    REQUIRE(calls == 0);
    REQUIRE(chooseAcquisition(tile(1), true, &page, denied));
    REQUIRE(calls == 1 && !QSettings().contains("video/acquisitionInterval"));
    REQUIRE(chooseAcquisition(tile(1), false, &page));
    REQUIRE(chooseAcquisition(tile(1), false));
    REQUIRE(!QSettings().contains("video/acquisitionInterval") && files().isEmpty());
#ifdef Q_OS_WIN
    const QColor idle("#eef1f5"), orange("#ff9900");
    REQUIRE(waitFor([&] { return captureInk(tile(1), idle); }));
#endif
    QElapsedTimer captureClock;
    captureClock.start();
    REQUIRE(chooseAcquisition(tile(1), true));
    REQUIRE(files().isEmpty());
#ifdef Q_OS_WIN
    REQUIRE(waitFor([&] { return captureInk(tile(1), orange); }, 900));
#endif
    REQUIRE(waitFor([&] { return files().size() == 1; }, 2300));
    const auto firstCaptureMs = captureClock.elapsed();
    REQUIRE(firstCaptureMs >= 1000);
    REQUIRE(collectionName(files().first(), 1));
    dragTo(tile(1), centerOf(tile(4)));
#ifdef Q_OS_WIN
    REQUIRE(waitFor([&] { return captureInk(tile(4), orange); }, 1800));
#endif
    REQUIRE(waitFor([&] { return files().size() == 2; }, 2200));
    REQUIRE(collectionName(files().last(), 4));
    REQUIRE(captureClock.elapsed() >= 2000);
    qInfo() << "PASS delayed sampling from menu open (ms)" << firstCaptureMs << captureClock.elapsed();
    REQUIRE(context(tile(4), "videoAcquisition"));
#ifdef Q_OS_WIN
    REQUIRE(waitFor([&] { return captureInk(tile(4), idle); }));
#endif
    for (const auto &path : files())
        REQUIRE(QImage(tmp.filePath(path)).size() == QSize(640, 360));
    spin(1150);
    REQUIRE(files().size() == 2);
    REQUIRE(chooseAcquisition(tile(4), true, &page, [&] {
        ++calls;
        return true;
    }));
    REQUIRE(calls == 2);
    qInfo() << "PASS capture preparation checkbox: off by default, cancellation, denial, confirmed start";
    page.stopAcquisition();
    spin(1100);
    REQUIRE(files().size() == 2);
    REQUIRE(chooseAcquisition(tile(4), true));
    page.setPlayback(true);
    page.setPlayback(false);
    spin(1150);
    REQUIRE(files().size() == 2);
    REQUIRE(chooseAcquisition(tile(4), true));
    page.stopCurrent();
    REQUIRE(waitFor([&] { return page.channelIdle(4) && button("videoStart")->isEnabled(); }));
    tool("videoConfigure")->click();
    button("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(4).isNull(); }));
    spin(1150);
    REQUIRE(files().size() == 2);
#ifdef Q_OS_WIN
    REQUIRE(captureInk(tile(4), idle));
    page.selectChannel(2);
    tool("videoConfigure")->click();
    combo("videoMode")->setCurrentIndex(3);
    button("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(2).isNull(); }));
    page.selectChannel(4);
    REQUIRE(chooseAcquisition(tile(4), true));
    REQUIRE(waitFor([&] { return captureInk(tile(4), orange); }, 900));
    REQUIRE(clickFlow(tile(4), "btnFlowSnap"));
    const auto manual = QDir(tmp.path()).entryList({"CH04-*.jpg"}, QDir::Files);
    REQUIRE(manual.size() == 1 && QImage(tmp.filePath(manual.first())).size() == QSize(640, 360));
    QElapsedTimer phase;
    phase.start();
    REQUIRE(captureInk(tile(2), idle) && page.selectedChannel() == 4);
    REQUIRE(waitFor([&] { return captureInk(tile(4), idle); }, 2400));
    const auto firstPhase = phase.elapsed();
    REQUIRE(captureInk(tile(2), idle));
    REQUIRE(waitFor([&] { return captureInk(tile(4), orange); }, 2400));
    const auto secondPhase = phase.elapsed() - firstPhase;
    qInfo() << "Windows capture icon phases ms" << firstPhase << secondPhase;
    REQUIRE(secondPhase > 850);
    const auto timed = [&] {
        int total = 0;
        for (const auto &path : files())
            total += collectionName(path, 4);
        return total;
    };
    // There was one Ch4 capture before reopening. At least two more must
    // have been written by the timer, independently of the ordinary photo.
    REQUIRE(waitFor([&] { return timed() >= 3; }, 1500));
    page.stopAcquisition();
    REQUIRE(captureInk(tile(4), idle));
    REQUIRE(QDir(tmp.path()).entryList({"CH04-*.jpg"}).size() == 1);
    qInfo() << "PASS Windows capture icon blinks only on its channel, follows swaps, resets on stop and "
               "reopen, manual snapshot keeps timed capture running";
#endif
    page.stopAll();
    if (QCoreApplication::arguments().contains("--sampling")) {
        // A local HTTP camera sends decodable frames then stalls without closing TCP.
        QProcess encode;
        encode.start(media::tool("ffmpeg"), {"-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i",
                                             "testsrc2=size=320x180:rate=15", "-t", "9", "-an", "-c:v",
                                             "mpeg2video", "-f", "mpegts", "pipe:1"});
        REQUIRE(encode.waitForFinished(8000) && !encode.exitCode());
        const auto data = encode.readAllStandardOutput();
        REQUIRE(!data.isEmpty());
        QTcpServer server;
        REQUIRE(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &data] {
                socket->readAll();
                if (socket->property("sent").toBool())
                    return;
                socket->setProperty("sent", true);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: video/mp2t\r\nConnection: close\r\n\r\n");
                socket->write(data);
            });
        });
        page.selectChannel(1);
        QStringList events;
        const auto messages =
            QObject::connect(&page, &VideoPage::activity, [&](const QString &text) { events << text; });
        REQUIRE(
            page.playStream(QString("http://127.0.0.1:%1/live.ts").arg(server.serverPort()), {}, {}, true));
        REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull(); }));
        period->setCurrentIndex(period->findData(5));
        REQUIRE(waitFor([&] { return events.join(' ').contains("巡检发现"); }, 17500));
        REQUIRE(page.previewFrame(1).isNull() && events.join(' ').contains("后重连"));
        page.stopAll();
        QObject::disconnect(messages);
        qInfo() << "PASS local HTTP stalled-video inspection and scheduled reconnect";
    }
    QSettings().clear();
    qInfo() << "PASS scaling, network timeout, TCP/UDP defaults, borders, timed captures, swap, stop and "
               "replacement";
    return 0;
}
