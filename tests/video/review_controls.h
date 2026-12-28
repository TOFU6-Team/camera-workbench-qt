#pragma once
#include <QPrintPreviewDialog>
#include "video/MediaReview.h"
#include "video/VideoChannel.h"

// Windows applies edited filters on Search. Keep testing immediate changes elsewhere.
static void applyPendingPlaybackFilters(QWidget &scope) {
#ifdef Q_OS_WIN
    auto *search = scope.findChild<QPushButton *>("playbackSearch");
    if (!search || !search->isEnabled())
        qFatal("Cannot apply playback filters");
    search->click();
#else
    Q_UNUSED(scope);
#endif
}

static bool context(QWidget *target, const QString &id) {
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
}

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
        QFile file(base.filePath(tree + QString("Ch1_2026-12-24-10-01-0%1.jpg").arg(i)));
        REQUIRE(file.open(QIODevice::WriteOnly) && image.save(&file, "JPG") && file.flush());
        const QDateTime modified(QDate(2026, 12, 28), QTime(10, 0, i == 2 ? 20 : 10));
        REQUIRE(file.setFileTime(modified, QFileDevice::FileModificationTime));
    }
    VideoPage page;
    page.resize(1024, 565);
    page.show();
    spin(45);
    auto button = [&](QString id) { return page.findChild<QPushButton *>(id); };
    auto tool = [&](QString id) { return page.findChild<QToolButton *>(id); };
    int selection = 0;
    auto *split = page.findChild<QComboBox *>("videoSplit");
    QObject::connect(split, &QComboBox::currentIndexChanged, &page,
                     [&] { selection = split->currentData().toInt(); });
    REQUIRE(context(page.findChild<QWidget *>("videoTile1"), "videoGroup16From49"));
    REQUIRE(selection == 16);
    REQUIRE(page.selectedChannel() == 49 && page.findChild<QWidget *>("videoTile64")->isVisible());
    page.selectChannel(64);
    REQUIRE(context(page.findChild<QWidget *>("videoTile64"), "videoGroup13From52"));
    REQUIRE(page.selectedChannel() == 64 && page.findChild<QWidget *>("videoTile52")->isVisible());
    tool("videoLayout4")->click();
    REQUIRE(page.selectedChannel() == 1 && selection == 4);
    REQUIRE(split->count() == 7);
    for (int count : {64, 36, 25}) {
        REQUIRE(!tool(QString("videoLayout%1").arg(count))->isVisible());
        page.setLayoutEnabled(count, true);
    }
    REQUIRE(split->count() == 10);
    const auto tileAt = [&](int channel) {
        return page.findChild<QWidget *>(QString("videoTile%1").arg(channel));
    };
    for (auto size : {QSize(394, 255), QSize(660, 620), QSize(945, 710), QSize(1200, 760)}) {
        page.resize(size);
        for (int count : {25, 36, 64, 4}) {
            auto *layout = tool(QString("videoLayout%1").arg(count));
            layout->click();
            spin(45);
            REQUIRE(page.size() == size && layout->isVisible() && layout->isChecked());
            QRegion occupied;
            for (int i = 1; i <= 64; ++i) {
                auto *tile = tileAt(i);
                REQUIRE(tile->isVisible() == (i <= count));
                if (i > count)
                    continue;
                QRect rect(tile->mapTo(&page, QPoint()), tile->size());
                REQUIRE(page.rect().contains(rect) && !occupied.intersects(rect) && !rect.isEmpty());
                occupied += rect;
            }
            for (auto *entry : page.findChild<QWidget *>("videoStrip")->findChildren<QToolButton *>()) {
                if (!entry->isVisible())
                    continue;
                QRect rect(entry->mapTo(&page, QPoint()), entry->size());
                REQUIRE(page.rect().contains(rect) && !occupied.intersects(rect));
                occupied += rect;
            }
        }
    }
    for (int count : {4, 6, 8, 9, 13, 16, 25, 36, 64}) {
        const int limit = count == 4 || count == 6 ? 36 : 64;
        QList<int> starts;
        for (int base = 0; base + count <= limit; base += count)
            starts << base + 1;
        if (count == 13 || count == 25 || count == 36)
            starts << 65 - count;
        for (int start : starts) {
            const auto name = QString("videoGroup%1From%2").arg(count).arg(start);
            REQUIRE(context(tileAt(page.selectedChannel()), name));
            REQUIRE(split->currentData().toInt() == count);
            for (int i = 1; i <= 64; ++i)
                REQUIRE(tileAt(i)->isVisible() == (i >= start && i < start + count));
        }
    }
    page.setLayoutEnabled(64, false);
    REQUIRE(split->currentData().toInt() == 4 && !tool("videoLayout64")->isVisible());
    page.setLayoutEnabled(36, false);
    page.setLayoutEnabled(25, false);
    REQUIRE(split->count() == 7);
    page.resize(1024, 565);
    qInfo() << "PASS all monitor layout groups, 25/36/64 grids, 4 viewports, removal and fallback";
    page.setPlayback(true);
    bool statistics = false;
    QObject::connect(&page, &VideoPage::showStatistics, [&] { statistics = true; });
    tool("playbackStats")->click();
    REQUIRE(statistics);
    tool("playbackMovies")->click();
    applyPendingPlaybackFilters(page);
    auto *table = page.findChild<QTableWidget *>();
    auto *review = page.findChild<media::Review *>();
    REQUIRE(review && !table->rowCount());
    QStringList actions;
    QObject::connect(review, &media::Review::userAction, &page,
                     [&](const QString &text, int ch) { actions << QString::number(ch) + "/" + text; });
    auto fileActions = [&](bool enabled) {
        for (auto key : {"playbackExport", "playbackDelete", "playbackPdf", "playbackPrint"})
            if (button(key)->isEnabled() != enabled)
                return false;
        return true;
    };
    tool("playbackPhotos")->click();
    button("playbackSearch")->click();
    spin(60);
    REQUIRE(table->rowCount() == 3);
#ifdef Q_OS_WIN
    const int order[] = {3, 1, 2}; // 3 and 1 share an earlier modification time than 2.
#else
    const int order[] = {3, 2, 1};
#endif
    const auto expectedName = [&](int row) {
        return QString("Ch1_2026-12-24-10-01-0%1.jpg").arg(order[row]);
    };
    for (int row = 0; row < 3; ++row)
        REQUIRE(table->item(row, 0)->text() == expectedName(row));
    QCheckBox *filter = nullptr;
    for (auto *box : page.findChildren<QCheckBox *>())
        if (box->text() == "按日期筛选")
            filter = box;
    REQUIRE(filter && filter->isVisible() && !filter->isChecked());
    REQUIRE(page.findChild<QDateEdit *>("playbackStartDate")->date() == QDate::currentDate().addDays(-20));
    REQUIRE(page.findChild<QDateEdit *>("playbackEndDate")->date() == QDate::currentDate().addDays(1));
    // These archive timestamps remain fixed even after copying the fixture today.
    page.findChild<QDateEdit *>("playbackStartDate")->setDate(QDate(2026, 12, 23));
    page.findChild<QDateEdit *>("playbackEndDate")->setDate(QDate(2026, 12, 23));
    applyPendingPlaybackFilters(page);
    REQUIRE(filter->isChecked() && !table->rowCount());
    filter->click();
    applyPendingPlaybackFilters(page);
    REQUIRE(!filter->isChecked() && table->rowCount() == 3);
    filter->click();
    applyPendingPlaybackFilters(page);
    REQUIRE(filter->isChecked() && !table->rowCount());
    filter->click();
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 3);
    {
        VideoPage restored;
        REQUIRE(restored.findChild<QComboBox *>("playbackKind")->currentIndex() == 2);
        REQUIRE(restored.previewFrame(0).isNull());
    }
    const auto clickRow = [&](QEvent::Type type) {
        const QPoint point = table->visualItemRect(table->item(0, 0)).center();
        for (const auto eventType : {type, QEvent::MouseButtonRelease}) {
            QMouseEvent event(eventType, point, table->viewport()->mapToGlobal(point), Qt::LeftButton,
                              eventType == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, {});
            QApplication::sendEvent(table->viewport(), &event);
        }
    };
    clickRow(QEvent::MouseButtonPress);
    REQUIRE(waitFor([&] { return table->item(0, 0)->checkState() == Qt::Checked; }, 1000));
    REQUIRE(page.previewFrame(0).isNull() && table->currentRow() < 0 && fileActions(true));
    clickRow(QEvent::MouseButtonPress);
    clickRow(QEvent::MouseButtonDblClick);
    spin(360);
    REQUIRE(table->item(0, 0)->checkState() == Qt::Checked && table->currentRow() == 0 && fileActions(true));
    clickRow(QEvent::MouseButtonPress);
    REQUIRE(fileActions(false));
    REQUIRE(waitFor([&] { return table->item(0, 0)->checkState() == Qt::Unchecked; }, 1000));
    auto original = page.previewFrame(0);
    REQUIRE(!original.isNull() && fileActions(false));
    button("playbackNext")->click();
    REQUIRE(table->currentRow() == 1 && original != page.previewFrame(0));
    REQUIRE(table->currentItem()->text() == expectedName(1));
    button("playbackPrevious")->click();
    REQUIRE(table->currentRow() == 0 && original == page.previewFrame(0));
    REQUIRE(table->currentItem()->text() == expectedName(0));
    auto *speed = page.findChild<QSlider *>("playbackImageSpeed");
    auto *delay = page.findChild<QLabel *>("playbackImageInterval");
    REQUIRE(speed && delay && speed->value() == 1 && delay->text() == "100 ms");
    for (int i = 1; i <= 10; ++i) {
        speed->setValue(i);
        REQUIRE(delay->text() == QString("%1 ms").arg(i * 100));
    }
    auto trackClick = [](QSlider *slider, int x) {
        const QPoint point(x, slider->height() / 2);
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, point, slider->mapToGlobal(point), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
            QApplication::sendEvent(slider, &event);
        }
    };
    trackClick(speed, 1);
    REQUIRE(speed->value() == 1 && delay->text() == "100 ms");
    trackClick(speed, speed->width() - 2);
    REQUIRE(speed->value() == 10 && delay->text() == "1000 ms");
    speed->setValue(5);
    QElapsedTimer tick;
    tick.start();
    button("playbackToggle")->click();
    REQUIRE(!button("playbackPrevious")->isEnabled() && !button("playbackNext")->isEnabled());
    REQUIRE(waitFor([&] { return table->currentRow() == 1; }, 1500));
    REQUIRE(tick.elapsed() >= 460);
    button("playbackToggle")->click();
    spin(300);
    REQUIRE(table->currentRow() == 1);
    auto *progress = page.findChild<QSlider *>("playbackProgress");
    progress->setSliderDown(true);
    progress->setValue(2);
    progress->setSliderDown(false);
    REQUIRE(table->currentRow() == 2);
    REQUIRE(button("playbackPrevious")->isEnabled() && !button("playbackNext")->isEnabled());
    trackClick(progress, progress->width() / 2);
    REQUIRE(table->currentRow() == 1);
    speed->setValue(1);
    button("playbackToggle")->click();
    REQUIRE(waitFor([&] { return table->currentRow() == 2 && button("playbackToggle")->text() == "播放"; },
                    1000));
    REQUIRE(table->currentItem()->text() == expectedName(2));
    REQUIRE(button("playbackPrevious")->isEnabled() && !button("playbackNext")->isEnabled());
    qInfo() << "PASS 10 slideshow intervals, timed advance, click and drag seek, end and button state";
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
    FolderVisitor filesOpened;
    QDesktopServices::setUrlHandler("file", &filesOpened, "visit");
    const auto restoreHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
    button("playbackReveal")->click();
    REQUIRE(QFileInfo(filesOpened.last.toLocalFile()) == QFileInfo(root.filePath(tree)));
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
    REQUIRE(actions == QStringList{"0/下载图片，已复制 3 / 3 个"});
    REQUIRE(context(table->viewport(), "取消勾选"));
    REQUIRE(fileActions(false) && table->currentRow() == 2 && !page.previewFrame(0).isNull());
    const auto previewPath = table->item(2, 0)->data(Qt::UserRole).toString();
    const auto selected = table->item(0, 0)->data(Qt::UserRole).toString();
    // A preview alone must never authorize even a single deletion.
    button("playbackDelete")->click();
    REQUIRE(QFileInfo::exists(previewPath) && table->rowCount() == 3);
    const auto respond = [&](QMessageBox::StandardButton answer) {
        QTimer::singleShot(70, &page, [answer] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->button(answer)->click();
        });
    };
    respond(QMessageBox::Cancel);
    button("playbackClear")->click();
    REQUIRE(table->rowCount() == 3 && actions.size() == 1);
    clickRow(QEvent::MouseButtonPress);
    REQUIRE(waitFor([&] { return fileActions(true); }, 1000));
    REQUIRE(table->currentRow() == 2 && table->item(0, 0)->checkState() == Qt::Checked);
    QTimer::singleShot(40, &page, [&] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            qFatal("Missing deletion confirmation");
        table->item(0, 0)->setCheckState(Qt::Unchecked);
        box->button(QMessageBox::Yes)->click();
    });
    button("playbackDelete")->click();
    REQUIRE(QFileInfo::exists(selected) && fileActions(false) && actions.size() == 1);
    clickRow(QEvent::MouseButtonPress);
    REQUIRE(waitFor([&] { return fileActions(true); }, 1000));
    respond(QMessageBox::Yes);
    button("playbackDelete")->click();
    REQUIRE(table->rowCount() == 2 && QFileInfo::exists(previewPath) && !QFileInfo::exists(selected));
    REQUIRE(actions.size() == 2 && actions.last() == "0/删除图片，移入回收站 1 / 1 个" && fileActions(false));
    REQUIRE(context(table->viewport(), "撤销上次移入回收站"));
    REQUIRE(table->rowCount() == 3);
    respond(QMessageBox::Yes);
    button("playbackClear")->click();
    REQUIRE(!table->rowCount() && actions.size() == 3 && actions.last() == "0/清空图片，移入回收站 3 / 3 个");
    REQUIRE(context(table->viewport(), "撤销上次移入回收站"));
    REQUIRE(table->rowCount() == 3);
    selectPath(root.filePath("download"));
    button("playbackFolder")->click();
    REQUIRE(table->rowCount() == 3);
    for (int row = 0; row < table->rowCount(); ++row)
        REQUIRE(QFileInfo(table->item(row, 0)->data(Qt::UserRole).toString()).absoluteDir() ==
                QDir(root.filePath("download")));
    filesOpened.last = QUrl();
    button("playbackReveal")->click();
    REQUIRE(QFileInfo(filesOpened.last.toLocalFile()) == QFileInfo(root.filePath("download")));
    REQUIRE(context(table->viewport(), "查询全部保存目录"));
    REQUIRE(table->rowCount() == 3);
    REQUIRE(QFileInfo(table->item(0, 0)->data(Qt::UserRole).toString()).absoluteDir() ==
            QDir(root.filePath(tree)));
    const auto localImage = root.filePath("download/Ch1_2026-12-24-10-01-02.jpg");
    selectPath(localImage);
    button("playbackBrowse")->click();
    REQUIRE(!page.previewFrame(0).isNull() && page.previewFrame(0) == QImage(localImage));
    REQUIRE(fileActions(false) && actions.size() == 3);
    qInfo()
        << "PASS explicit media checks, no implicit preview actions, stale confirmation and operation log";
    filesOpened.last = QUrl();
    button("playbackReveal")->click();
    REQUIRE(QFileInfo(filesOpened.last.toLocalFile()) == QFileInfo(root.filePath("download")));
    page.setPlayback(false);
    tool("videoConfigure")->click();
    selectPath(root.path());
    button("videoChooseFolder")->click();
    REQUIRE(QFileInfo(QSettings().value("video/folder").toString()) == QFileInfo(root.path()));
    button("videoMediaBrowse")->click();
    REQUIRE(QFileInfo(filesOpened.last.toLocalFile()) == QFileInfo(root.path()));
    selectPath(media::tool("ffmpeg"));
    button("videoPick")->click();
    button("videoCloseSettings")->click();
    REQUIRE(!button("videoCloseSettings")->isVisible());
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
    auto *kind = page.findChild<QComboBox *>("playbackKind");
    REQUIRE(kind && kind->findData(4) >= 0 && kind->findData(2) >= 0);
    kind->setCurrentIndex(kind->findData(4));
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text().startsWith("ALARM-"));
    const auto day = QDate::currentDate().toString(Qt::ISODate);
    const auto sub = QString("photo/%1/Ch12/click/").arg(day);
    REQUIRE(base.mkpath(sub));
    REQUIRE(original.save(base.filePath(sub + "QR_486_Ch12_2026-12-24-01-02-03.jpg")));
    REQUIRE(original.save(base.filePath(sub + "unrelated.jpg")));
    tool("playbackPhotos")->click();
#ifdef Q_OS_WIN
    // Reopening the current page preserves its alarm filter.
    kind->setCurrentIndex(kind->findData(2));
#endif
    page.findChild<QComboBox *>("playbackChannel")->setCurrentIndex(12);
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text().startsWith("QR_486_Ch12_"));
    for (const auto &key : keys)
        QSettings().remove("media/" + key);
    qInfo() << "PASS group 49-64, image playback, PDF, print preview, batch export and undo";
    return 0;
}
