#pragma once

#ifdef Q_OS_WIN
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
    return 0;
}
#endif
