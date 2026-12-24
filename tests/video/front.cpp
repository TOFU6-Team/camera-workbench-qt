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

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir folder;
    app.setOrganizationName("video-tests");
    app.setApplicationName("front");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
    REQUIRE(folder.isValid() && argc == 4);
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
    REQUIRE(page.channelIdle(1) && !page.channelIdle(0) && !page.channelIdle(17));
    auto button = [&page](QString name) { return page.findChild<QToolButton *>(name); };
    REQUIRE(button("videoLayout4")->isChecked());
    for (int count : {1, 6, 8, 9, 13, 16, 4}) {
        button(QString("videoLayout%1").arg(count))->click();
        spin(20);
        for (int i = 1; i <= 16; ++i) {
            auto *tile = page.findChild<QWidget *>(QString("videoTile%1").arg(i));
            REQUIRE(tile && tile->isVisible() == (i <= count));
        }
    }
    // Restoring four tiles must never leave the controls targeting an invisible channel.
    page.selectChannel(16);
    REQUIRE(page.findChild<QWidget *>("videoTile16")->isVisible());
    button("videoLayout4")->click();
    REQUIRE(page.selectedChannel() == 1 && !page.findChild<QWidget *>("videoTile16")->isVisible());
    page.selectChannel(4);
    button("videoConfigure")->click();
    page.findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
    page.findChild<QPushButton *>("videoStart")->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(4).isNull(); }));
    REQUIRE(!page.channelIdle(4));
    REQUIRE(page.selectedHost().isEmpty() && button("videoSnapshot")->isEnabled());
    auto *tile = page.findChild<QWidget *>("videoTile4");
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
    REQUIRE(waitFor([&] { return page.selectedHost().isEmpty(); }));
    REQUIRE(page.previewFrame(4).isNull() && activity.join(' ').contains("后重连"));
    REQUIRE(waitFor([&] { return page.selectedHost() == "127.0.0.1"; }, 11000));
    REQUIRE(hosts.count("4/127.0.0.1") == 2);
    REQUIRE(waitFor([&] { return page.selectedHost().isEmpty(); }));
    REQUIRE(!page.channelIdle(4));
    const auto beforeStop = hosts.size();
    page.stopCurrent(); // cancel the scheduled third connection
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
    page.setPlayback(false);
    page.stopAll();
    qInfo() << "PASS: monitor layouts, snapshot, recording protection, reconnect, cancellation, denial and playback";
    return 0;
}
