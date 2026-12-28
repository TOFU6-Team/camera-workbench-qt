#pragma once

#ifdef Q_OS_WIN
static int checkWindowsPlaybackGuards() {
    QTemporaryDir root;
    REQUIRE(root.isValid());
    const QString oldDir = root.filePath("old"), newDir = root.filePath("new");
    const QString oldName = "CH01-20261228-091212-123-00000001.jpg";
    const QString newName = "CH01-20261228-091212-123-00000002.jpg";
    QImage image(16, 16, QImage::Format_RGB32);
    image.fill(Qt::blue);
    REQUIRE(QDir().mkpath(oldDir) && QDir().mkpath(newDir) && QDir().mkpath(root.filePath("default")));
    REQUIRE(image.save(QDir(oldDir).filePath(oldName)) && image.save(QDir(newDir).filePath(newName)));
    QSettings settings;
    settings.setValue("media/photo", oldDir);
    media::Review view;
    view.setFolder(root.filePath("default"), true);
    view.resize(1320, 810);
    view.show();
    auto *photos = view.findChild<QToolButton *>("playbackPhotos");
    auto *movies = view.findChild<QToolButton *>("playbackMovies");
    auto *ch = view.findChild<QComboBox *>("playbackChannel");
    auto *files = view.findChild<QTableWidget *>();
    auto *search = view.findChild<QPushButton *>("playbackSearch");
    auto *path = view.findChild<QLabel *>("playbackPath");
    auto *clear = view.findChild<QPushButton *>("playbackClear");
    auto *remove = view.findChild<QPushButton *>("playbackDelete");
    auto *save = view.findChild<QPushButton *>("playbackExport");
    auto *pdf = view.findChild<QPushButton *>("playbackPdf");
    auto *print = view.findChild<QPushButton *>("playbackPrint");
    REQUIRE(photos && movies && ch && files && search && path && clear && remove && save && pdf && print);
    const auto listed = [&](const QString &dir, const QString &name, Qt::CheckState state) {
        auto *entry = files->item(0, 0);
        return files->rowCount() == 1 && entry && entry->checkState() == state &&
               entry->data(Qt::UserRole).toString() == QDir(dir).filePath(name);
    };
    const auto actions = [&](bool enabled) {
        return remove->isEnabled() == enabled && save->isEnabled() == enabled &&
               pdf->isEnabled() == enabled && print->isEnabled() == enabled;
    };
    photos->click();
    ch->setCurrentIndex(1);
    search->click();
    spin(35);
    REQUIRE(listed(oldDir, oldName, Qt::Unchecked));
    files->item(0, 0)->setCheckState(Qt::Checked);
    REQUIRE(clear->isEnabled() && actions(true));
    ch->setCurrentIndex(2);
    REQUIRE(!clear->isEnabled() && actions(false));
    view.resize(950, 460);
    spin(35);
    // A sidebar scrollbar can narrow this label. Exercise its resize even if
    // the offscreen platform's font metrics do not require a scrollbar.
    path->resize(path->width() - 10, path->height());
    ch->setCurrentIndex(10);
    REQUIRE(listed(oldDir, oldName, Qt::Checked) && !clear->isEnabled() && actions(false));
    movies->click();
    view.resize(1320, 810);
    spin(35);
    photos->click();
    REQUIRE(ch->currentIndex() == 10 && listed(oldDir, oldName, Qt::Checked) && !clear->isEnabled() &&
            actions(false));
    ch->setCurrentIndex(1);
    REQUIRE(clear->isEnabled() && actions(true));
    spin(35);
    // Switch before the 300 ms single-click timer fires, for both uncheck and check.
    for (bool checked : {false, true}) {
        const QPoint pos = files->visualItemRect(files->item(0, 0)).center();
        REQUIRE(files->viewport()->rect().contains(pos));
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, pos, files->viewport()->mapToGlobal(pos), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
            QApplication::sendEvent(files->viewport(), &event);
        }
        REQUIRE(actions(false));
        movies->click();
        spin(340);
        photos->click();
        REQUIRE(listed(oldDir, oldName, checked ? Qt::Checked : Qt::Unchecked) && actions(checked));
    }
    movies->click();
    view.hide();
    settings.setValue("media/photo", newDir);
    view.show();
    spin(35);
    photos->click();
    REQUIRE(listed(newDir, newName, Qt::Unchecked) && actions(false));
    files->item(0, 0)->setCheckState(Qt::Checked);
    view.hide();
    settings.remove("media/photo");
    view.show();
    spin(35);
    REQUIRE(!files->rowCount() && !clear->isEnabled() && actions(false));
    REQUIRE(QFileInfo::exists(QDir(oldDir).filePath(oldName)) && QFileInfo::exists(QDir(newDir).filePath(newName)));
    settings.remove("playback/view");
    qInfo() << "PASS Windows pending playback filters across resize, fast check/uncheck and directory changes";
    return 0;
}

// Replay the Windows TVMS search sequence with disposable files, including
// equal modification times and distinct 1 / 10 channel prefixes.
static int checkWindowsPlaybackViews() {
    QTemporaryDir root;
    REQUIRE(root.isValid());
    const auto source = qEnvironmentVariable("TOFU6_PLAYBACK_SAMPLES");
    auto seed = [&](const QString &path) {
        const auto copy = root.filePath(path);
        if (!QDir().mkpath(QFileInfo(copy).absolutePath()))
            return false;
        if (!source.isEmpty() && !QFile::copy(QDir(source).filePath(path), copy))
            return false;
        QFile file(copy);
        return file.open(QIODevice::ReadWrite) &&
               file.setFileTime(QDateTime(QDate(2026, 12, 28), QTime(5, 0)), QFile::FileModificationTime);
    };
    QStringList expected[5], direct;
    for (int type : {1, 2, 3, 4}) {
        const bool alarm = type > 2, photo = type % 2 == 0;
        const auto base = (photo ? QString("image_") : QString("video_")) + (alarm ? "alarm" : "normal");
        for (const auto &stamp : {"27/1/08", "27/2/06", "27/10/10", "28/1/08", "28/1/06",
                                  "28/2/07", "28/2/04", "28/10/09", "28/10/05"}) {
            const auto parts = QString::fromLatin1(stamp).split('/');
            const auto date = "2026-12-" + parts[0], ch = "Ch" + parts[1];
            const auto hour = alarm ? QString::number(parts[2].toInt() + 10) : parts[2];
            const auto file = ch + "_" + date + "-" + hour + "-02-03" + (photo ? ".jpg" : ".mp4");
            const auto dir = base + "/" + date + "/" + ch + "/";
            REQUIRE(seed(dir + (photo ? "click/" : "") + file));
            if (photo && alarm)
                direct.append(dir + file);
            expected[type].append(file);
        }
    }
    media::Review view;
    auto *kind = view.findChild<QComboBox *>("playbackKind");
    auto *ch = view.findChild<QComboBox *>("playbackChannel");
    auto *files = view.findChild<QTableWidget *>();
    auto *search = view.findChild<QPushButton *>("playbackSearch");
    auto *movies = view.findChild<QToolButton *>("playbackMovies");
    auto *photos = view.findChild<QToolButton *>("playbackPhotos");
    auto *clear = view.findChild<QPushButton *>("playbackClear");
    auto *remove = view.findChild<QPushButton *>("playbackDelete");
    auto *save = view.findChild<QPushButton *>("playbackExport");
    REQUIRE(kind && ch && files && search && movies && photos && clear && remove && save);
    view.setFolder(root.path());
    auto snapshot = [&](int type, int channel, const QStringList &wanted) {
        QStringList names;
        for (int i = 0; i < files->rowCount(); ++i)
            names << files->item(i, 0)->text();
        if (!source.isEmpty()) {
            QJsonArray record{kind->currentData().toInt(), ch->currentIndex(), QJsonArray::fromStringList(names)};
            qInfo().noquote() << "TVMS filter" << QJsonDocument(record).toJson(QJsonDocument::Compact);
        }
        return kind->currentData().toInt() == type && ch->currentIndex() == channel && wanted == names;
    };
    movies->click();
    search->click();
    REQUIRE(snapshot(1, 0, expected[1]));
    files->item(0, 0)->setCheckState(Qt::Checked);
    REQUIRE(clear->isEnabled() && remove->isEnabled() && save->isEnabled());
    ch->setCurrentIndex(64);
    REQUIRE(snapshot(1, 64, expected[1]));
    REQUIRE(!clear->isEnabled() && !remove->isEnabled() && !save->isEnabled());
    search->click();
    REQUIRE(snapshot(1, 64, {}));
    ch->setCurrentIndex(10);
    REQUIRE(snapshot(1, 10, {}));
    search->click();
    REQUIRE(snapshot(1, 10, expected[1].filter("Ch10_")));
    kind->setCurrentIndex(kind->findData(3));
    REQUIRE(snapshot(3, 10, expected[1].filter("Ch10_")));
    search->click();
    REQUIRE(snapshot(3, 10, expected[3].filter("Ch10_")));
    photos->click();
    REQUIRE(snapshot(2, 0, expected[2]));
    ch->setCurrentIndex(1);
    REQUIRE(snapshot(2, 1, expected[2]));
    search->click();
    REQUIRE(snapshot(2, 1, expected[2].filter("Ch1_")));
    kind->setCurrentIndex(kind->findData(4));
    REQUIRE(snapshot(4, 1, expected[2].filter("Ch1_")));
    search->click();
    REQUIRE(snapshot(4, 1, {}));
    movies->click();
    REQUIRE(snapshot(3, 10, expected[3].filter("Ch10_")));
    ch->setCurrentIndex(0);
    REQUIRE(snapshot(3, 0, expected[3].filter("Ch10_")));
    photos->click();
    REQUIRE(snapshot(4, 1, {}));
    movies->click();
    REQUIRE(snapshot(3, 0, expected[3].filter("Ch10_")) && !clear->isEnabled());
    search->click();
    REQUIRE(snapshot(3, 0, expected[3]));
    for (const auto &path : direct)
        REQUIRE(seed(path));
    photos->click();
    REQUIRE(snapshot(4, 1, {}));
    search->click();
    REQUIRE(snapshot(4, 1, expected[4].filter("Ch1_")));
    ch->setCurrentIndex(0);
    search->click();
    REQUIRE(snapshot(4, 0, expected[4]));
    auto *first = view.findChild<QDateEdit *>("playbackStartDate");
    auto *last = view.findChild<QDateEdit *>("playbackEndDate");
    REQUIRE(first && last);
    first->setDate(QDate(2026, 12, 27));
    last->setDate(first->date());
    REQUIRE(files->rowCount() == 9 && !clear->isEnabled());
    search->click();
    REQUIRE(files->rowCount() == 3);
    movies->click();
    REQUIRE(files->rowCount() == 9 && clear->isEnabled());
    photos->click();
    REQUIRE(files->rowCount() == 3 && first->date() == QDate(2026, 12, 27) && first->date() == last->date());
    QTemporaryDir other;
    REQUIRE(other.isValid());
    view.setFolder(other.path());
    view.refresh();
    movies->click();
    REQUIRE(!files->rowCount() && !clear->isEnabled());
    QSettings().remove("playback/view");
    qInfo() << "PASS Windows TVMS 20 playback states, independent queries, safe pending filters and directory reset";
    return checkWindowsPlaybackGuards();
}
#endif
