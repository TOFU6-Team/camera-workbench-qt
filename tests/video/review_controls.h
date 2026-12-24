#pragma once
#include <QPrintPreviewDialog>
#include "video/VideoChannel.h"

// All fixture files, exports and reversible removals are confined to a fresh directory.
static int checkReviewControls() {
    QTemporaryDir root;
    REQUIRE(root.isValid());
    QSettings().setValue("video/folder", root.path());
    QSettings().setValue("video/layout", 4);
    QDir base(root.path());
    const auto tree = QString("image_normal/2026-12-24/Ch1/click/");
    REQUIRE(base.mkpath(tree) && base.mkpath("download"));
    for (int i = 1; i <= 3; ++i) {
        QImage image(260, 120, QImage::Format_RGB32);
        image.fill(QColor::fromHsv(i * 70, 220, 180));
        REQUIRE(image.save(base.filePath(tree + QString("Ch1_demo%1.jpg").arg(i))));
    }
    VideoPage page;
    page.resize(1024, 565);
    page.show();
    spin(45);
    auto button = [&](QString id) { return page.findChild<QPushButton *>(id); };
    auto tool = [&](QString id) { return page.findChild<QToolButton *>(id); };
    auto context = [&](QWidget *target, QString id) {
        bool triggered = false;
        QTimer::singleShot(40, target, [&] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu)
                return;
            for (auto *action : menu->findChildren<QAction *>()) {
                if (action->objectName() == id || action->text() == id) {
                    triggered = action->isEnabled();
                    action->trigger();
                    break;
                }
            }
            menu->close();
        });
        const QPoint point(15, 15);
        QContextMenuEvent e(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
        QApplication::sendEvent(target, &e);
        return triggered;
    };
    int selection = 0;
    auto *split = page.findChild<QComboBox *>("videoSplit");
    QObject::connect(split, &QComboBox::currentIndexChanged, &page, [&] { selection = split->currentData().toInt(); });
    REQUIRE(context(page.findChild<QWidget *>("videoTile1"), "videoGroup16From49"));
    REQUIRE(selection == 16);
    REQUIRE(page.selectedChannel() == 49 && page.findChild<QWidget *>("videoTile64")->isVisible());
    page.selectChannel(64);
    REQUIRE(context(page.findChild<QWidget *>("videoTile64"), "videoGroup13From52"));
    REQUIRE(page.selectedChannel() == 64 && page.findChild<QWidget *>("videoTile52")->isVisible());
    tool("videoLayout4")->click();
    REQUIRE(page.selectedChannel() == 1 && selection == 4);
    page.setPlayback(true);
    bool statistics = false;
    QObject::connect(&page, &VideoPage::showStatistics, [&] { statistics = true; });
    tool("playbackStats")->click();
    REQUIRE(statistics);
    tool("playbackMovies")->click();
    auto *table = page.findChild<QTableWidget *>();
    REQUIRE(!table->rowCount());
    tool("playbackPhotos")->click();
    button("playbackSearch")->click();
    spin(60);
    REQUIRE(table->rowCount() == 3);
    table->setCurrentCell(0, 0);
    auto original = page.previewFrame(0);
    REQUIRE(!original.isNull());
    button("playbackNext")->click();
    REQUIRE(table->currentRow() == 1 && original != page.previewFrame(0));
    button("playbackPrevious")->click();
    REQUIRE(table->currentRow() == 0 && original == page.previewFrame(0));
    page.findChild<QSlider *>("playbackImageSpeed")->setValue(5);
    button("playbackToggle")->click();
    REQUIRE(waitFor([&] { return table->currentRow() == 1; }, 1500));
    button("playbackToggle")->click();
    spin(300);
    REQUIRE(table->currentRow() == 1);
    auto *progress = page.findChild<QSlider *>("playbackProgress");
    progress->setSliderDown(true);
    progress->setValue(2);
    progress->setSliderDown(false);
    REQUIRE(table->currentRow() == 2);
    REQUIRE(context(table->viewport(), "全部勾选"));
    REQUIRE(table->item(0, 0)->checkState() == Qt::Checked);
    auto selectPath = [&](const QString &path) {
        QTimer::singleShot(130, &page, [path] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            const QFileInfo target(path);
            dialog->setDirectory(target.absolutePath());
            if (auto *name = dialog->findChild<QLineEdit *>("fileNameEdit"))
                name->setText(target.fileName());
            else
                dialog->selectFile(path);
            static_cast<QDialog *>(dialog)->accept();
        });
    };
    selectPath(root.filePath("review.pdf"));
    button("playbackPdf")->click();
    QFile pdf(root.filePath("review.pdf"));
    REQUIRE(pdf.open(QIODevice::ReadOnly) && pdf.read(5) == "%PDF-" && pdf.size() > 1000);
    bool preview = false;
    QTimer::singleShot(200, &page, [&] {
        if (auto *window = qobject_cast<QPrintPreviewDialog *>(QApplication::activeModalWidget())) {
            preview = true;
            window->reject();
        }
    });
    button("playbackPrint")->click();
    REQUIRE(preview);
    selectPath(root.filePath("download"));
    button("playbackExport")->click();
    REQUIRE(waitFor([&] { return button("playbackExport")->isEnabled(); }));
    REQUIRE(QDir(root.filePath("download")).entryList(QDir::Files).size() == 3);
    REQUIRE(context(table->viewport(), "取消勾选"));
    const auto respond = [&](QMessageBox::StandardButton answer) {
        QTimer::singleShot(70, &page, [answer] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->button(answer)->click();
        });
    };
    respond(QMessageBox::Cancel);
    button("playbackClear")->click();
    REQUIRE(table->rowCount() == 3);
    respond(QMessageBox::Yes);
    button("playbackDelete")->click();
    REQUIRE(table->rowCount() == 2);
    REQUIRE(context(table->viewport(), "撤销上次移入回收站"));
    REQUIRE(table->rowCount() == 3);
    respond(QMessageBox::Yes);
    button("playbackClear")->click();
    REQUIRE(!table->rowCount());
    REQUIRE(context(table->viewport(), "撤销上次移入回收站"));
    REQUIRE(table->rowCount() == 3);
    page.setPlayback(false);
    const QStringList keys{"photo", "video", "alarmPhoto", "alarmVideo"};
    for (const auto &key : keys)
        QSettings().setValue("media/" + key, root.filePath(key));
    tool("videoConfigure")->click();
    page.findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
    button("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull(); }));
    tool("videoSnapshot")->click();
    tool("videoRecord")->click();
    media::Channel alarm;
    REQUIRE(alarm.start({media::Source::Demo, {}, 5}, media::tool("ffmpeg")));
    REQUIRE(waitFor([&] { return alarm.ready(); }));
    const auto action = alarm.react(root.filePath("alarmPhoto"), true, 5, root.filePath("alarmVideo"));
    REQUIRE(!action.photo.isEmpty() && action.started);
    spin(1500);
    alarm.stop();
    alarm.waitForStop(1500);
    page.stopAll();
    for (const auto &key : keys)
        REQUIRE(QDir(root.filePath(key)).entryList(QDir::Files).size() == 1);
    page.setPlayback(true);
    button("playbackReset")->click();
    REQUIRE(table->rowCount() == 7);
    page.findChild<QComboBox *>("playbackKind")->setCurrentIndex(4);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text().startsWith("ALARM-"));
    for (const auto &key : keys)
        QSettings().remove("media/" + key);
    qInfo() << "PASS group 49-64, image playback, PDF, print preview, batch export and undo";
    return 0;
}
