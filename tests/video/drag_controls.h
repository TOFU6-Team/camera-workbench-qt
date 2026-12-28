#pragma once
#include "video/VideoDrop.h"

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

static int checkDragControls() {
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
        rec->click();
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
        REQUIRE(waitFor([&] { return page.channelIdle(3); }));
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
    }
    QSettings().clear();
    qInfo()
        << "PASS live swap, recording continuity, drop cancellation, local video, restored group and zoom";
    return 0;
}
