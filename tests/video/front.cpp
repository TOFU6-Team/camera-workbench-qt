#include "video/VideoPage.h"
#include <QtWidgets>
#include <functional>

namespace {
void spin(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

bool waitFor(const std::function<bool()> &done, int timeout = 8000) {
    QElapsedTimer time;
    time.start();
    while (!done() && time.elapsed() < timeout)
        spin(40);
    return done();
}

#define REQUIRE(condition)                                                                                   \
    do {                                                                                                     \
        if (!(condition)) {                                                                                  \
            qCritical() << "Video front-end check failed at" << __LINE__ << #condition;                      \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
} // namespace

class FolderVisitor final : public QObject {
    Q_OBJECT
  public:
    QUrl last;
  public slots:
    void visit(const QUrl &url) { last = url; }
};
class AlarmEvents final : public QObject {
    Q_OBJECT
  signals:
    void startAlarm();
    void stopAlarm();
};
#include "front.moc"

#include "review_controls.h"
#include "drag_controls.h"
#include "extensions.h"
#include "sampling.h"
#include "direct_preview.h"
#include "playback_views.h"
#ifdef Q_OS_WIN
#include "local_pacing.h"
#include "recording_files.h"
#endif

static int checkMediaSeparation() {
    QTemporaryDir temp;
    REQUIRE(temp.isValid());
    const QDir root(temp.path());
    const QString bucket = "/2026-12-24/Ch7/";
    const QString oldName = "Ch7_2026-12-24-12-13-14";
    const QString flat = "CH07-20261224-121314-123-12abcdef.jpg";
    const QString alarmFlat = "ALARM-" + flat;
    const QString regularImage = "image_normal" + bucket + "click/" + oldName + ".jpg";
    const QString regularMovie = "video_normal" + bucket + oldName + ".mp4";
    const QString alarmImage = "image_alarm" + bucket + oldName + "-501.jpg";
    const QString alarmMovie = "video_alarm" + bucket + oldName + ".mp4";
    const QString snapshot = "manual" + bucket + "collect/" + oldName + ".jpg";
    const QString unknown = "manual" + bucket + "collect/Ch7_personal.jpg";
    const QString customImage = "incident" + bucket + oldName + "-502.jpg";
    const QString customMovie = "incident-clips" + bucket + oldName + ".mp4";
    const QString movie = "clips" + bucket + oldName + ".mp4";
    QImage sample(90, 60, QImage::Format_RGB32);
    sample.fill(QColor("#5f86a3"));
    const QSet<QString> photos{flat, regularImage, snapshot, unknown, "holiday.jpg"};
    const QSet<QString> videos{regularMovie, movie, "family.mp4"};
    const QSet<QString> alerts{alarmFlat, alarmImage, customImage, "incident/private.jpg"};
    const QSet<QString> recordings{alarmMovie, customMovie};
    const auto everything = photos + videos + alerts + recordings;
    for (const auto &path : everything) {
        const auto file = root.filePath(path);
        REQUIRE(root.mkpath(QFileInfo(file).absolutePath()));
        if (path.endsWith(".jpg"))
            REQUIRE(sample.save(file));
        else {
            QFile clip(file);
            REQUIRE(clip.open(QIODevice::WriteOnly) && clip.write("video placeholder") > 0);
        }
    }
#ifndef Q_OS_WIN
    REQUIRE(QFile::link(root.filePath(flat), root.filePath("CH07-20261224-121315-000-abcdef12.jpg")));
    REQUIRE(QFile::link(root.filePath("incident"), root.filePath("linked")));
#endif
    QSettings settings;
    settings.setValue("media/photo", root.filePath("manual"));
    settings.setValue("media/video", root.filePath("clips"));
    settings.setValue("media/alarmPhoto", root.filePath("incident"));
    settings.setValue("media/alarmVideo", root.filePath("incident-clips"));
    media::Review view;
    view.resize(1040, 620);
    view.setFolder(root.path(), true);
    view.show();
    auto *kind = view.findChild<QComboBox *>("playbackKind");
    auto *ch = view.findChild<QComboBox *>("playbackChannel");
    auto *table = view.findChild<QTableWidget *>();
    auto *query = view.findChild<QPushButton *>("playbackSearch");
    auto *clear = view.findChild<QPushButton *>("playbackClear");
    auto list = [&](int type) {
        kind->setCurrentIndex(kind->findData(type));
        query->click();
        QSet<QString> seen;
        for (int row = 0; row < table->rowCount(); ++row)
            seen.insert(root.relativeFilePath(table->item(row, 0)->data(Qt::UserRole).toString()));
        if (seen.size() != table->rowCount())
            seen.insert("unexpected duplicate");
        return seen;
    };
    auto remove = [&](int normal, int alarm, int skipped, std::function<void()> change = {}) {
        if (!clear->isEnabled())
            return false;
        bool confirmed = false;
        QTimer::singleShot(35, &view, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                confirmed =
                    box->text().contains(QString("存储文件 %1 个，报警文件 %2 个，跳过未识别的文件 %3 个。")
                                             .arg(normal)
                                             .arg(alarm)
                                             .arg(skipped));
                if (change)
                    change();
                box->button(confirmed ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        clear->click();
        return confirmed;
    };
    auto present = [&](const QSet<QString> &paths) {
        for (const auto &path : paths)
            if (!QFileInfo::exists(root.filePath(path)))
                return false;
        return true;
    };
    REQUIRE(list(0) == everything && list(1) == videos && list(2) == photos && list(3) == recordings &&
            list(4) == alerts);
    ch->setCurrentIndex(7);
    REQUIRE(list(4) == (alerts - QSet<QString>{"incident/private.jpg"}));
    ch->setCurrentIndex(0);
    // A new search invalidates the scope even if its paths happen to be identical.
    REQUIRE(list(2) == photos && remove(3, 0, 2, [&] { query->click(); }) && present(everything));
    REQUIRE(list(2) == photos && remove(3, 0, 2));
    REQUIRE(present(everything - QSet<QString>({regularImage, flat, snapshot})));
    REQUIRE(list(2) == QSet<QString>({"holiday.jpg", unknown}));
    REQUIRE(!clear->isEnabled() && !clear->toolTip().isEmpty());
    REQUIRE(context(table->viewport(), "撤销上次移入回收站") && present(everything));
    REQUIRE(list(3) == recordings && remove(0, 2, 0));
    REQUIRE(present(everything - recordings) && list(3).isEmpty());
    REQUIRE(context(table->viewport(), "撤销上次移入回收站") && present(everything));
    REQUIRE(list(4) == alerts && remove(0, 3, 1));
    REQUIRE(present(videos + photos + recordings) && list(4) == QSet<QString>{"incident/private.jpg"});
    REQUIRE(context(table->viewport(), "撤销上次移入回收站") && present(everything));
    bool changed = false;
    REQUIRE(list(1) == videos && remove(2, 0, 1, [&] {
                QFile clip(root.filePath(movie));
                changed = clip.open(QIODevice::Append) && clip.write("still recording") > 0;
            }));
    REQUIRE(changed && present(everything - QSet<QString>{regularMovie}));
    REQUIRE(!QFileInfo::exists(root.filePath(regularMovie)));
    REQUIRE(context(table->viewport(), "撤销上次移入回收站") && present(everything));
    REQUIRE(list(0) == everything && remove(5, 5, 4));
    REQUIRE(list(0) == QSet<QString>({"holiday.jpg", "family.mp4", unknown, "incident/private.jpg"}));
    REQUIRE(!clear->isEnabled());
    REQUIRE(context(table->viewport(), "撤销上次移入回收站") && present(everything));
    view.setFolder(root.filePath("incident"));
    REQUIRE(list(2).isEmpty() && list(4) == QSet<QString>({customImage, "incident/private.jpg"}));
    view.setFolder(root.filePath("image_alarm"));
    REQUIRE(list(2).isEmpty() && list(4) == QSet<QString>{alarmImage});
#ifndef Q_OS_WIN
    view.setFolder(root.filePath("linked"));
    REQUIRE(list(0).isEmpty());
#endif
    for (auto key : {"photo", "video", "alarmPhoto", "alarmVideo"})
        settings.remove("media/" + QString(key));
    settings.setValue("media/photo", root.path());
    settings.setValue("media/alarmPhoto", root.path());
    view.setFolder(root.path(), true);
    REQUIRE(list(2) == QSet<QString>({flat, regularImage, "holiday.jpg"}));
    REQUIRE(list(4) == QSet<QString>({alarmImage, alarmFlat}));
    settings.remove("media/photo");
    settings.remove("media/alarmPhoto");
    settings.remove("playback/view");
    qInfo() << "PASS isolated regular and alarm media, custom and shared folders, safe clear and undo";
    return 0;
}

static int checkArchiveDates() {
    QTemporaryDir temp;
    REQUIRE(temp.isValid());
    const QDir root(temp.path());
    const QDate leap(2024, 2, 29), next(2024, 3, 1), copied(2025, 6, 15);
    const QString clip = "video_normal/2024-02-29/Ch1/Ch1_2024-02-29-23-59-59.mp4";
    const QString still = "image_normal/2024-02-29/Ch1/click/Ch1_2024-02-29-00-00-00.jpg";
    const QString sample = "image_normal/2024-02-29/Ch10/collect/Ch10_2024-02-29-12-30-00.jpg";
    const QString alarm = "image_alarm/2024-03-01/Ch1/Ch1_2024-03-01-00-00-00-003.jpg";
    const QString event = "video_alarm/2024-03-01/Ch1/Ch1_2024-03-01-00-00-00.mp4";
    const QSet<QString> fallback{
        "Ch1_2024-02-29-23-59-59.mp4", // No archive hierarchy.
        "video_normal/2024-02-29/Ch1/Ch1_2024-03-01-00-00-00.mp4", // Conflicting day.
        "video_normal/2024-02-29/Ch1/Ch1_2024-02-29-25-00-00.mp4",
        "image_normal/2024-02-29/Ch1/click/Ch1_2023-02-29-12-00-00.jpg",
        "image_normal/2024-02-29/Ch1/Ch1_2024-02-29-12-00-00.mp4", // Wrong media tree.
        "image_normal/2024-02-29/Ch1/click/Ch1_personal.jpg"};
    const QString other = "image_normal/backup/2024-02-29/Ch1/click/Ch1_2024-02-29-00-00-00.jpg";
    const QString wrong = "image_normal/2024-02-29/Ch1/click/Ch10_2024-02-29-12-00-00.jpg";
    const auto all = fallback + QSet<QString>{clip, still, sample, alarm, event};
    for (const auto &item : all + QSet<QString>{other, wrong}) {
        QFile file(root.filePath(item));
        REQUIRE(root.mkpath(QFileInfo(file).absolutePath()) && file.open(QIODevice::WriteOnly));
        REQUIRE(file.write("catalog placeholder") > 0 && file.flush());
        REQUIRE(file.setFileTime(QDateTime(copied, QTime(12, 0)), QFileDevice::FileModificationTime));
    }
    media::Review view;
    view.setFolder(root.path());
    auto *kind = view.findChild<QComboBox *>("playbackKind");
    auto *channel = view.findChild<QComboBox *>("playbackChannel");
    auto *start = view.findChild<QDateEdit *>("playbackStartDate");
    auto *end = view.findChild<QDateEdit *>("playbackEndDate");
    auto *table = view.findChild<QTableWidget *>();
    auto *search = view.findChild<QPushButton *>("playbackSearch");
    REQUIRE(kind && channel && start && end && table && search && search->isEnabled());
    auto query = [&](QDate first, QDate last, int ch = 0, int type = 0) {
        kind->setCurrentIndex(kind->findData(type));
        start->setDate(first);
        end->setDate(last);
        channel->setCurrentIndex(ch);
        search->click();
        QStringList paths;
        for (int i = 0; i < table->rowCount(); ++i)
            paths << root.relativeFilePath(table->item(i, 0)->data(Qt::UserRole).toString());
        return paths;
    };
    REQUIRE(query(leap, leap) == QStringList({clip, sample, still}));
    REQUIRE(table->item(0, 0)->toolTip().contains("2024-02-29 23:59:59"));
    REQUIRE(query(leap, leap, 1) == QStringList({clip, still}));
    REQUIRE(query(leap, leap, 10, 2) == QStringList{sample});
    REQUIRE(query(next, next, 1, 3) == QStringList{event});
    REQUIRE(query(next, next, 1, 4) == QStringList{alarm});
    REQUIRE(query(leap, next, 1) == QStringList({alarm, event, clip, still}));
    auto paths = query(copied, copied);
    REQUIRE(QSet<QString>(paths.cbegin(), paths.cend()) == fallback && paths.size() == fallback.size());
    REQUIRE(table->item(0, 0)->toolTip().contains("2025-06-15 12:00:00"));
    paths = query(leap, copied);
    REQUIRE(QSet<QString>(paths.cbegin(), paths.cend()) == all && paths.size() == all.size());
    view.setFolder(root.filePath("video_normal"));
    REQUIRE(query(leap, leap) == QStringList{clip});
    view.setFolder(root.filePath("image_normal/backup"));
    REQUIRE(query(leap, leap).isEmpty() && query(copied, copied) == QStringList{other});
#ifdef Q_OS_WIN
    auto *clear = view.findChild<QPushButton *>("playbackClear");
    REQUIRE(clear);
    // Direct selections preserve the copied archive time and the query
    // boundary. No newly discovered recordings should be eligible for Clear.
    for (const auto &path : {clip, still, sample, alarm, event}) {
        const auto date = path.contains("/2024-02-29/") ? leap : next;
        const int type = path == clip ? 1 : path == event ? 3 : path == alarm ? 4 : 2;
        const int number = path == sample ? 10 : 1;
        for (auto dir = QFileInfo(path).path(); dir.contains('/'); dir = QFileInfo(dir).path()) {
            view.setFolder(root.filePath(dir));
            REQUIRE(query(date, date, number, type) == QStringList{path});
            REQUIRE(!clear->isEnabled());
            REQUIRE(query(date, date, number, type > 2 ? type - 2 : type + 2).isEmpty());
            REQUIRE(!query(copied, copied).contains(path));
        }
    }
    view.setFolder(root.filePath("image_normal/2024-02-29"));
    REQUIRE(query(leap, leap) == QStringList({sample, still}));
    view.setFolder(root.filePath("image_normal/2024-02-29/Ch1"));
    REQUIRE(query(leap, leap, 10).isEmpty());
    REQUIRE(query(leap, leap) == QStringList{still});
    view.setFolder(root.filePath("image_normal/backup/2024-02-29/Ch1/click"));
    REQUIRE(query(leap, leap).isEmpty() && query(copied, copied) == QStringList{other});
    const QString nested = "image_alarm/2024-03-01/Ch1/ALARM-CH01-20240301-120000-123-1234abcd.jpg";
    QFile local(root.filePath(nested));
    REQUIRE(local.open(QIODevice::WriteOnly | QIODevice::NewOnly) && local.write("sample") > 0 && local.flush());
    REQUIRE(local.setFileTime(QDateTime(copied, QTime(12, 0)), QFileDevice::FileModificationTime));
    local.close();
    view.setFolder(root.filePath("image_alarm/2024-03-01"));
    REQUIRE(query(copied, copied, 1, 4) == QStringList{nested});
    REQUIRE(!clear->isEnabled());
    view.setFolder(root.filePath("image_alarm/2024-03-01/Ch1"));
    REQUIRE(query(copied, copied, 1, 4) == QStringList{nested});
    REQUIRE(clear->isEnabled());
    REQUIRE(local.remove());
#endif
    view.setFolder(root.path());
    const QDate from(2026, 12, 8), to(2026, 12, 29);
    const auto write = [&](const QString &name, const QDateTime &mtime) {
        QFile file(root.filePath(name));
        return root.mkpath(QFileInfo(file).absolutePath()) && file.open(QIODevice::WriteOnly) &&
               file.write("catalog placeholder") > 0 && file.flush() &&
               file.setFileTime(mtime, QFileDevice::FileModificationTime);
    };
    const QStringList trees{"video_normal", "image_normal", "video_alarm", "image_alarm"};
    QStringList videos;
    for (int type = 1; type <= 4; ++type) {
        QStringList oldestFirst, newestFirst;
        for (int day : {26, 27, 28}) {
            const QString date = QDate(2026, 12, day).toString("yyyy-MM-dd");
            const QString time = day == 26 ? "09-02-03" : day == 27 ? "05-02-03" : "08-02-03";
            const QString name = trees[type - 1] + "/" + date + "/Ch1/" + (type == 2 ? "click/" : "") +
                                 "Ch1_" + date + "-" + time + (type % 2 ? ".mp4" : ".jpg");
            REQUIRE(write(name, QDateTime(copied, QTime(0, 0, 30 - day))));
            oldestFirst.append(name);
            newestFirst.prepend(name);
        }
        if (type == 1) {
            videos = newestFirst;
            // All Media retains newest-first even when every displayed item is a video.
            REQUIRE(query(from, to, 1) == newestFirst);
        }
#ifdef Q_OS_WIN
        REQUIRE(query(from, to, 1, type) == oldestFirst);
        REQUIRE(query(QDate(2026, 12, 27), to, 1, type) == oldestFirst.mid(1));
#else
        REQUIRE(query(from, to, 1, type) == newestFirst);
#endif
    }
    const QString flatEarly = "Ch2_ordinary.mp4", flatLate = "Ch2_new.mp4";
    REQUIRE(write(flatEarly, QDateTime(QDate(2026, 12, 27), QTime(12, 0))));
    REQUIRE(write(flatLate, QDateTime(to, QTime(0, 0))));
    REQUIRE(query(from, to, 2, 1) == QStringList({flatLate, flatEarly}));
    REQUIRE(query(from, to, 0, 1) == QStringList({flatLate, videos[0], flatEarly, videos[1], videos[2]}));
#ifdef Q_OS_WIN
    REQUIRE(query(from, to, 1, 1) == QStringList({videos[2], videos[1], videos[0]}));
    // Reproduce the two file-time permutations and the equal-time case from Windows TVMS.
    const QStringList stems{"Ch1_2026-12-27-08-02-03", "Ch2_2026-12-27-06-02-03",
                            "Ch10_2026-12-27-10-02-03", "Ch1_2026-12-28-08-02-03",
                            "Ch1_2026-12-28-06-02-03", "Ch2_2026-12-28-07-02-03",
                            "Ch2_2026-12-28-04-02-03", "Ch10_2026-12-28-09-02-03",
                            "Ch10_2026-12-28-05-02-03"};
    const int seconds[3][9]{{50, 45, 40, 30, 31, 20, 21, 10, 11},
                            {50, 45, 40, 31, 30, 21, 20, 11, 10},
                            {0, 0, 0, 0, 0, 0, 0, 0, 0}};
    const QDate day27(2026, 12, 27), day28(2026, 12, 28);
    view.setFolder(root.filePath("ordered"));
    for (int type : {1, 2}) {
        QStringList names;
        for (const auto &stem : stems) {
            const auto day = stem.section('_', 1).left(10);
            const auto ch = stem.section('_', 0, 0);
            names << "ordered/" + trees[type - 1] + "/" + day + "/" + ch +
                         (type == 2 ? "/click/" : "/") + stem + (type == 2 ? ".jpg" : ".mp4");
        }
        for (int pass = 0; pass < 3; ++pass) {
            for (int i = 0; i < names.size(); ++i)
                REQUIRE(write(names[i], QDateTime(copied, QTime(12, 0, seconds[pass][i]))));
            auto expected = names;
            if (pass == 1)
                for (int i : {3, 5, 7})
                    expected.swapItemsAt(i, i + 1);
            REQUIRE(query(day27, day28, 0, type) == expected);
            REQUIRE(query(day28, day28, 0, type) == expected.mid(3));
            REQUIRE(query(day27, day28, 1, type) == QStringList({expected[0], expected[3], expected[4]}));
            REQUIRE(query(day28, day28, 2, type) == expected.mid(5, 2));
            REQUIRE(query(day27, day28, 10, type) == QStringList({expected[2], expected[7], expected[8]}));
        }
    }
    qInfo() << "PASS Windows TVMS archive day, numeric channel, modified time, reversed and tied times";
#endif
    QSettings().remove("playback/view");
    qInfo() << "PASS playback order by media type, archive range, ordinary files and mixed results";
    qInfo() << "PASS original archive dates, migration, day boundaries, channel and fallback";
    return 0;
}

// Keep the large filesystem fixture outside the timed media regression.
static int checkArchiveLimit() {
    QTemporaryDir temp;
    REQUIRE(temp.isValid());
    const QDir root(temp.path());
    const QString tree = "video_normal/2026-12-28/Ch1/";
    REQUIRE(root.mkpath(tree));
    const auto name = [](int i) {
        return "Ch1_2026-12-28-" + QTime(0, 0).addSecs(i).toString("HH-mm-ss") + ".mp4";
    };
    const QDateTime modified(QDate(2025, 6, 15), QTime(12, 0));
    for (int i = 0; i <= 5000; ++i) {
        QFile file(root.filePath(tree + name(i)));
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.setFileTime(modified.addSecs(2 * i), QFileDevice::FileModificationTime));
    }
    media::Review view;
    auto *kind = view.findChild<QComboBox *>("playbackKind");
    auto *table = view.findChild<QTableWidget *>();
    auto *search = view.findChild<QPushButton *>("playbackSearch");
    REQUIRE(kind && table && search && search->isEnabled());
    kind->setCurrentIndex(kind->findData(1));
    view.setFolder(root.path());
    search->click();
    REQUIRE(table->rowCount() == 5000);
    for (int i = 0; i < 5000; ++i) {
#ifdef Q_OS_WIN
        REQUIRE(table->item(i, 0)->text() == name(i + 1));
#else
        REQUIRE(table->item(i, 0)->text() == name(5000 - i));
#endif
    }
    qInfo() << "PASS latest 5000 of 5001 archived videos in playback order";
    return 0;
}

static int checkAlarmIndicator(VideoPage &page) {
    // The original hides btnAlarm, even while its two dedicated events change its colour.
    auto *indicator = page.findChild<QPushButton *>("btnAlarm");
    REQUIRE(indicator && indicator->isHidden() && indicator->text().isEmpty() && indicator->icon().isNull());
    auto *blink = indicator->findChild<QTimer *>();
    REQUIRE(blink && blink->interval() == 500 && !blink->isActive());
    page.alarm("127.0.0.1");
    REQUIRE(!blink->isActive() && indicator->styleSheet().isEmpty());
    AlarmEvents events;
    QObject::connect(&events, &AlarmEvents::startAlarm, &page, &VideoPage::startAlarm);
    QObject::connect(&events, &AlarmEvents::stopAlarm, &page, &VideoPage::stopAlarm);
    int ticks = 0;
    QObject::connect(blink, &QTimer::timeout, &events, [&] { ++ticks; });
    indicator->ensurePolished();
    const auto ink = [&] { return indicator->palette().color(QPalette::ButtonText); };
    const auto normal = ink();
    emit events.startAlarm();
    REQUIRE(indicator->isHidden() && blink->isActive() && ink() == QColor("tomato"));
    REQUIRE(waitFor([&] { return ticks == 1 && ink() == normal; }, 1600));
    REQUIRE(waitFor([&] { return ticks == 2 && ink() == QColor("tomato"); }, 1600));
    emit events.stopAlarm();
    REQUIRE(!blink->isActive() && indicator->isHidden() && ink() == normal);
    spin(570);
    REQUIRE(ticks == 2 && ink() == normal);
    // Stopping preserves the alternating phase. Every new start also performs one immediate change.
    emit events.startAlarm();
    REQUIRE(blink->isActive() && ink() == normal);
    emit events.startAlarm();
    REQUIRE(ink() == QColor("tomato"));
    emit events.stopAlarm();
    REQUIRE(!blink->isActive() && indicator->isHidden() && ink() == normal);
    return 0;
}

int main(int argc, char **argv) {
#ifdef Q_OS_WIN
    if (qEnvironmentVariableIsSet(batchFixture)) {
        QCoreApplication fixture(argc, argv);
        return writePlaybackBatch();
    }
    if (qEnvironmentVariableIsSet(recordingFixture)) {
        QCoreApplication fixture(argc, argv);
        return runRecordingFixture();
    }
#endif
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QTemporaryDir folder;
    app.setOrganizationName("video-tests");
    app.setApplicationName("front");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
    REQUIRE(folder.isValid());
#ifdef Q_OS_WIN
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--pacing")
        return checkLocalPacing();
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--recording-files")
        return checkRecordingFiles();
#endif
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--archive-limit")
        return checkArchiveLimit();
    if (argc == 4 && QString::fromLatin1(argv[1]) == "--extensions")
        return checkExtensionButtons(QString::fromLocal8Bit(argv[2]), QString::fromLatin1(argv[3]),
                                     QString::fromLatin1(argv[3]) == "--duration");
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--drag")
        return checkDragControls();
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--sampling")
        return checkSamplingControls();
    REQUIRE(checkDirectPreview() == 0);
    REQUIRE(checkMediaSeparation() == 0);
    REQUIRE(checkArchiveDates() == 0);
#ifdef Q_OS_WIN
    REQUIRE(checkWindowsPlaybackViews() == 0);
#endif
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--catalog")
        return 0;
    REQUIRE(checkReviewControls() == 0);
    REQUIRE(checkDragControls() == 0);
    REQUIRE(checkSamplingControls() == 0);
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--controls")
        return 0;
    REQUIRE(argc == 4);
#ifdef Q_OS_WIN
    REQUIRE(checkLocalPacing() == 0);
    REQUIRE(checkRecordingFiles() == 0);
#endif
    const int port = QString::fromLatin1(argv[1]).toUShort();
    const int denied = QString::fromLatin1(argv[2]).toUShort();
    REQUIRE(port && denied);
    const bool auth = QString::fromLatin1(argv[3]) == "auth";
    const QString user = auth ? QStringLiteral("view@er") : QString();
    const QString password = auth ? QStringLiteral("stream@check") : QString();
    const QString url = "rtsp://127.0.0.1:%1/camera";
    QSettings().setValue("video/folder", folder.path());

    QStringList activity, hosts;
    VideoPage page;
    QObject::connect(&page, &VideoPage::activity, [&](const QString &s) { activity << s; });
    QObject::connect(&page, &VideoPage::selectedSourceChanged,
                     [&](int channel, const QString &ip) { hosts << QString::number(channel) + "/" + ip; });
    page.resize(660, 620);
    page.show();
    spin(70);
    REQUIRE(page.width() == 660 && page.selectedChannel() == 1);
    REQUIRE(page.channelIdle(1) && !page.channelIdle(0) && page.channelIdle(64) && !page.channelIdle(65));
    auto button = [&page](QString name) { return page.findChild<QToolButton *>(name); };
    REQUIRE(button("videoLayout4")->isChecked());
    auto *tabs = page.findChild<QTabWidget *>("videoTabs");
    QKeyEvent ctrlTab(QEvent::KeyPress, Qt::Key_Tab, Qt::ControlModifier);
    QApplication::sendEvent(tabs, &ctrlTab);
    REQUIRE(tabs->currentIndex() == 0);
    for (auto size : {QSize(394, 255), QSize(945, 710), QSize(1200, 760), QSize(660, 620)}) {
        page.resize(size);
        for (int count : {1, 6, 8, 9, 13, 16, 4}) {
            button(QString("videoLayout%1").arg(count))->click();
            spin(20);
            REQUIRE(page.size() == size);
            QRegion occupied;
            for (int i = 1; i <= 16; ++i) {
                auto *tile = page.findChild<QWidget *>(QString("videoTile%1").arg(i));
                REQUIRE(tile && tile->isVisible() == (i <= count));
                if (!tile->isVisible())
                    continue;
                const QRect box(tile->mapTo(&page, QPoint()), tile->size());
                REQUIRE(page.rect().contains(box) && !occupied.intersects(box));
                occupied += box;
            }
        }
    }
    auto *latest = button("btnShowAlarmImage");
    REQUIRE(latest && latest->isVisible() && latest->isEnabled());
    int requestsForImages = 0;
    QObject::connect(&page, &VideoPage::showAlarmImage, &page, [&] { ++requestsForImages; });
    latest->click();
    int noSource = -1;
    REQUIRE(requestsForImages == 1 && page.alarmFrame("127.0.0.1", &noSource).isNull() && noSource == 0);
    REQUIRE(checkAlarmIndicator(page) == 0 && requestsForImages == 1);
    auto *full = button("videoFull");
    QList<bool> requests;
    QObject::connect(&page, &VideoPage::fullscreenRequested, [&](bool on) { requests.append(on); });
    full->click();
    REQUIRE(full->isChecked() && requests == QList<bool>{true});
    page.setFullScreenMode(false); // the window's Escape shortcut updates the monitor
    REQUIRE(!full->isChecked() && requests.size() == 1);
    full->click();
    full->click();
    REQUIRE(!full->isChecked() && requests.size() == 3 && !requests.last());
    // Restoring four tiles must never leave the controls targeting an invisible channel.
    page.selectChannel(16);
    REQUIRE(page.findChild<QWidget *>("videoTile16")->isVisible());
    button("videoLayout4")->click();
    REQUIRE(page.selectedChannel() == 1 && !page.findChild<QWidget *>("videoTile16")->isVisible());
    page.selectChannel(4);
    auto *tile = page.findChild<QWidget *>("videoTile4");
    auto doubleClick = [tile] {
        QMouseEvent event(QEvent::MouseButtonDblClick, tile->rect().center(),
                          tile->mapToGlobal(tile->rect().center()), Qt::LeftButton, Qt::LeftButton, {});
        QApplication::sendEvent(tile, &event);
        spin(30);
    };
    doubleClick();
    REQUIRE(button("videoLayout1")->isChecked() && page.selectedChannel() == 4 && tile->isVisible());
    doubleClick();
    REQUIRE(button("videoLayout4")->isChecked() && page.selectedChannel() == 4 && tile->isVisible());

    // Notifications are synchronous. A stop in a listener must supersede a pending start.
    bool pending = true;
    const auto interrupt =
        QObject::connect(&page, &VideoPage::selectedSourceChanged, [&](int, const QString &) {
            if (pending) {
                pending = false;
                page.stopCurrent();
            }
        });
    REQUIRE(!page.playStream(url.arg(port), user, password, true));
    QObject::disconnect(interrupt);
    REQUIRE(!pending && page.channelIdle(4));
    const auto buffer = QObject::connect(&page, &VideoPage::activity, [&](const QString &s) {
        if (s.contains("正在缓冲"))
            page.stopAll();
    });
    REQUIRE(!page.playStream(url.arg(port), user, password, true));
    QObject::disconnect(buffer);
    REQUIRE(page.channelIdle(4));
    button("videoConfigure")->click();
    auto *direct = page.findChild<QCheckBox *>("videoDirectPreview");
    REQUIRE(direct && direct->isVisible() && !direct->isChecked());
    direct->click();
    REQUIRE(QSettings().value("video/directPreview").toBool());
    page.findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
    page.findChild<QPushButton *>("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(4).isNull(); }));
    REQUIRE(page.previewFrame(4).format() == QImage::Format_RGB888);
    REQUIRE(!page.channelIdle(4));
    REQUIRE(page.selectedHost().isEmpty() && button("videoSnapshot")->isEnabled());
    const auto frame = page.previewFrame(4);
    const auto before = tile->grab().toImage();
    const QJsonArray points{QJsonArray{30, 100}, QJsonArray{200, 100}, QJsonArray{200, 200},
                            QJsonArray{30, 200}};
    QJsonObject result{
        {"origin", "local"},
        {"width", frame.width()},
        {"height", frame.height() + 1},
        {"detections", QJsonArray{QJsonObject{{"label", "test"}, {"score", .95}, {"points", points}}}}};
    page.setDetections(4, result);
    REQUIRE(tile->grab().toImage() == before);
    result["height"] = frame.height();
    page.setDetections(4, result);
    REQUIRE(tile->grab().toImage() != before);
    page.setDetections(4, {});
    REQUIRE(tile->grab().toImage() == before);
    page.setDetections(4, result);
    spin(530);
    const auto expired = tile->grab().toImage();
    page.setDetections(4, {});
    REQUIRE(tile->grab().toImage() == expired);
    button("videoSnapshot")->click();
    REQUIRE(QDir(folder.path()).entryList({"CH04-*.jpg"}).size() == 1);
    button("videoRecord")->click();
    REQUIRE(button("videoRecord")->isChecked());
    REQUIRE(!page.playStream(url.arg(port), user, password, true));
    REQUIRE(!page.previewFrame(4).isNull());
    spin(1300);
    button("videoRecord")->click();
    REQUIRE(waitFor([&] { return !button("videoRecord")->isChecked(); }));

    // The previous frame must be inaccessible immediately, before the first RTSP frame.
    const auto beforeSwitch = hosts.size();
    REQUIRE(page.playStream(url.arg(port), user, password, true));
    REQUIRE(hosts.size() > beforeSwitch && hosts.last() == "4/" && !page.channelIdle(4));
    REQUIRE(page.previewFrame(4).isNull() && !button("videoSnapshot")->isEnabled());
    REQUIRE(waitFor([&] { return page.selectedHost() == "127.0.0.1"; }));
    REQUIRE(!page.previewFrame(4).isNull() && hosts.contains("4/127.0.0.1"));
    auto *retry = page.findChild<QCheckBox *>("videoRetry");
    REQUIRE(retry && retry->isEnabled() && retry->isChecked());
    retry->click();
    retry->click();
    QTemporaryDir samples;
    REQUIRE(samples.isValid());
    QSettings().setValue("media/photo", samples.path());
    REQUIRE(chooseAcquisition(tile, true));
    REQUIRE(waitFor([&] { return page.selectedHost().isEmpty(); }));
    REQUIRE(activity.join(' ').contains("已停止数据采集"));
    const auto taken = collectedImages(samples.path());
    REQUIRE(!taken.isEmpty() && collectionName(taken.first(), 4));
    REQUIRE(!QImage(samples.filePath(taken.first())).isNull());
    REQUIRE(page.previewFrame(4).isNull() && activity.join(' ').contains("后重连"));
    REQUIRE(waitFor([&] { return page.selectedHost() == "127.0.0.1"; }, 11000));
    REQUIRE(hosts.count("4/127.0.0.1") == 2);
    REQUIRE(page.previewFrame(4).format() == QImage::Format_RGB888);
    direct->click();
    REQUIRE(!QSettings().value("video/directPreview").toBool());
    REQUIRE(page.previewFrame(4).format() == QImage::Format_RGB888);
    REQUIRE(waitFor([&] { return page.selectedHost().isEmpty(); }));
    REQUIRE(!page.channelIdle(4));
    REQUIRE(taken == collectedImages(samples.path()));
    QSettings().remove("media/photo");
    const auto beforeStop = hosts.size();
    page.stopHost("127.0.0.2");
    REQUIRE(!page.channelIdle(4) && hosts.size() == beforeStop);
    page.stopHost("127.0.0.1"); // cancel the scheduled third connection
    REQUIRE(hosts.size() > beforeStop && hosts.last() == "4/" && page.channelIdle(4));
    REQUIRE(!button("videoEnd")->isEnabled());

    // A denied stream must never start a new session after the first rejection.
    page.selectChannel(2);
    REQUIRE(page.playStream(url.arg(denied), user, password, true));
    REQUIRE(waitFor([&] { return activity.join(' ').contains("视频访问被拒绝"); }));
    spin(3750);
    REQUIRE(!button("videoEnd")->isEnabled() && page.selectedHost().isEmpty());
    REQUIRE(!activity.join(' ').contains("stream") && !activity.join(' ').contains("view"));
    page.resize(1200, 650);
    page.setPlayback(true);
    auto *table = page.findChild<QTableWidget *>();
    REQUIRE(table && table->rowCount() == 2);
    for (int i = 0; i < 2; ++i) {
        table->setCurrentCell(i, 0);
        REQUIRE(waitFor([&] { return !page.previewFrame(0).isNull(); }));
    }
    auto *type = page.findChild<QComboBox *>("playbackKind");
    auto *channel = page.findChild<QComboBox *>("playbackChannel");
    type->setCurrentIndex(2);
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text().endsWith(".jpg"));
    channel->setCurrentIndex(1);
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 0 && page.previewFrame(0).isNull());
    channel->setCurrentIndex(4);
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1);

    // Exercise inclusive local calendar dates, both filename conventions and exact channel matching.
    const auto today = QDate::currentDate();
    auto image = [&](const QString &name, const QDateTime &stamp) {
        QFile photo(folder.filePath(name));
        return frame.save(photo.fileName()) && photo.open(QIODevice::ReadWrite) &&
               photo.setFileTime(stamp, QFileDevice::FileModificationTime);
    };
    REQUIRE(image("Ch1_before.jpg", QDateTime(today.addDays(-1), QTime(23, 59, 57))));
    REQUIRE(image("ALARM-CH01-after.JPG", QDateTime(today, QTime(0, 0, 3))));
    REQUIRE(image("CH10-other.png", QDateTime(today, QTime(0, 0, 5))));
    channel->setCurrentIndex(1);
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text() == "Ch1_before.jpg");
    auto *first = page.findChild<QDateEdit *>("playbackStartDate");
    auto *last = page.findChild<QDateEdit *>("playbackEndDate");
    first->setDate(today.addDays(-1));
    last->setDate(today.addDays(-1));
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text() == "Ch1_before.jpg");
    last->setDate(today);
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text() == "Ch1_before.jpg");
    type->setCurrentIndex(4);
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text() == "ALARM-CH01-after.JPG");
    table->setCurrentCell(0, 0);
    auto *save = page.findChild<QPushButton *>("playbackExport");
    auto *toggle = page.findChild<QPushButton *>("playbackToggle");
    auto *rate = page.findChild<QComboBox *>("playbackRate");
    REQUIRE(!page.previewFrame(0).isNull() && !save->isEnabled() && toggle->isEnabled());
    table->item(0, 0)->setCheckState(Qt::Checked);
    REQUIRE(save->isEnabled());
    table->item(0, 0)->setCheckState(Qt::Unchecked);
    REQUIRE(!save->isEnabled());
    toggle->click();
    REQUIRE(toggle->text() == "暂停");
    REQUIRE(waitFor([&] { return toggle->text() == "播放"; }, 1600));
    REQUIRE(!page.previewFrame(0).isNull() && table->currentRow() == 0);
    for (int width : {660, 860, 1200}) {
        page.resize(width, 550);
        spin(50);
        REQUIRE(page.width() == width);
        REQUIRE(toggle->width() >= toggle->minimumSizeHint().width());
        REQUIRE(rate->width() >= rate->minimumSizeHint().width());
    }
    page.findChild<QPushButton *>("playbackStop")->click();
    REQUIRE(!save->isEnabled() && page.previewFrame(0).isNull() && table->currentRow() == -1);
    page.findChild<QPushButton *>("playbackReset")->click();
    REQUIRE(first->date() == today.addDays(-20) && last->date() == today.addDays(1) &&
            table->rowCount() == 5);
    type->setCurrentIndex(1);
    applyPendingPlaybackFilters(page);
    REQUIRE(table->rowCount() == 1);
    table->setCurrentCell(0, 0);
    REQUIRE(waitFor([&] { return !page.previewFrame(0).isNull() && toggle->isEnabled(); }));
    auto *erase = page.findChild<QPushButton *>("playbackDelete");
    REQUIRE(!save->isEnabled() && !erase->isEnabled());
    table->item(0, 0)->setCheckState(Qt::Checked);
    REQUIRE(save->isEnabled() && erase->isEnabled());
    table->item(0, 0)->setCheckState(Qt::Unchecked);
    REQUIRE(!save->isEnabled() && !erase->isEnabled());
    page.stopAll();
    REQUIRE(!save->isEnabled() && !toggle->isEnabled() && page.previewFrame(0).isNull());
    page.setPlayback(false);
    REQUIRE(page.playStream(url.arg(port), user, password, true));
    REQUIRE(waitFor([&] { return page.selectedHost() == "127.0.0.1"; }));
    page.clearEncoding("127.0.0.1");
    page.pauseEncoding("127.0.0.2");
    REQUIRE(page.selectedHost() == "127.0.0.1");
    auto *rec = button("videoRecord");
    rec->click();
    REQUIRE(waitFor([&] { return rec->isChecked(); }));
    spin(1200);
    page.selectChannel(1);
    button("videoConfigure")->click();
    page.findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
    page.findChild<QPushButton *>("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull(); }));
    page.pauseEncoding("127.0.0.1");
    REQUIRE(page.previewFrame(2).isNull() && !page.channelIdle(2) && !page.previewFrame(1).isNull());
    page.resumeEncoding("127.0.0.2");
    REQUIRE(!page.channelIdle(2));
    page.resumeEncoding("127.0.0.1");
    REQUIRE(waitFor([&] { return !page.previewFrame(2).isNull(); }));
    REQUIRE(page.selectedChannel() == 1);
    page.selectChannel(2);
    REQUIRE(page.selectedHost() == "127.0.0.1" && !rec->isChecked());
    page.pauseEncoding("127.0.0.1");
    page.clearEncoding("127.0.0.1");
    page.resumeEncoding("127.0.0.1");
    REQUIRE(waitFor([&] { return page.channelIdle(2); }));
    REQUIRE(page.playStream(url.arg(port), user, password, true));
    REQUIRE(waitFor([&] { return page.selectedHost() == "127.0.0.1"; }));
    page.pauseEncoding("127.0.0.1");
    REQUIRE(button("videoEnd")->isEnabled());
    button("videoEnd")->click();
    page.resumeEncoding("127.0.0.1");
    REQUIRE(waitFor([&] { return page.channelIdle(2); }));
    button("videoConfigure")->click();
    page.findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
    page.findChild<QPushButton *>("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(2).isNull(); }));
    page.resumeEncoding("127.0.0.1");
    spin(600);
    REQUIRE(page.selectedHost().isEmpty() && !page.previewFrame(2).isNull());
    qInfo()
        << "PASS per-IP encoding pause and restore, clear, no manual recording restart, user cancellation";
    page.close();
    spin(3650);
    REQUIRE(page.channelIdle(2) && page.selectedHost().isEmpty() && page.previewFrame(2).isNull());
    qInfo() << "PASS: monitor layouts, snapshot, recording protection, reconnect, cancellation, denial and "
               "playback";
    return 0;
}
