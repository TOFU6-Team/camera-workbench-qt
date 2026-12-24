#include "device/WiperSimulator.h"
#include "desk/ConsoleStyle.h"
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include "device/MonitorPanel.h"
#include <QtWidgets>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QUuid>

namespace {
#define CHECK(test)                                                                                          \
    do {                                                                                                     \
        if (!(test)) {                                                                                       \
            qCritical() << __LINE__ << #test;                                                                \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)

template <class F> bool waitFor(F ready, int ms = 2500) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return ready();
}

const char *const samples[] = {"01060037001039C8",
                               "010600380001C9C7",
                               "01060037000439C7",
                               "01060037008039A4",
                               "01060037004039F4",
                               "0106003A00016807",
                               "011001B100030600140009000AD4A8",
                               "010601B000014811",
                               "010601B0000089D1",
                               "011001B1000306000000000000B4AE",
                               "010600178000580E"};

quint16 crc(const QByteArray &bytes) {
    quint16 value = 0xffff;
    for (quint8 b : bytes) {
        value ^= b;
        for (int n = 0; n < 8; ++n)
            value = (value >> 1) ^ ((value & 1) ? 0xa001 : 0);
    }
    return value;
}

bool demoCheck(QDir output) {
    DevicePage page;
    QWidget host;
    host.resize(300, 650);
    auto *panel = qobject_cast<MonitorPanel *>(page.createMonitorPanel(&host));
    CHECK(panel);
    panel->resize(host.size());
    host.show();
    QApplication::processEvents();
    auto *open = panel->findChild<QPushButton *>("monitorWiperDemo");
    CHECK(open && open->isHidden() && !open->isEnabled());
    open->click();
    CHECK(!panel->findChild<WiperSimulator *>());
    page.setMaintenanceAdmin(true);
    CHECK(open->isVisible() && open->isEnabled());
    panel->ensureWidgetVisible(open, 0, 32);
    CHECK(host.grab().save(output.filePath("wiper-entry.png")));
    open->click();
    QApplication::processEvents();
    auto *visible = panel->findChild<WiperSimulator *>();
    CHECK(visible && visible->isVisible());
    auto &demo = *visible;
    auto *rig = demo.findChild<QWidget *>("virtualWiper");
    auto *client = demo.findChild<QTcpSocket *>("wiperClient");
    auto *peer = demo.findChild<QTcpSocket *>("wiperPeer");
    CHECK(rig && peer && client && client->peerAddress().isLoopback() && peer->peerAddress().isLoopback());
    CHECK(client->peerPort() == peer->localPort() && peer->peerPort() == client->localPort());
    QList<QByteArray> frames;
    QList<qint64> times;
    int receipts = 0;
    bool sawAutomatic = false;
    QObject::connect(&demo, &WiperSimulator::exchanged, &demo,
                     [&](const QByteArray &request, const QByteArray &reply, qint64 when) {
                         const auto inside = request.mid(10, request.size() - 13);
                         if (request != CameraWire::encode(0x0D0C, QByteArray(1, 7) + inside) ||
                             reply != CameraWire::encode(0x0D0C, QByteArray(1, 0)) || crc(inside))
                             qFatal("Incorrect wiper packet or response");
                         frames << inside;
                         times << when;
                         ++receipts;
                         sawAutomatic |= rig->property("automatic").toBool();
                     });
    auto angle = [rig] { return rig->property("angle").toDouble(); };
    auto moving = [rig] { return rig->property("moving").toBool(); };
    auto home = [rig] { return rig->property("zero").toDouble(); };
    auto key = [&](const char *name) { return demo.findChild<QPushButton *>(name); };
    for (auto *name : {"ptnStart", "ptnStop", "ptnZero", "ptnClear", "ptnAutoMan", "ptnLeft", "ptnRight"})
        CHECK(key(name) && key(name)->isVisible());
    auto check = [&](const char *hex) {
        return !frames.isEmpty() && frames.takeFirst() == QByteArray::fromHex(hex);
    };
    key("ptnStart")->click();
    CHECK(moving() && waitFor([&] { return angle() > 28; }));
    CHECK(demo.grab().save(output.filePath("wiper-moving.png")));
    CHECK(waitFor([&] { return angle() < -10; }));
    key("ptnZero")->click();
    CHECK(waitFor([&] { return !moving() && angle() == 0; }));
    key("ptnClear")->click();
    CHECK(check("01060037001039C8") && check("01060037000439C7") && check("0106003A00016807"));
    for (auto *name : {"ptnLeft", "ptnRight"}) {
        auto *button = key(name);
        auto mouse = [button](bool down) {
            const QPointF point(button->rect().center());
            QMouseEvent e(down ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease, point,
                          button->mapToGlobal(point), Qt::LeftButton, down ? Qt::LeftButton : Qt::NoButton,
                          Qt::NoModifier);
            QApplication::sendEvent(button, &e);
        };
        const auto before = angle();
        mouse(true);
        CHECK(moving() &&
              waitFor([&] { return (angle() - before) * (button == key("ptnLeft") ? -1 : 1) > 7; }));
        CHECK(button->isDown() && check(button == key("ptnLeft") ? "01060037008039A4" : "01060037004039F4"));
        mouse(false);
        CHECK(!moving());
        CHECK(check("010600380001C9C7") && frames.isEmpty());
    }
    times.clear();
    auto *mode = key("ptnAutoMan");
    CHECK(mode->text() == "手动");
    mode->click();
    CHECK(mode->text() == "自动" && frames.size() == 1);
    mode->click();
    key("ptnStop")->click();
    CHECK(mode->text() == "手动" && waitFor([&] { return frames.size() == 8; }));
    CHECK(sawAutomatic && !rig->property("automatic").toBool());
    CHECK(waitFor([&] { return !moving() && angle() == 0; }));
    for (int i = 1; i < times.size(); ++i)
        CHECK(times[i] - times[i - 1] >= 48);
    for (const auto &bytes : frames)
        CHECK(crc(bytes) == 0);
    CHECK(check("011001B100030600140009000AD4A8") && check("010601B000014811") && check("010601B0000089D1"));
    CHECK(check("011001B1000306000000000000B4AE") && check("010600380001C9C7") && check("01060037000439C7"));
    CHECK(check("010600380001C9C7") && check("01060037000439C7"));
    for (auto *value : samples)
        CHECK(crc(QByteArray::fromHex(value)) == 0);
    CHECK(crc(QByteArray::fromHex("010600380001C9C6")) != 0);
    auto *adjust = demo.findChild<QLineEdit *>("lineEdit_adjust");
    auto *hint = demo.findChild<QLabel *>("virtualWiperAdjustHint");
    CHECK(adjust && adjust->isVisible() && hint && hint->isVisible());
    auto edit = [adjust](const QString &text) {
        adjust->setText(text);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(adjust, &enter);
    };
    for (auto *bad : {"-1", "2001", "1.1", "not-a-number"}) {
        edit(bad);
        CHECK(frames.isEmpty() && hint->text().contains("整数"));
    }
    for (auto pair : {qMakePair("0", "0106001E0000E9CC"), qMakePair("2000", "0106001E07D0EA60")}) {
        edit(pair.first);
        CHECK(frames.size() == 1 && hint->text() == "…");
        CHECK(waitFor([&] { return frames.size() == 2; }) && check(pair.second) && check("010600178000580E"));
        CHECK(rig->property("current").toInt() == QString(pair.first).toInt());
        CHECK(hint->text() == QString("模拟微调 %1 mA").arg(pair.first));
    }
    edit("741");
    CHECK(frames.size() == 1 && hint->text() == "…");
    QEvent interrupted(QEvent::WindowDeactivate);
    QApplication::sendEvent(&demo, &interrupted);
    CHECK(!waitFor([&] { return frames.size() > 1; }, 130) && rig->property("current").toInt() == 2000 &&
          hint->text().contains("回车") && !hint->text().contains("741"));
    frames.clear();
    auto *right = key("ptnRight");
    right->pressed();
    CHECK(waitFor([&] { return angle() > 14; }));
    QFocusEvent focus(QEvent::FocusOut);
    QApplication::sendEvent(right, &focus);
    CHECK(!moving() && check("01060037004039F4") && check("010600380001C9C7") && frames.isEmpty());
    key("ptnClear")->click();
    CHECK(check("0106003A00016807") && home() == angle() && home() > 14);
    auto *left = key("ptnLeft");
    left->pressed();
    CHECK(waitFor([&] { return angle() < home() - 12; }));
    left->released();
    CHECK(check("01060037008039A4") && check("010600380001C9C7"));
    times.clear();
    key("ptnStart")->click();
    CHECK(moving() && waitFor([&] { return qAbs(angle() - home()) > 8; }));
    key("ptnStop")->click();
    CHECK(!moving() && waitFor([&] { return times.size() == 3 && !moving() && angle() == home(); }));
    CHECK(times.at(2) - times.at(1) >= 48 && check("01060037001039C8") && check("010600380001C9C7") &&
          check("01060037000439C7"));
    CHECK(demo.grab().save(output.filePath("wiper-demo.png")));
    mode->click();
    QEvent deactivate(QEvent::WindowDeactivate);
    QApplication::sendEvent(&demo, &deactivate);
    CHECK(!waitFor([&] { return frames.size() > 1; }, 130));
    CHECK(check("011001B100030600140009000AD4A8") && !rig->property("automatic").toBool() &&
          mode->text() == "手动");
    key("ptnStart")->click();
    QApplication::sendEvent(&demo, &deactivate);
    CHECK(!moving() && check("01060037001039C8") && check("010600380001C9C7"));
    key("ptnStart")->click();
    CHECK(moving());
    peer->abort();
    CHECK(waitFor([&] { return !moving() && !key("ptnStart")->isEnabled(); }));
    CHECK(demo.findChild<QPlainTextEdit *>("virtualWiperLog")->toPlainText().contains("模拟连接已中断"));
    demo.close();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(!panel->findChild<WiperSimulator *>());
    open->click();
    auto *second = panel->findChild<WiperSimulator *>();
    CHECK(second && second->isVisible());
    auto *otherRig = second->findChild<QWidget *>("virtualWiper");
    CHECK(otherRig && otherRig->property("zero").toDouble() == 0 && !otherRig->property("moving").toBool());
    second->findChild<QPushButton *>("ptnStart")->click();
    CHECK(otherRig->property("moving").toBool());
    page.setMaintenanceAdmin(false);
    CHECK(!otherRig->property("moving").toBool() && !second->isVisible() && !open->isEnabled() &&
          open->isHidden());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    page.setMaintenanceAdmin(true);
    open->click();
    auto *third = panel->findChild<WiperSimulator *>();
    CHECK(third && third->isVisible());
    auto *serverSide = third->findChild<QTcpSocket *>("wiperPeer");
    auto *thirdRig = third->findChild<QWidget *>("virtualWiper");
    auto *button = third->findChild<QPushButton *>("ptnStart");
    CHECK(serverSide && thirdRig && button);
    CHECK(serverSide->write(CameraWire::encode(0x0D0C, QByteArray(1, 1))) > 0);
    serverSide->flush();
    button->click();
    CHECK(!button->isEnabled() && !thirdRig->property("moving").toBool());
    third->close();
    qInfo() << "PASS monitor wiper simulator, admin entry, 7 buttons, motion, new origin, return, focus, 50 "
               "ms FIFO, 0-2000 mA, CRC, disconnect, revoked access, loopback acknowledgements"
            << receipts;
    return true;
}

// Only the ordinary monitor goes through the application session. Its peer is
// a synthetic, authenticated camera on a temporary loopback port.
bool ordinaryCheck(QDir output) {
    using namespace CameraWire;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    const QString account = "fixture", secret = QUuid::createUuid().toString();
    DevicePage page;
    QWidget host;
    auto *panel = qobject_cast<MonitorPanel *>(page.createMonitorPanel(&host));
    CHECK(panel);
    host.resize(280, 790);
    panel->resize(host.size());
    host.show();
    auto *mode = panel->findChild<QComboBox *>("monitorWiperMode");
    auto *raw = panel->findChild<QSpinBox *>("monitorWiper");
    auto *apply = panel->findChild<QPushButton *>("monitorSetWiper");
    CHECK(mode && raw && apply && !mode->isEnabled() && !apply->isEnabled());
    CHECK(!panel->findChild<QPushButton *>("ptnLeft"));
    panel->present(ip, true, false, false, 0, {{0x0B44, QByteArray::fromHex("0000")}}, 0x0B44);
    CHECK(!mode->isEnabled() && !apply->isEnabled() && mode->currentIndex() == 0);
    panel->present(ip, true, false, false, 0, {{0x0B44, QByteArray::fromHex("0001")}}, 0x0B44);
    CHECK(!mode->isEnabled() && !apply->isEnabled() && mode->currentData().toInt() == 1);
    page.setMonitorTarget(ip);
    CHECK(page.connectFromMonitor(ip, server.serverPort(), account, secret));
    CHECK(waitFor([&] { return server.hasPendingConnections(); }));
    auto *peer = server.nextPendingConnection();
    auto expect = [&](int code, const QByteArray &data = {}) {
        const auto packet = encode(code, data);
        return waitFor([&] { return peer->bytesAvailable() >= packet.size(); }) &&
               peer->read(packet.size()) == packet;
    };
    CHECK(expect(0x0A01, loginPayload(ip, account, secret)));
    peer->write(encode(0x0A01, QByteArray(1, 0)));
    for (int code : {0x0E05, 0x0B1E}) {
        CHECK(expect(code));
        peer->write(example(code));
    }
    const QList<QPair<int, QByteArray>> reads{{0x0B09, QByteArray(2, 0)},
                                              {0x0B13, QByteArray(1, 9) + ip.toLatin1()},
                                              {0x0B34, QByteArray(17, 0)},
                                              {0x0B05, QByteArray::fromHex("000500")},
                                              {0x0B20, QByteArray::fromHex("0010")},
                                              {0x0D08, QByteArray::fromHex("00010000003700")},
                                              {0x0B44, QByteArray::fromHex("0001")}};
    for (const auto &read : reads) {
        CHECK(expect(read.first, read.first == 0x0D08 ? QByteArray(1, 1) : QByteArray()));
        peer->write(encode(read.first, read.second));
    }
    CHECK(waitFor([&] { return mode->isEnabled() && apply->isEnabled(); }));
    CHECK(mode->isVisible() && mode->currentData().toInt() == 1 && raw->value() == 1);
    panel->ensureWidgetVisible(mode, 0, 0);
    CHECK(host.grab().save(output.filePath("wiper-mode.png")));
    // A selected and logged-in device must not receive the simulator's frames.
    page.setMaintenanceAdmin(true);
    panel->findChild<QPushButton *>("monitorWiperDemo")->click();
    auto *dialog = panel->findChild<WiperSimulator *>();
    CHECK(dialog && dialog->isVisible());
    dialog->findChild<QPushButton *>("ptnStart")->click();
    CHECK(dialog->findChild<QWidget *>("virtualWiper")->property("moving").toBool());
    dialog->close();
    page.setMaintenanceAdmin(false);
    CHECK(!waitFor([&] { return peer->bytesAvailable() != 0; }, 100));
    auto press = [mode](int code) {
        QKeyEvent down(QEvent::KeyPress, code, Qt::NoModifier), up(QEvent::KeyRelease, code, Qt::NoModifier);
        QApplication::sendEvent(mode, &down);
        QApplication::sendEvent(mode, &up);
    };
    auto confirm = [&](bool accept, bool switchChannel = false) {
        bool shown = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &page, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                shown = box->text().contains(ip);
                if (switchChannel)
                    page.setMonitorTarget("127.0.0.2");
                box->button(accept ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        timer.start(25);
        apply->click();
        return shown;
    };
    auto verify = [&](int wanted, int returned) {
        CHECK(raw->value() == wanted && !peer->bytesAvailable() && confirm(true));
        CHECK(expect(0x0B45, QByteArray(1, char(wanted))) && !apply->isEnabled());
        peer->write(encode(0x0B45, QByteArray(1, 0)));
        CHECK(expect(0x0B44));
        peer->write(encode(0x0B44, QByteArray(1, 0) + char(returned)));
        CHECK(waitFor([&] { return apply->isEnabled(); }));
        CHECK(raw->value() == returned && mode->currentData().toInt() == returned);
        return true;
    };
    press(Qt::Key_Up);
    CHECK(raw->value() == 0 && confirm(false) && !peer->bytesAvailable());
    CHECK(confirm(true, true) && !mode->isEnabled() && !apply->isEnabled());
    page.setMonitorTarget(ip);
    CHECK(mode->currentData().toInt() == 1 && !peer->bytesAvailable());
    press(Qt::Key_Up);
    CHECK(verify(0, 0));
    press(Qt::Key_Down);
    CHECK(verify(1, 1));
    QTimer::singleShot(25, &page, [] {
        if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            dialog->setIntValue(255);
            dialog->accept();
        }
    });
    press(Qt::Key_Down);
    CHECK(verify(255, 2) && mode->currentText() == "2");
    peer->abort();
    CHECK(waitFor([&] { return !mode->isEnabled() && !apply->isEnabled(); }));
    CHECK(mode->currentIndex() == -1);
    qInfo()
        << "PASS ordinary wiper, login, confirmation, cancel, switch, 0/1, raw 255, mismatch and disconnect";
    return true;
}
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir temp;
    if (!temp.isValid())
        return 2;
    app.setOrganizationName("wiper-test");
    app.setApplicationName("wiper");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    app.setStyle("Fusion");
    console::theme();
    if (app.arguments().value(1) == "--demo") {
        WiperSimulator demo;
        demo.show();
        return app.exec();
    }
    QDir output(app.arguments().value(1, temp.path()));
    return output.mkpath(".") && demoCheck(output) && ordinaryCheck(output) ? 0 : 1;
}
