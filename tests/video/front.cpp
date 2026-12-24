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

#define REQUIRE(condition)                                                                                  \
    do {                                                                                                    \
        if (!(condition)) {                                                                                 \
            qCritical() << "Video front-end check failed at" << __LINE__ << #condition;                     \
            return 1;                                                                                       \
        }                                                                                                   \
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
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QTemporaryDir folder;
    app.setOrganizationName("video-tests");
    app.setApplicationName("front");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
    REQUIRE(folder.isValid());
    if (argc == 4 && QString::fromLatin1(argv[1]) == "--extensions")
        return checkExtensionButtons(QString::fromLocal8Bit(argv[2]), QString::fromLatin1(argv[3]),
                                     QString::fromLatin1(argv[3]) == "--duration");
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--drag")
        return checkDragControls();
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--sampling")
        return checkSamplingControls();
    REQUIRE(checkReviewControls() == 0);
    REQUIRE(checkDragControls() == 0);
    REQUIRE(checkSamplingControls() == 0);
    if (argc == 2 && QString::fromLatin1(argv[1]) == "--controls")
        return 0;
    REQUIRE(argc == 4);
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
    const auto interrupt = QObject::connect(&page, &VideoPage::selectedSourceChanged,
                                           [&](int, const QString &) {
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
    page.findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
    page.findChild<QPushButton *>("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(4).isNull(); }));
    REQUIRE(!page.channelIdle(4));
    REQUIRE(page.selectedHost().isEmpty() && button("videoSnapshot")->isEnabled());
    const auto frame = page.previewFrame(4);
    const auto before = tile->grab().toImage();
    const QJsonArray points{QJsonArray{30, 100}, QJsonArray{200, 100}, QJsonArray{200, 200}, QJsonArray{30, 200}};
    QJsonObject result{{"origin", "local"}, {"width", frame.width()}, {"height", frame.height() + 1},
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
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text().endsWith(".jpg"));
    channel->setCurrentIndex(1);
    REQUIRE(table->rowCount() == 0 && page.previewFrame(0).isNull());
    channel->setCurrentIndex(4);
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
    REQUIRE(table->rowCount() == 2);
    auto *first = page.findChild<QDateEdit *>("playbackStartDate");
    auto *last = page.findChild<QDateEdit *>("playbackEndDate");
    first->setDate(today.addDays(-1));
    last->setDate(today.addDays(-1));
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text() == "Ch1_before.jpg");
    last->setDate(today);
    REQUIRE(table->rowCount() == 2);
    type->setCurrentIndex(4);
    REQUIRE(table->rowCount() == 1 && table->item(0, 0)->text() == "ALARM-CH01-after.JPG");
    table->setCurrentCell(0, 0);
    auto *save = page.findChild<QPushButton *>("playbackExport");
    auto *toggle = page.findChild<QPushButton *>("playbackToggle");
    auto *rate = page.findChild<QComboBox *>("playbackRate");
    REQUIRE(!page.previewFrame(0).isNull() && save->isEnabled() && !toggle->isEnabled());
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
    REQUIRE(table->rowCount() == 1);
    table->setCurrentCell(0, 0);
    REQUIRE(waitFor([&] { return !page.previewFrame(0).isNull() && toggle->isEnabled(); }));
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
