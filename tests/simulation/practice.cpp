#include "desk/ConsoleStyle.h"
#include "ai/LocalAIPage.h"
#include "desk/CredentialStore.h"
#include "desk/Startup.h"
#include "desk/MonitorKeys.h"
#include "device/MonitorPanel.h"
#include "desk/Workbench.h"
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include "inspection/ReadOnlyWindow.h"
#include "onvif/ModelProbe.h"
#include "simulation/Isolation.h"
#include "simulation/SimDevice.h"
#include "tofu/TofuPage.h"
#include "video/VideoChannel.h"
#include "video/VideoPage.h"
#include <QTcpServer>
#include <QNetworkProxy>
#include <QStatusBar>
#include <QtEndian>

#define CHECK(expr) do { if (!(expr)) { qCritical() << "FAIL line" << __LINE__ << #expr; return 1; } } while (0)

namespace {
template<class Test> bool waitFor(Test ok, int ms = 6000) {
    QElapsedTimer clock;
    clock.start();
    while (!ok() && clock.elapsed() < ms) {
        QEventLoop loop;
        QTimer::singleShot(10, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return ok();
}

void capture(QWidget *widget, const QString &name) {
    const auto path = qEnvironmentVariable("TOFU_PRACTICE_CAPTURE");
    if (!path.isEmpty() && (!QDir().mkpath(path) || !widget->grab().save(QDir(path).filePath(name))))
        qFatal("Screenshot failed");
}
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("OfflinePractice");
    app.setStyle("Fusion");
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, tmp.path());
    QStandardPaths::setTestModeEnabled(true);
    QSettings().setValue("video/folder", tmp.filePath("media"));

    const auto choose = [](QString name) {
        QTimer::singleShot(40, qApp, [name] {
            auto *dialog = QApplication::activeModalWidget();
            if (!dialog)
                qFatal("Missing startup dialog");
            capture(dialog, "startup.png");
            if (name == "startLive")
                QTimer::singleShot(30, dialog, [dialog] {
                    auto *warning = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                    if (!warning || warning->defaultButton() != warning->button(QMessageBox::No))
                        qFatal("Live mode needs an explicit confirmation");
                    warning->button(QMessageBox::No)->click();
                    QTimer::singleShot(10, dialog, &QWidget::close);
                });
            dialog->findChild<QPushButton *>(name)->click();
        });
        return startup::choose();
    };
    CHECK(choose("startLive") == startup::Cancel);
    CHECK(choose("startReadOnly") == startup::Inspect);
    CHECK(choose("startSimulation") == startup::Simulate);
    console::theme();
    SimDevice server;
    CHECK(server.start());
    const quint16 c = server.devicePort(), d = server.tofuPort();
    CHECK(!isolation::enterSimulation(0, d) && !isolation::enterSimulation(c, c));
    CHECK(isolation::enterSimulation(c, d) && !isolation::enterSimulation(d, c));
    CHECK(!isolation::controlAllowed("192.0.2.5", c) && !isolation::dataAllowed("192.0.2.5", d));
    CHECK(!isolation::controlAllowed("127.0.0.1", d) && !isolation::dataAllowed("127.0.0.1", c));
    CHECK(!vault::supported());
    QTcpServer trap;
    trap.setProxy(QNetworkProxy::NoProxy);
    CHECK(trap.listen(QHostAddress::LocalHost, 0));
    const auto port = trap.serverPort();
    const QString addr = "127.0.0.1";
    CameraWire::Session session;
    bool blocked = false;
    QObject::connect(&session, &CameraWire::Session::response,
                     [&](int, QByteArray, QString reason, QByteArray) { blocked = reason == isolation::notice(); });
    session.start(addr, port, {}, true);
    CHECK(blocked && !session.ready());
    onvif::ModelProbe probe;
    const QUrl endpoint(QString("http://127.0.0.1:%1/onvif/device_service").arg(port));
    probe.enqueue(endpoint);
    CHECK(!probe.busy() && !probe.single(endpoint, {}, {}));
    media::Channel channel;
    bool refused = false;
    QObject::connect(&channel, &media::Channel::status, [&](QString msg, bool) { refused = msg == isolation::notice(); });
    CHECK(!channel.start({media::Source::Http, endpoint.toString()}, {}) && refused);

    Store store(tmp.filePath("practice.sqlite"));
    CHECK(store.error.isEmpty());
    store.operatorName = "离线演练";
    Workbench window(store, 2);
    auto *tofu = window.findChild<TofuPage *>();
    auto *device = window.findChild<DevicePage *>();
    CHECK(tofu && device);
    tofu->connectDevice(addr, port);
    CHECK(!tofu->connectedPort());
    int frames = 0, logins = 0, drops = 0, alarms = 0;
    QObject::connect(tofu, &TofuPage::imageReady, [&] { ++frames; });
    QObject::connect(device, &DevicePage::monitorReady, [&](QString ip, bool auth) { logins += ip == addr && auth; });
    QObject::connect(device, &DevicePage::monitorEnded, [&] { ++drops; });
    QObject::connect(tofu, &TofuPage::alarmImage, [&](QString ip, int p, QByteArray jpeg) {
        alarms += ip == addr && p == d && !QImage::fromData(jpeg).isNull();
    });
    CHECK(window.attachSimulation(server));
    window.show();
    window.resize(1400, 860);
#ifdef Q_OS_WIN
    auto *mast = window.findChild<QWidget *>("mast");
    auto *home = window.findChild<QPushButton *>("tofuReturnHome");
    auto *disconnectAll = window.findChild<QPushButton *>("stopAll");
    CHECK(mast && home && disconnectAll && !mast->isVisible() && home->isVisible() &&
          tofu->isVisible() && disconnectAll->isVisible());
    home->click();
    CHECK(mast->isVisible() && !home->isVisible() && !tofu->isVisible());
    window.findChild<QPushButton *>("practicePreview")->click();
    CHECK(!mast->isVisible() && home->isVisible() && tofu->isVisible());
#endif
    auto button = [&](QString id) {
        auto *b = window.findChild<QPushButton *>(id);
        if (!b || !b->isEnabled())
            qFatal("Cannot click %s", qPrintable(id));
        b->click();
    };
    auto rows = [&](QString kind) {
        QSqlQuery q(store.db);
        q.prepare("SELECT COUNT(*) FROM event WHERE kind=? AND channel=1");
        q.addBindValue(kind);
        return q.exec() && q.next() ? q.value(0).toInt() : -1;
    };
    auto *fault = window.findChild<QComboBox *>("practiceFault");
    auto *log = window.findChild<QPlainTextEdit *>("practiceMessages");
    CHECK(fault && log && !window.findChild<QCheckBox *>("loginStartup"));
    CHECK(!window.findChild<QPushButton *>("appRestart")->isEnabled());
    CHECK(!window.findChild<QPushButton *>("databaseSettings")->isEnabled());
    CHECK(waitFor([&] { return logins == 1 && frames >= 2 && tofu->hasPreview(); }));
    CHECK(!trap.hasPendingConnections() && tofu->connectedPort() == d && rows("逐帧") > 0);
    CHECK(store.profiles().size() == 1 && store.profiles().first().control == c);
    capture(&window, "practice.png");
    bool configured = false;
    QTimer::singleShot(50, &window, [&] {
        auto *popup = QApplication::activeModalWidget();
        if (!popup)
            return;
        auto *j = popup->findChild<QKeySequenceEdit *>("monitorKey_lampon");
        auto *k = popup->findChild<QKeySequenceEdit *>("monitorKey_lampoff");
        auto *arm = popup->findChild<QCheckBox *>("monitorKeysArmed");
        auto *save = popup->findChild<QPushButton *>("keysSave");
        if (!j || !k || !save || !arm || j->keySequence() != QKeySequence("J") ||
            k->keySequence() != QKeySequence("K") || arm->isChecked()) {
            popup->close();
            return;
        }
        capture(popup, "practice-shortcuts.png");
        arm->click();
        k->setKeySequence(QKeySequence("H"));
        save->click();
        configured = !popup->isVisible();
        if (!configured)
            popup->close();
    });
    button("shortcutSettings");
    CHECK(configured && QSettings().value("desktop/monitorKey/lampoff").toString() == "H");
    auto *monitor = window.findChild<QAbstractButton *>("goto视频监控");
    CHECK(monitor);
#ifdef Q_OS_WIN
    auto *playbackPage = window.findChild<QAbstractButton *>("goto视频回放");
    auto *strip = window.findChild<QWidget *>("playbackControls");
    auto *pictures = window.findChild<QAbstractButton *>("playbackPhotos");
    auto *movies = window.findChild<QAbstractButton *>("playbackMovies");
    CHECK(playbackPage && strip && pictures && movies);
    playbackPage->click();
    for (auto size : {QSize(1404, 785), QSize(1366, 740), QSize(1280, 690), QSize(1024, 595), QSize(956, 530)}) {
        window.resize(size);
        for (auto *mode : {pictures, movies}) {
            mode->click();
            QApplication::processEvents();
            CHECK(waitFor([&] {
                return mode->isChecked() && strip->isVisible() && strip->height() > 0 &&
                       strip->visibleRegion().boundingRect() == strip->rect() &&
                       strip->mapTo(&window, QPoint(0, strip->height())).y() <= window.statusBar()->y();
            }, 1000));
        }
    }
    window.resize(1400, 860);
    qInfo("PASS Windows playback controls visible (photos and movies)");
#endif
    monitor->click();
    auto *panel = window.findChild<MonitorPanel *>();
    CHECK(panel && panel->isVisible() && MonitorKeys::bindings().size() == 23);
    auto *indicator = panel->findChild<QLabel *>("practiceSpotStatus");
    CHECK(indicator && indicator->text() == "仅演练");
    int outputs = 0;
    const auto lens = QObject::connect(panel, &MonitorPanel::moveLens, [&] { ++outputs; });
    const auto modify = QObject::connect(panel, &MonitorPanel::modify, [&] { ++outputs; });
    const auto tx = QObject::connect(panel, &MonitorPanel::transmissionRequested, [&] { ++outputs; });
    for (const auto &name : {"btnPtzApertureIn", "btnPtzApertureOut"}) {
        auto *key = panel->findChild<QPushButton *>(name);
        CHECK(key && key->isVisible() && key->isEnabled());
        panel->ensureWidgetVisible(key);
        bool pressed = false;
        const auto held = QObject::connect(key, &QPushButton::pressed, [&] {
            pressed = indicator->text().contains("按住 " + key->text());
        });
        key->click();
        QObject::disconnect(held);
        CHECK(pressed && indicator->text() == "仅演练");
    }
    window.activateWindow();
    panel->setFocus();
    CHECK(waitFor([&] { return window.isActiveWindow(); }));
    auto keyEvent = [panel](int key, QEvent::Type type) {
        QKeyEvent event(type, key, Qt::NoModifier);
        QApplication::sendEvent(panel, &event);
    };
    keyEvent(Qt::Key_K, QEvent::KeyPress);
    CHECK(indicator->text() == "仅演练");
    keyEvent(Qt::Key_K, QEvent::KeyRelease);
    keyEvent(Qt::Key_J, QEvent::KeyPress);
    CHECK(indicator->text().contains("按住 +"));
    capture(&window, "practice-keys.png");
    keyEvent(Qt::Key_J, QEvent::KeyRelease);
    CHECK(indicator->text() == "仅演练");
    keyEvent(Qt::Key_H, QEvent::KeyPress);
    CHECK(indicator->text().contains("按住 −"));
    QEvent away(QEvent::WindowDeactivate);
    QApplication::sendEvent(panel, &away);
    CHECK(indicator->text() == "仅演练");
    keyEvent(Qt::Key_H, QEvent::KeyRelease);
    CHECK(outputs == 0);
    QObject::disconnect(lens);
    QObject::disconnect(modify);
    QObject::disconnect(tx);
    button("practicePreview");
    button("practiceLog");
    CHECK(log->isVisible() && log->toPlainText().contains("8888") && log->toPlainText().contains("8089"));
    button("practiceLog");
    button("practiceSettings");
    CHECK(device->isVisible());
    button("practicePreview");
    CHECK(tofu->isVisible());
    fault->setCurrentIndex(1);
    button("practiceInspect");
    auto *view = window.findChild<ReadOnlyWindow *>();
    CHECK(view && view->isVisible());
    button("readOnlyStart");
    CHECK(waitFor([&] { return view->findChild<QLabel *>("readOnlyValue6")->text().startsWith("0x"); }));
    capture(view, "inspection.png");
    // WA_DeleteOnClose queues destruction. Flush this window's close before
    // the next inspection, so findChild cannot return its hidden controls.
    CHECK(view->close());
    QCoreApplication::sendPostedEvents(view, QEvent::DeferredDelete);
    CHECK(!window.findChild<ReadOnlyWindow *>());
    // Exercise suppression with an explicit two-second interval on every platform.
    window.findChild<QSpinBox *>("desktop/alarmPhotoGap")->setValue(2);
    button("practiceAlarm");
    CHECK(waitFor([&] { return alarms == 1 && rows("告警") == 1; }));
    QDirIterator photos(tmp.filePath("media"), {"*.jpg", "*.jpeg"}, QDir::Files, QDirIterator::Subdirectories);
    CHECK(photos.hasNext() && QImage(photos.next()).size() == QSize(480, 270));
    button("practiceAlarm");
    CHECK(waitFor([&] { return alarms == 2 && rows("告警") == 2; }));
    {
        QSqlQuery last(store.db);
        CHECK(last.exec("SELECT data FROM event WHERE kind='告警' ORDER BY id DESC LIMIT 1") && last.next());
        const auto event = QJsonDocument::fromJson(last.value(0).toByteArray()).object();
        CHECK(event["SnapshotSkipped"] == "interval" && event["SnapshotGapSeconds"] == 2);
    }
    button("practiceEvents");
    CHECK(!tofu->isVisible());
    button("practicePreview");
    // Exercise the original 48M form through the wire, including a rejected
    // change. The dialog must name exactly this session's simulated endpoint.
    auto *tabs = tofu->findChild<QTabWidget *>("tofuPages");
    CHECK(tabs);
    tabs->setCurrentIndex(5);
    auto *read = tofu->findChild<QPushButton *>("protocolImageRead");
    auto *apply = tofu->findChild<QPushButton *>("protocolImageApply");
    auto *info = tofu->findChild<QLabel *>("protocolImageInfo");
    auto *state = tofu->findChild<QLabel *>("protocolImageStatus");
    auto *field = tofu->findChild<QComboBox *>("protocolImageField");
    auto *value = tofu->findChild<QComboBox *>("protocolImageValue");
    CHECK(read && apply && info && field && value && state);
    auto refresh = [&] {
        read->click();
        return waitFor([&] { return read->isEnabled() && !state->text().contains("正在读取"); });
    };
    auto write = [&](int wanted) {
        value->setCurrentIndex(wanted);
        if (!apply->isEnabled()) {
            qCritical() << "write blocked" << info->text() << state->text();
            return false;
        }
        QTimer review;
        QObject::connect(&review, &QTimer::timeout, &review, [&] {
            auto *confirm = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!confirm || !confirm->isVisible())
                return;
            review.stop();
            if (!confirm->text().contains(QString("127.0.0.1:%1").arg(d)) ||
                confirm->defaultButton() != confirm->button(QMessageBox::Cancel))
                qFatal("Unexpected destination or confirmation default");
            confirm->button(QMessageBox::Yes)->click();
        });
        review.start(10);
        apply->click();
        if (review.isActive())
            return false;
        const bool ok = refresh();
        qInfo() << "field" << field->currentText() << value->currentText() << state->text() << info->text();
        return ok;
    };
    CHECK(refresh());
    CHECK(write(1) && state->text().contains("值一致"));
    fault->setCurrentIndex(2);
    CHECK(write(2) && state->text().contains("不同") && info->text().contains("红外"));
    fault->setCurrentIndex(0);
    field->setCurrentIndex(1);
    auto *model = tofu->findChild<QLabel *>("protocolModel");
    CHECK(model && write(6) && state->text().contains("值一致") && model->text().contains("鸟类"));
    capture(&window, "model-readback.png");
    button("practiceInspect");
    auto *bird = window.findChild<ReadOnlyWindow *>();
    CHECK(bird && bird->isVisible());
    button("readOnlyStart");
    CHECK(waitFor([&] { return bird->findChild<QLabel *>("readOnlyValue6")->text() == "0x27"; }));
    CHECK(bird->findChild<QLabel *>("readOnlyValue4")->text().contains("鸟"));
    capture(bird, "bird-inspection.png");
    bird->close();
    tabs->setCurrentIndex(0);
    button("practiceAI");
    auto *ai = window.findChild<LocalAIPage *>();
    CHECK(ai->isVisible() && ai->findChild<QComboBox *>("aiSource")->currentIndex() == 1);
    CHECK(ai->findChild<QLineEdit *>("aiPlugin")->text().endsWith("example_numpy.py"));
    if (app.arguments().size() == 2) {
        ai->findChild<QLineEdit *>("aiPython")->setText(app.arguments().at(1));
        button("aiStart");
        auto detected = [&] {
            const auto r = ai->currentResult();
            return r["origin"] == "local" && r["backend"] == "custom" && r["width"] == 480 &&
                   r["height"] == 270 && r["class_names"].toArray() == QJsonArray{"red"} &&
                   r["detections"].toArray().size() == 1;
        };
        if (!waitFor(detected, 25000)) {
            qCritical() << ai->findChild<QLabel *>("aiStatus")->text();
            return 1;
        }
        const auto first = ai->currentResult();
        CHECK(waitFor([&] {
            const auto next = ai->currentResult();
            return detected() && next["id"] != first["id"] && next["source"] != first["source"] &&
                   next["detections"].toArray().first().toObject()["points"] !=
                       first["detections"].toArray().first().toObject()["points"];
        }));
        capture(&window, "custom.png");
        button("aiStop");
    }
    button("practicePreview");
    fault->setCurrentIndex(2);
    fault->setCurrentIndex(3);
    fault->setCurrentIndex(4);
    const auto old = frames;
    button("practiceDrop");
    CHECK(waitFor([&] { return drops > 0; }));
    button("practiceReconnect");
    CHECK(waitFor([&] { return logins >= 2 && frames > old + 1 && tofu->hasPreview(); }));
    CHECK(fault->currentIndex() == 0 && !trap.hasPendingConnections());
    tabs->setCurrentIndex(5);
    CHECK(refresh() && model->text().contains("鸟类"));
#ifdef Q_OS_WIN
    if (app.arguments().size() == 1) {
        monitor->click();
        button("showDeviceTest");
        auto *dialog = window.findChild<QDialog *>("deviceTestWindow");
        auto *run = window.findChild<QPushButton *>("deviceTestSimulate");
        auto *halt = window.findChild<QPushButton *>("deviceTestStop");
        auto *manual = window.findChild<QPushButton *>("deviceTestPass");
        auto *results = window.findChild<QTableWidget *>("deviceTestSummary");
        auto *records = window.findChild<QTableWidget *>("deviceTestLog");
        auto *progress = window.findChild<QProgressBar *>("deviceTestProgress");
        auto *status = window.findChild<QLabel *>("deviceTestStatus");
        auto *mode = window.findChild<QTabBar *>("deviceTestMode");
        auto *items = window.findChild<QTableWidget *>("deviceTestItems");
        CHECK(dialog && run && halt && manual && results && records && progress && status && mode && items);
        CHECK(waitFor([&] { return run->isVisible() && run->isEnabled(); }));
        CHECK(mode->isVisible() && mode->currentIndex() == 1 && items->rowCount() == 9 &&
              !items->item(0, 0)->flags().testFlag(Qt::ItemIsUserCheckable));
        QList<QByteArray> arrived;
        QList<bool> accepted;
        QObject observer;
        QObject::connect(&server, &SimDevice::motionReceived, &observer,
                         [&](const QByteArray &packet, bool ok) {
                             arrived.append(packet);
                             accepted.append(ok);
                         });
        const auto up = QByteArray::fromHex("07ff070008000817");
        const auto stop = QByteArray::fromHex("07ff070000000007");
        const auto zoomIn = QByteArray::fromHex("07ff030020000023");
        const auto zoomStop = QByteArray::fromHex("07ff030060000063");
        const QList<QByteArray> expected{
            up, stop, QByteArray::fromHex("07ff07001000081f"), stop,
            QByteArray::fromHex("07ff070004080013"), stop, QByteArray::fromHex("07ff070002080011"), stop,
            zoomIn, zoomStop, QByteArray::fromHex("07ff030040000043"), zoomStop,
            QByteArray::fromHex("07ff07000300020c"), // save temporary preset 2
            QByteArray::fromHex("07ff07004b003284"), // 359.50° + 1.00° wraps to 0.50°
            QByteArray::fromHex("07ff07004d001e72"), // 0.70° to -0.30°
            QByteArray::fromHex("07ff07005f026cd4"), // 6.40× to 6.20×
            QByteArray::fromHex("07ff070007000210"), QByteArray::fromHex("07ff07000500020e")};
        // A second real loopback client supplies a pre-existing preset at a
        // different position. Observe cleanup via the protocol, not UI text.
        CameraWire::Session witness;
        QByteArray pose, answer;
        QObject::connect(&witness, &CameraWire::Session::response, &observer,
                         [&](int code, const QByteArray &value, const QString &issue, const QByteArray &) {
                             if (code == 0x0C08 && issue.isEmpty())
                                 pose = value;
                             if (code == 0x0D0C)
                                 answer = value;
                         });
        auto observe = [&] {
            pose.clear();
            witness.start(addr, c, {}, true);
            return waitFor([&] { return witness.idle(); }) && witness.request(0x0D08, QByteArray(1, 1)) &&
                   waitFor([&] { return witness.idle() && pose.size() == 14; });
        };
        auto send = [&](const QByteArray &packet, int response = 0) {
            answer.clear();
            return witness.request(0x0D0C, packet) && waitFor([&] { return !answer.isEmpty(); }) &&
                   answer == QByteArray(1, char(response));
        };
        auto verifyPose = [&](const QByteArray &wanted) {
            pose.clear();
            return waitFor([&] { return pose == wanted; });
        };
        CHECK(observe());
        const auto firstPose = pose;
        CHECK(send(CameraWire::presetCommand(7, CameraWire::Preset::Set, 1)));
        CHECK(send(CameraWire::panoramaHeading(7, 35950, false)));
        CHECK(send(CameraWire::scanPosition(7, true, 70, false)));
        CHECK(send(CameraWire::podCommand(7, 3, CameraWire::Pod::Ratio, 640)));
        QByteArray initialPose(14, 0);
        qToBigEndian<quint16>(640, initialPose.data());
        qToBigEndian<qint32>(35950, initialPose.data() + 2);
        qToBigEndian<qint32>(70, initialPose.data() + 6);
        CHECK(firstPose != initialPose && verifyPose(initialPose));
        auto startCheck = [&] {
            arrived.clear();
            accepted.clear();
            button("deviceTestSimulate");
            return !run->isEnabled() && halt->isEnabled() && !manual->isEnabled();
        };
        auto finished = [&](int row, const QString &text) {
            return !halt->isEnabled() && !server.motionActive() && results->rowCount() == row + 1 &&
                   results->item(row, 1)->text() == text;
        };
        fault->setCurrentIndex(1);
        CHECK(startCheck() && waitFor([&] { return finished(0, "正常"); }, 26000));
        CHECK(arrived == expected && accepted.size() == expected.size() && !accepted.contains(false));
        CHECK(progress->value() == 9 && records->rowCount() == 10 && results->item(0, 2)->text() == "9");
        for (int i = 2; i <= 7; ++i)
            CHECK(records->item(i, 3)->text().contains("已确认停止"));
        CHECK(records->item(6, 3)->text().contains("0.20×") && records->item(7, 3)->text().contains("-0.20×"));
        CHECK(records->item(8, 3)->text().contains("预置位 2") && records->item(9, 3)->text().count("0.00°") == 2);
        CHECK(status->text().contains("聚焦未验证"));
        CHECK(items->item(7, 1)->text() == "预置位回调" && items->item(8, 1)->text() == "定位误差");
        capture(dialog, "practice-device-check.png");
        fault->setCurrentIndex(0);
        CHECK(verifyPose(initialPose) && send(CameraWire::presetCommand(7, CameraWire::Preset::Go, 2), 3));
        witness.cancel();
        QTcpSocket other;
        other.setProxy(QNetworkProxy::NoProxy);
        other.connectToHost(QHostAddress::LocalHost, server.devicePort());
        CHECK(waitFor([&] { return other.state() == QAbstractSocket::ConnectedState; }));
        CHECK(startCheck() && waitFor([&] { return server.motionActive(); }));
        // A second controller must not take over the same direction, or stop
        // the simulated head between the movement and the telemetry report.
        const auto compete = CameraWire::encode(0x0D0C, up) + CameraWire::encode(0x0D0C, stop);
        CHECK(other.write(compete) == compete.size());
        CHECK(waitFor([&] { return accepted.size() >= 3; }));
        CHECK(accepted == (QList<bool>{true, false, false}) && server.motionActive());
        button("deviceTestStop");
        CHECK(waitFor([&] { return finished(1, "已停止") && arrived.size() == 4; }));
        CHECK(arrived.first() == up && arrived.last() == stop && results->item(1, 5)->text() == "8");
        CHECK(other.write(compete) == compete.size());
        CHECK(waitFor([&] { return arrived.size() == 6; }));
        CHECK(accepted.at(4) && accepted.at(5) && !server.motionActive());
        other.abort();
        qInfo() << "PASS exclusive simulation motion, competing move and stop rejected, released on cancel";
        fault->setCurrentIndex(2);
        CHECK(startCheck() && waitFor([&] { return finished(2, "异常"); }));
        CHECK(arrived == QList<QByteArray>{up} && accepted == QList<bool>{false} &&
              results->item(2, 3)->text() == "2" && status->text().contains("拒绝"));
        fault->setCurrentIndex(4);
        CHECK(startCheck() && waitFor([&] { return finished(3, "异常"); }));
        CHECK(arrived.isEmpty() && status->text().contains("超时"));
        fault->setCurrentIndex(0);
        CHECK(startCheck() && waitFor([&] { return server.motionActive(); }));
        button("practiceDrop");
        CHECK(waitFor([&] { return finished(4, "异常") || finished(4, "已停止"); }));
        CHECK(waitFor([&] { return !run->isEnabled() && !tofu->connectedPort(); }));
        button("practiceReconnect");
        CHECK(waitFor([&] { return run->isEnabled() && tofu->hasPreview(); }));
        CHECK(startCheck() && waitFor([&] { return server.motionActive(); }));
        dialog->close();
        CHECK(waitFor([&] { return finished(5, "已停止"); }));
        button("showDeviceTest");
        CHECK(startCheck() && waitFor([&] { return server.motionActive(); }));
        const auto original = store.profiles().first();
        auto changed = original;
        changed.control = port; // Another loopback listener, outside the simulation allowlist.
        CHECK(store.save(changed));
        CHECK(waitFor([&] { return finished(6, "已停止") && !run->isEnabled(); }));
        run->click();
        CHECK(results->rowCount() == 7 && !trap.hasPendingConnections());
        auto *practiceState = window.findChild<QLabel *>("practiceState");
        CHECK(practiceState && !tofu->connectedPort() && practiceState->text() == "数据已断开");
        // Restore the exercise fixture before testing global disconnect. A
        // profile edit alone must not reconnect or restart the aborted test.
        CHECK(store.save(original) && !run->isEnabled() && !tofu->connectedPort());
        const int previousFrames = frames;
        button("practiceReconnect");
        CHECK(waitFor([&] { return run->isEnabled() && frames > previousFrames && tofu->hasPreview(); }));
        CHECK(!halt->isEnabled() && !server.motionActive() && !trap.hasPendingConnections() &&
              results->rowCount() == 7);
        CHECK(observe() && pose == initialPose);
        CHECK(startCheck() && waitFor([&] { return arrived.size() == 9 && server.motionActive(); }, 16000));
        CHECK(arrived.last() == zoomIn);
        button("deviceTestStop");
        const bool zoomStopped = waitFor([&] { return finished(7, "已停止") && arrived.size() == 10; });
        if (!zoomStopped)
            qWarning() << "Zoom cancel" << arrived.size() << accepted << server.motionActive()
                       << results->rowCount() << status->text();
        CHECK(zoomStopped);
        CHECK(arrived.last() == zoomStop && accepted.last() && verifyPose(initialPose));
        CHECK(arrived.size() == 10);
        // Interrupt after all three offsets but before recall. Closing the
        // exclusive peer must restore the pose and reclaim its scratch slot.
        CHECK(startCheck() && waitFor([&] { return arrived.size() == 16; }, 20000));
        CHECK(arrived == expected.mid(0, 16) && !accepted.contains(false));
        button("deviceTestStop");
        CHECK(waitFor([&] { return finished(8, "已停止"); }));
        CHECK(verifyPose(initialPose) && send(CameraWire::presetCommand(7, CameraWire::Preset::Go, 2), 3));
        CHECK(send(CameraWire::presetCommand(7, CameraWire::Preset::Go, 1)) && verifyPose(firstPose));
        CHECK(send(CameraWire::presetCommand(7, CameraWire::Preset::Remove, 1)));
        witness.cancel();
        arrived.clear();
        mode->setCurrentIndex(0);
        CHECK(items->rowCount() == 10 && items->item(7, 1)->text() == "聚焦 +" &&
              items->item(7, 2)->text() == "待检" && items->item(7, 3)->text() == "—" &&
              items->item(9, 1)->text() == "预置位 100" && progress->maximum() == 10 && !progress->value());
        for (int i = 5; i < 10; ++i)
            items->item(i, 0)->setCheckState(Qt::Unchecked);
        button("deviceTestStart");
        CHECK(progress->maximum() == 5 && manual->isEnabled() && !mode->isEnabled());
        for (int i = 0; i < 5; ++i)
            button("deviceTestPass");
        CHECK(finished(9, "正常") && arrived.isEmpty() && !trap.hasPendingConnections());
        CHECK(mode->isEnabled() && items->item(7, 3)->text() == "—" && items->item(8, 3)->text() == "—");
        mode->setCurrentIndex(1);
        CHECK(progress->maximum() == 9 && items->rowCount() == 9 && arrived.isEmpty());
        // Cancel after the simulator has received the first stop but before
        // it can reply. A second stop must not be sent during teardown.
        auto cancelBeforeAck = QObject::connect(&server, &SimDevice::motionReceived, &observer,
                                               [&](const QByteArray &packet, bool ok) {
            if (packet == stop && ok && halt->isEnabled())
                button("deviceTestStop");
        });
        CHECK(startCheck() && waitFor([&] { return finished(10, "已停止"); }));
        QObject::disconnect(cancelBeforeAck);
        CHECK(observe() && pose == firstPose);
        CHECK(arrived == (QList<QByteArray>{up, stop}) && !accepted.contains(false));
        witness.cancel();
        qInfo() << "PASS exactly one stop on cancel before acknowledgement";
        // Cancel from the receiver before it has even queued the move reply.
        // Disconnect alone also stops the simulator, so count the actual packets.
        auto cancelOnMove = QObject::connect(&server, &SimDevice::motionReceived, &observer,
                                             [&](const QByteArray &packet, bool ok) {
            if (packet == up && ok && halt->isEnabled())
                button("deviceTestStop");
        });
        for (int i = 0; i < 3; ++i) {
            fault->setCurrentIndex(i % 2);
            CHECK(startCheck() && waitFor([&] { return finished(11 + i, "已停止") && arrived.size() == 2; }));
            CHECK(observe() && pose == firstPose);
            CHECK(arrived == (QList<QByteArray>{up, stop}) && accepted == (QList<bool>{true, true}));
            witness.cancel();
        }
        QObject::disconnect(cancelOnMove);
        qInfo() << "PASS cancellation during move receipt delivers exactly one stop in all three cases";
        dialog->close();
        qInfo() << "PASS simulation-only PTZ, zoom and stops, preset recall and error, position and preset"
                   " rollback, cancel, reject, timeout, disconnect, close, changed endpoint and manual no-send";

        // Exercise the real workbench guard as well as VideoPage's standalone test.
        // The paired simulator is still logged in, but this tile is a local demo.
        auto *video = window.findChild<VideoPage *>();
        auto *configure = window.findChild<QToolButton *>("videoConfigure");
        auto *source = window.findChild<QComboBox *>("videoMode");
        auto *snap = window.findChild<QToolButton *>("videoSnapshot");
        CHECK(video && configure && source && snap && configure->isVisible());
        video->selectChannel(1);
        configure->click();
        source->setCurrentIndex(source->findText("合成源"));
        CHECK(source->currentText() == "合成源");
        button("videoStart");
        CHECK(waitFor([&] { return snap->isEnabled() && !video->previewFrame(1).isNull(); }));
        auto *tile = video->findChild<QWidget *>("videoTile1");
        CHECK(tile && tile->isVisible());
        const QPoint point = tile->rect().center();
        QEnterEvent enter(point, point, tile->mapToGlobal(point));
        QApplication::sendEvent(tile, &enter);
        auto *tools = tile->findChild<QWidget *>("flowPanel");
        CHECK(tools && tools->isVisible());
        for (auto id : {"btnCalcEnergy", "btnFlowAlarmImage", "btnFlowSnap", "btnFlowVideo", "btnVideoRate"}) {
            auto *action = tools->findChild<QToolButton *>(id);
            CHECK(action && action->isVisible() && action->isEnabled());
        }
        const auto selectedGeneration = video->selectedGeneration();
        auto *rate = tools->findChild<QToolButton *>("btnVideoRate");
        rate->click();
        CHECK(rate->isChecked() && video->selectedGeneration() == selectedGeneration &&
              tofu->connectedPort() == d && !trap.hasPendingConnections());
        capture(&window, "practice-flow.png");
        video->stopCurrent();
        qInfo() << "PASS Windows local preview controls in the paired simulation workbench";
    }
#endif
    button("stopAll");
    auto *summary = window.findChild<QLabel *>("practiceState");
    CHECK(!tofu->connectedPort() && summary && summary->text() == "数据已断开");
    for (int mode : {3, 1, 0}) {
        fault->setCurrentIndex(mode);
        CHECK(summary->text() == "数据已断开");
    }
    window.close();
    CHECK(!tofu->connectedPort());
    qInfo() << "PASS startup, isolation, dual login, frames, alarm archive, read-only window and recovery";
    return 0;
}
