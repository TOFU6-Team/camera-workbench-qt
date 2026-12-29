#pragma once
#include "video/VideoDrop.h"
#ifdef Q_OS_WIN
#include "desk/AlarmQueue.h"
#endif

static QPoint centerOf(QWidget *widget) {
    return widget->mapToGlobal(widget->rect().center());
}

static void mouseAt(QWidget *widget, QEvent::Type type, const QPoint &global) {
    QMouseEvent event(type, widget->mapFromGlobal(global), global,
                      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, {});
    QApplication::sendEvent(widget, &event);
}

static void dragTo(QWidget *source, const QPoint &dest, bool escape = false) {
    mouseAt(source, QEvent::MouseButtonPress, centerOf(source));
    mouseAt(source, QEvent::MouseMove, dest);
    if (escape) {
        QKeyEvent cancel(QEvent::KeyPress, Qt::Key_Escape, {});
        QApplication::sendEvent(source, &cancel);
    }
    mouseAt(source, QEvent::MouseButtonRelease, dest);
    spin(50);
}

static bool dropFile(QWidget *target, const QList<QUrl> &urls) {
    QMimeData mime;
    mime.setUrls(urls);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF point = target->rect().center();
#else
    const QPoint point = target->rect().center();
#endif
    QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, {});
    QApplication::sendEvent(target, &enter);
    if (!enter.isAccepted())
        return false;
    QDropEvent drop(point, Qt::CopyAction, &mime, Qt::LeftButton, {});
    QApplication::sendEvent(target, &drop);
    return drop.isAccepted();
}

// Offscreen Qt has no native drag manager. Exercise the real tree selection and
// model MIME data separately from the access dialog exercised in paired.cpp.
static int checkTreeDrop(VideoPage &page) {
    QTreeWidget tree(&page);
    tree.setObjectName("deviceTree");
    auto *item = new QTreeWidgetItem(&tree, {"test"});
    item->setData(0, Qt::UserRole, qlonglong(456));
    tree.setCurrentItem(item);
    std::unique_ptr<QMimeData> data(tree.model()->mimeData({tree.currentIndex()}));
    REQUIRE(data && media::droppedProfile(&page, &tree, data.get()) == 456);
    REQUIRE(!media::droppedProfile(&page, nullptr, data.get()));
    QWidget other;
    REQUIRE(!media::droppedProfile(&other, &tree, data.get()));
    tree.setObjectName("other");
    REQUIRE(!media::droppedProfile(&page, &tree, data.get()));
    tree.setObjectName("deviceTree");
    item->setDisabled(true);
    REQUIRE(!media::droppedProfile(&page, &tree, data.get()));
    item->setDisabled(false);
    item->setData(0, Qt::UserRole, qlonglong(0));
    REQUIRE(!media::droppedProfile(&page, &tree, data.get()));
    item->setData(0, Qt::UserRole, qlonglong(456));
    new QTreeWidgetItem(item, {"child"});
    REQUIRE(!media::droppedProfile(&page, &tree, data.get()));
    auto *parent = new QTreeWidgetItem(&tree, {"camera"}, media::CameraRow);
    parent->setData(0, Qt::UserRole, 456);
    auto *child = new QTreeWidgetItem(parent, {"sub"}, media::SubStreamRow);
    child->setData(0, Qt::UserRole, 123);
    tree.setCurrentItem(child);
    std::unique_ptr<QMimeData> sub(tree.model()->mimeData({tree.currentIndex()}));
    REQUIRE(!media::droppedProfile(&page, &tree, sub.get()));
    child->setData(0, Qt::UserRole, 456);
    int stream = -1;
    REQUIRE(media::droppedProfile(&page, &tree, sub.get(), &stream) == 456 && stream == 1);
    return 0;
}

#ifdef Q_OS_WIN
static QWidget *hoverTools(QWidget *tile) {
    const QPoint point(tile->width() - 8, 8);
    const auto global = tile->mapToGlobal(point);
    QEnterEvent enter(point, point, global);
    QApplication::sendEvent(tile, &enter);
    QMouseEvent move(QEvent::MouseMove, point, global, Qt::NoButton, Qt::NoButton, {});
    QApplication::sendEvent(tile, &move);
    auto *panel = tile->findChild<QWidget *>("flowPanel");
    return panel && panel->isVisible() ? panel : nullptr;
}

static bool clickFlow(QWidget *tile, const char *id, const std::function<void()> &between = {}) {
    auto *tools = hoverTools(tile);
    auto *button = tools ? tools->findChild<QToolButton *>(id) : nullptr;
    if (!button || !button->isVisible() || !button->isEnabled() || !tile->rect().contains(tools->geometry()))
        return false;
    const auto where = centerOf(button);
    mouseAt(button, QEvent::MouseButtonPress, where);
    if (between)
        between();
    mouseAt(button, QEvent::MouseButtonRelease, where);
    return true;
}

static int checkWindowsFlow(VideoPage &page, const QDir &base) {
    auto *one = page.findChild<QWidget *>("videoTile1");
    auto *two = page.findChild<QWidget *>("videoTile2");
    REQUIRE(one && two && page.selectedChannel() == 2);
    auto *panel = hoverTools(one);
    REQUIRE(panel && page.selectedChannel() == 2);
    auto *sound = panel->findChild<QToolButton *>("btnFlowSound");
    auto *record = panel->findChild<QToolButton *>("btnFlowVideo");
    auto *alarmRecord = page.findChild<QCheckBox *>("videoAlarmMovie");
    REQUIRE(sound && !sound->isEnabled() && record && record->isEnabled() && alarmRecord);
    const QStringList controls{"btnCalcEnergy", "btnFlowAlarmImage", "btnFlowSnap", "btnFlowVideo",
                               "btnVideoRate", "btnFlowSound", "btnFlowClose"};
    QRegion occupied;
    int previous = -1;
    for (const auto &id : controls) {
        auto *button = panel->findChild<QToolButton *>(id);
        REQUIRE(button && button->isVisible() && button->x() > previous &&
                panel->rect().contains(button->geometry()) && !occupied.intersects(button->geometry()));
        occupied += button->geometry();
        previous = button->x();
    }
    REQUIRE(clickFlow(one, "btnCalcEnergy") && clickFlow(one, "btnVideoRate"));
    auto *marker = panel->findChild<QToolButton *>("btnCalcEnergy");
    auto *rate = one->findChild<QLabel *>("videoPreviewRate");
    REQUIRE(marker && marker->isChecked() && rate && waitFor([&] {
        return rate->isVisible() && rate->text().endsWith(" kB/s") &&
               rate->text().section(' ', 0, 0).toDouble() > 0;
    }));
    REQUIRE(hoverTools(two) && !marker->isChecked() && !two->findChild<QLabel *>("videoPreviewRate"));
    REQUIRE(hoverTools(one) && marker->isChecked() && one->rect().contains(rate->geometry()));
    if (const auto dir = qEnvironmentVariable("CAMERA_UI_OUTPUT"); !dir.isEmpty()) {
        REQUIRE(QDir().mkpath(dir) && page.grab().save(QDir(dir).filePath("windows-flow-panel.png")));
    }
    REQUIRE(clickFlow(one, "btnCalcEnergy") && !marker->isChecked() &&
            clickFlow(one, "btnVideoRate") && !rate->isVisible());
    page.selectChannel(2);
    alarmRecord->setChecked(true);
    REQUIRE(!record->isEnabled() && !clickFlow(one, "btnFlowVideo"));
    alarmRecord->setChecked(false);
    REQUIRE(record->isEnabled());
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(one, &leave);
    REQUIRE(!panel->isVisible());
    page.setDragGuard([] { return false; });
    REQUIRE(!clickFlow(one, "btnFlowSnap") && !clickFlow(one, "btnFlowClose"));
    page.setDragGuard([] { return true; });
    QApplication::sendEvent(one, &leave);
    REQUIRE(clickFlow(one, "btnFlowSnap") && page.selectedChannel() == 1 &&
            base.entryList({"CH01-*.jpg"}).size() == 1 && base.entryList({"CH02-*.jpg"}).isEmpty());
    REQUIRE(clickFlow(one, "btnFlowSnap", [&] { page.selectChannel(2); }));
    REQUIRE(page.selectedChannel() == 2 && base.entryList({"*.jpg"}).size() == 1);
    // A busy linked camera locks movement between channels. It must not block
    // the active tile's local checks, nor permit closing or reconnecting it.
    page.setDragGuard([] { return false; });
    REQUIRE(page.selectedChannel() == 2 && hoverTools(two));
    auto *close = panel->findChild<QToolButton *>("btnFlowClose");
    auto *alarm = panel->findChild<QToolButton *>("btnFlowAlarmImage");
    REQUIRE(close && !close->isEnabled() && !sound->isEnabled() && alarm && alarm->isEnabled() &&
            marker->isEnabled() && record->isEnabled());
    REQUIRE(clickFlow(two, "btnCalcEnergy") && marker->isChecked() && clickFlow(two, "btnVideoRate"));
    REQUIRE(clickFlow(two, "btnFlowSnap") && base.entryList({"CH02-*.jpg"}).size() == 1 &&
            page.selectedChannel() == 2 && !clickFlow(two, "btnFlowClose"));
    alarmRecord->setChecked(true);
    REQUIRE(!record->isEnabled() && !clickFlow(two, "btnFlowVideo"));
    alarmRecord->setChecked(false);
    REQUIRE(clickFlow(two, "btnCalcEnergy") && clickFlow(two, "btnVideoRate"));
    REQUIRE(!clickFlow(one, "btnFlowSnap") && !clickFlow(one, "btnFlowVideo") &&
            page.selectedChannel() == 2 && base.entryList({"CH01-*.jpg"}).size() == 1);
    page.selectChannel(1);
    QStackedWidget owner;
    auto *list = new QTableWidget(0, 2);
    owner.addWidget(list);
    AlarmQueue queue(list, &owner);
    QObject::connect(&queue, &AlarmQueue::prepend, list, [list](const QString &message) {
        list->insertRow(0);
        list->setItem(0, 0, new QTableWidgetItem);
        list->setItem(0, 1, new QTableWidgetItem(message));
    });
    QObject::connect(&page, &VideoPage::showChannelAlarmImage, &queue, &AlarmQueue::showChannel);
    QImage image(64, 48, QImage::Format_RGB32);
    image.fill(Qt::blue);
    queue.append("first", 101, 1, "sample", image);
    queue.append("second", 102, 2, "sample", image);
    REQUIRE(waitFor([&] { return list->rowCount() == 2; }));
    auto *window = owner.findChild<QDialog *>("alarmImageWindow");
    REQUIRE(clickFlow(one, "btnFlowAlarmImage") && window && window->isVisible() &&
            window->property("eventId").toInt() == 101 && !window->property("following").toBool());
    queue.append("newer", 103, 2, "sample", image);
    REQUIRE(waitFor([&] { return list->rowCount() == 3; }) && window->property("eventId").toInt() == 101);
    queue.showChannel(3);
    REQUIRE(!window->property("eventId").isValid());
    queue.showLatest();
    REQUIRE(window->property("eventId").toInt() == 103 && window->property("following").toBool());
    window->close();
    page.setDragGuard([] { return true; });
    REQUIRE(hoverTools(two));
    page.setPlayback(true);
    REQUIRE(!panel->isVisible());
    page.setPlayback(false);
    page.selectChannel(1);
    page.setDragGuard([] { return false; });
    REQUIRE(hoverTools(one) && clickFlow(one, "btnFlowVideo"));
    REQUIRE(waitFor([&] { return record->isChecked(); }) && page.selectedChannel() == 1);
    REQUIRE(record->isEnabled() && !close->isEnabled() && !sound->isEnabled());
    page.setDragGuard([] { return true; });
    qInfo() << "PASS Windows current-tile checks during drag lock, other tiles and reconnect protected";
    return 0;
}
#endif

static int checkDragControls() {
#ifdef Q_OS_WIN
    if (!media::tool("ffmpeg").isEmpty()) {
        // Close settings immediately, before the asynchronous -hwaccels
        // probe returns. The child process must finish before page teardown.
        for (int i = 0; i < 4; ++i) {
            QPointer<QProcess> probe;
            bool stopped = false;
            QObject listener;
            {
                VideoPage early;
                auto *configure = early.findChild<QToolButton *>("videoConfigure");
                REQUIRE(configure);
                configure->click();
                probe = early.findChild<QProcess *>("videoHardwareProbe");
                REQUIRE(probe);
                QObject::connect(probe, &QProcess::finished, &listener, [&stopped] { stopped = true; });
                stopped = probe->state() == QProcess::NotRunning;
            }
            REQUIRE(probe.isNull() && stopped);
        }
        qInfo() << "PASS Windows immediate video settings teardown with four FFmpeg probes";
    }
#endif
    QTemporaryDir root;
    REQUIRE(root.isValid());
    QSettings().clear(); // test process writes to a private temporary INI
    QSettings().setValue("video/folder", root.path());
    const QDir base(root.path());
    {
        VideoPage page;
        page.resize(830, 600);
        page.show();
        spin(50);
        auto tool = [&](QString id) { return page.findChild<QToolButton *>(id); };
        auto tile = [&](int i) { return page.findChild<QWidget *>(QString("videoTile%1").arg(i)); };
        REQUIRE(checkTreeDrop(page) == 0);
        int from = 0, to = 0, stopped = 0, guards = 0;
        QObject::connect(&page, &VideoPage::pollSwitching, [&] { ++guards; });
        QObject::connect(&page, &VideoPage::channelsSwapped, [&](int a, int b) {
            from = a;
            to = b;
        });
        QObject::connect(&page, &VideoPage::dragStopped, [&](int n) { stopped = n; });
        for (int ch : {1, 2}) {
            page.selectChannel(ch);
            tool("videoConfigure")->click();
            page.findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
            page.findChild<QPushButton *>("videoStart")->click();
            REQUIRE(waitFor([&] { return !page.previewFrame(ch).isNull(); }));
        }
        auto *one = tile(1);
        auto *two = tile(2);
        auto *four = tile(4);
        dragTo(one, centerOf(one) + QPoint(9, 0));
        REQUIRE(!guards && !from && page.selectedChannel() == 1);
        page.setDragGuard([] { return false; });
        dragTo(one, centerOf(two));
        REQUIRE(!guards && !from);
        page.setDragGuard([] { return true; });
        dragTo(one, centerOf(two), true);
        REQUIRE(guards == 1 && !from && tile(1) == one);
        dragTo(one, one->mapToGlobal(QPoint(one->width() + 1, 30)));
        REQUIRE(!from && !stopped);
        auto *rec = tool("videoRecord");
#ifdef Q_OS_WIN
        page.selectChannel(2);
        REQUIRE(checkWindowsFlow(page, base) == 0);
#else
        rec->click();
#endif
        REQUIRE(waitFor([&] { return rec->isChecked(); }));
        spin(550);
        page.selectChannel(2);
        dragTo(one, centerOf(two));
        REQUIRE(from == 1 && to == 2 && tile(2) == one && tile(1) == two);
        REQUIRE(page.selectedChannel() == 2 && rec->isChecked());
        REQUIRE(!page.previewFrame(1).isNull() && !page.previewFrame(2).isNull());
        dragTo(one, centerOf(four));
        REQUIRE(from == 2 && to == 4 && page.selectedChannel() == 4 && tile(4) == one);
        REQUIRE(page.channelIdle(2) && !page.channelIdle(4) && rec->isChecked());
        tool("videoSnapshot")->click();
        REQUIRE(base.entryList({"CH04-*.jpg"}).size() == 1);
        const auto outside = page.mapToGlobal(QPoint(-15, -15));
        bool prompted = false;
        auto answer = [&](QMessageBox::StandardButton button) {
            QTimer::singleShot(80, &page, [&, button] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    prompted =
                        box->text().contains("录像") && box->defaultButton() == box->button(QMessageBox::No);
                    box->button(button)->click();
                }
            });
        };
        answer(QMessageBox::No);
        dragTo(one, outside);
        REQUIRE(prompted && !stopped && rec->isChecked() && !page.previewFrame(4).isNull());
#ifdef Q_OS_WIN
        prompted = false;
        answer(QMessageBox::No);
        REQUIRE(clickFlow(one, "btnFlowClose"));
        REQUIRE(prompted && !stopped && rec->isChecked() && !page.previewFrame(4).isNull());
#endif
        spin(1200);
        answer(QMessageBox::Yes);
        dragTo(one, outside);
        REQUIRE(stopped == 4 && waitFor([&] { return page.channelIdle(4) && !rec->isChecked(); }));
        REQUIRE(!page.previewFrame(1).isNull() && base.entryList({"CH01-*.mp4"}).size() == 1);
        const auto file = QUrl::fromLocalFile(base.filePath(base.entryList({"CH01-*.mp4"}).first()));
        REQUIRE(!dropFile(tile(1), {file}));
        REQUIRE(!dropFile(tile(3), {QUrl("https://invalid.example/file.mp4")}));
        REQUIRE(!dropFile(tile(3), {QUrl("file://invalid.example/file.mp4")}));
        REQUIRE(!dropFile(tile(3), {QUrl::fromLocalFile(base.filePath(base.entryList({"*.jpg"}).first()))}));
        REQUIRE(!dropFile(tile(3), {file, file}));
        REQUIRE(dropFile(tile(3), {file}));
        REQUIRE(waitFor([&] { return !page.previewFrame(3).isNull(); }));
        REQUIRE(page.selectedChannel() == 3 && page.selectedHost().isEmpty() && !rec->isEnabled());
        REQUIRE(!page.findChild<QCheckBox *>("videoRetry")->isEnabled());
#ifdef Q_OS_WIN
        page.setDragGuard([] { return false; });
        REQUIRE(!clickFlow(tile(3), "btnFlowSound") && !clickFlow(tile(3), "btnFlowClose"));
        page.setDragGuard([] { return true; });
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(tile(3), &leave);
        REQUIRE(!clickFlow(tile(3), "btnFlowVideo"));
        REQUIRE(clickFlow(tile(3), "btnFlowSound"));
#endif
        REQUIRE(waitFor([&] { return page.channelIdle(3); }));
#ifdef Q_OS_WIN
        page.selectChannel(2);
        QTimer::singleShot(60, &page, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box || box->defaultButton() != box->button(QMessageBox::No))
                qFatal("Expected a safe channel close confirmation");
            box->button(QMessageBox::Yes)->click();
        });
        REQUIRE(clickFlow(tile(1), "btnFlowClose"));
        REQUIRE(stopped == 1 && waitFor([&] { return page.channelIdle(1); }));
        qInfo() << "PASS Windows hover controls, channel selection, alarm isolation, audio and safe close";
        auto *sound = tool("videoSound");
        REQUIRE(sound && sound->isHidden() && tool("videoConfigure")->isVisible());
        tool("videoConfigure")->click();
        auto *showSound = page.findChild<QCheckBox *>("videoShowSoundButton");
        REQUIRE(showSound && showSound->isVisible() && !showSound->isChecked());
        showSound->click();
        page.findChild<QPushButton *>("videoCloseSettings")->click();
        REQUIRE(sound->isVisible() && QSettings().value("video/showSoundButton").toBool());
#endif
        REQUIRE(context(tile(3), "videoGroup16From49"));
        mouseAt(tile(64), QEvent::MouseButtonDblClick, centerOf(tile(64)));
        REQUIRE(page.selectedChannel() == 64 && !tile(49)->isVisible());
        page.stopAll();
    }
    {
        VideoPage restored;
        restored.show();
        spin(80);
        auto *last = restored.findChild<QWidget *>("videoTile64");
        auto *first = restored.findChild<QWidget *>("videoTile49");
        REQUIRE(restored.selectedChannel() == 64 && last->isVisible() && !first->isVisible());
        mouseAt(last, QEvent::MouseButtonDblClick, centerOf(last));
        REQUIRE(last->isVisible() && first->isVisible() && restored.selectedChannel() == 64);
        REQUIRE(!restored.findChild<QWidget *>("videoTile48")->isVisible());
        for (int n = 1; n <= 64; ++n)
            REQUIRE(restored.channelIdle(n));
#ifdef Q_OS_WIN
        auto *sound = restored.findChild<QToolButton *>("videoSound");
        REQUIRE(sound && sound->isVisible());
        restored.findChild<QToolButton *>("videoConfigure")->click();
        auto *showSound = restored.findChild<QCheckBox *>("videoShowSoundButton");
        REQUIRE(showSound && showSound->isVisible() && showSound->isChecked());
        showSound->click();
        restored.findChild<QPushButton *>("videoCloseSettings")->click();
        REQUIRE(sound->isHidden() && !QSettings().value("video/showSoundButton", true).toBool());
        qInfo() << "PASS Windows monitor volume button hidden by default, opt-in restored and disabled";
#endif
    }
    QSettings().clear();
    qInfo()
        << "PASS live swap, recording continuity, drop cancellation, local video, restored group and zoom";
    return 0;
}
