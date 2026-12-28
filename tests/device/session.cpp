// Offscreen GUI and synthetic local peers. The firmware receiver uses loopback TCP 5555.
#include "../callback_guard.h"
#ifdef Q_OS_WIN
static constexpr int initialHandSpeed = 20;
#else
static constexpr int initialHandSpeed = 13;
#endif
#include "device/DevicePage.h"
#include "device/DeviceSettings.h"
#include "control_peer.h"
#include "device/Panorama.h"
#include "desk/ConsoleStyle.h"
#include "query_simulation.h"
#include <QApplication>
#include <QDateTime>
#include <QScopeGuard>
#include <algorithm>
#include <functional>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QElapsedTimer>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QTreeWidget>
#include "device/ParameterFile.h"
#include <QTemporaryDir>
#include <QPlainTextEdit>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QRadioButton>
#include <QScrollArea>
#include <QSlider>
#include <QSettings>
#include <QDoubleSpinBox>
#include <QtEndian>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QTcpServer>
#include <QUuid>
#include <QThread>
#include <QNetworkProxy>

using namespace CameraWire;
namespace {
template <typename Condition> bool waitFor(Condition condition, int limit = 5000) {
    QElapsedTimer clock;
    clock.start();
    while (!condition() && clock.elapsed() < limit) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return condition();
}

bool panoramaPreferences() {
    QSettings preferences;
    QLabel thumbnail;
    int requests = 0;
    auto check = [&](int before, int key, int after) {
        Panorama window(nullptr, &thumbnail);
        QObject::connect(&window, &Panorama::startRequested, &window, [&] { ++requests; });
        QObject::connect(&window, &Panorama::aimRequested, &window, [&] { ++requests; });
        QObject::connect(&window, &Panorama::packet, &window, [&] { ++requests; });
        window.show();
        QCoreApplication::processEvents();
        for (auto name : {"scanMode", "scanClickMode"}) {
            auto *box = window.findChild<QComboBox *>(name);
            if (!box || !box->isVisible() || !box->isEnabled() || box->currentIndex() != before)
                return false;
            if (key) {
                QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
                QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
                QApplication::sendEvent(box, &press);
                QApplication::sendEvent(box, &release);
            }
            if (box->currentIndex() != after)
                return false;
        }
        window.clearDevice();
        return !requests && !window.running() && !window.canAim() &&
               window.findChild<QComboBox *>("scanMode")->currentIndex() == after &&
               window.findChild<QComboBox *>("scanClickMode")->currentIndex() == after;
    };
    if (!check(1, 0, 1) || !check(1, Qt::Key_Up, 0) || !check(0, 0, 0) || !check(0, Qt::Key_Down, 1) ||
        !check(1, 0, 1))
        return false;
    preferences.setValue("Scan/RunMode", 2);
    preferences.setValue("Scan/ClickFunction", -1);
    const bool valid = check(0, 0, 0);
    preferences.remove("Scan");
    if (valid)
        qInfo() << "PASS panorama scan/click preferences, invalid fallback, no automatic action";
    return valid;
}

// A TCP accept alone must not unlock control. Exercise reconnects on the same page
// and reject an unsolicited model frame started before its read request.
bool connectionChecks() {
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    if (!server.listen(QHostAddress::LocalHost, 0))
        return false;
    QStringList statuses;
    DevicePage page;
    page.setHost("127.0.0.1");
    page.setPort(server.serverPort());
    auto *query = page.findChild<QPushButton *>("deviceQuery");
    auto *connect = page.findChild<QPushButton *>("deviceConnect");
    auto *list = page.findChild<QListWidget *>();
    QObject::connect(&page, &DevicePage::controlStatus, &page,
                     [&](const QString &ip, int port, const QString &s) {
                         if (ip != "127.0.0.1" || port != server.serverPort())
                             qFatal("Status addressed to the wrong endpoint");
                         statuses << s;
                     });
    if (!query || !connect || !list)
        return false;
    const auto stale = encode(0x0B1E, QByteArray::fromHex("0014"));
    auto modelFrame = example(0x0B1E);
    modelFrame[3] = char(0x34);
    modelFrame[11] = char(quint8(modelFrame.at(11)) ^ 0x34);
    for (int attempt = 0; attempt < 4; ++attempt) {
        statuses.clear();
        (attempt == 1 ? query : connect)->click();
        if (!waitFor([&] { return server.hasPendingConnections(); }))
            return false;
        auto *peer = server.nextPendingConnection();
        auto expect = [&](int cmd) {
            auto frame = encode(cmd);
            return waitFor([&] { return peer->bytesAvailable() >= frame.size(); }) &&
                   peer->read(frame.size()) == frame;
        };
        if (!expect(0x0E05))
            return false;
        if (attempt == 3) {
            page.stopAll();
            const int count = statuses.size();
            if (!waitFor([&] { return peer->state() == QAbstractSocket::UnconnectedState; }) ||
                statuses.size() != count || statuses.last() != "已取消" || !query->isEnabled())
                return false;
            continue;
        }
        if (attempt == 0)
            peer->write(encode(0x0E05, QByteArray(1, 3)));
        else
            peer->write(example(0x0E05) + stale.left(8));
        if (!expect(0x0B1E))
            return false;
        if (attempt == 0)
            peer->write(encode(0x0B1E, QByteArray(1, 3)));
        else
            peer->write(stale.mid(8) + modelFrame);
        if (attempt == 2) {
            if (!waitFor([&] { return statuses.contains("匿名会话"); }) || !expect(0x0B09))
                return false;
            peer->abort();
        }
        if (!waitFor([&] { return query->isEnabled(); }))
            return false;
        if (attempt == 0 && (statuses.contains("匿名会话") || statuses.last() != "会话失败" ||
                             !peer->readAll().isEmpty()))
            return false;
        if (attempt == 1) {
            if (statuses.last() != "查询成功" || !peer->readAll().isEmpty() ||
                !list->item(1)->text().endsWith("✓"))
                return false;
            if (QGuiApplication::platformName() == "offscreen") {
                for (auto *b : page.findChildren<QPushButton *>())
                    if (b->text() == "复制结果")
                        b->click();
                const auto copy = QApplication::clipboard()->text();
                if (!copy.contains(QString::fromLatin1(modelFrame.toHex(' ').toUpper())) ||
                    copy.contains("合成示例"))
                    return false;
            }
        }
        if (attempt == 2 && statuses.last() != "连接中断")
            return false;
    }
    return true;
}

#include "acquisition.h"
#include "panorama_strip.h"

// Exercise the monitor widget on its own, before integrating the rest of the shell.
bool monitorChecks() {
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    if (!server.listen(QHostAddress::LocalHost, 0))
        return false;
    const QString ip = "127.0.0.1";
    const QString account = "fixture", secret = QUuid::createUuid().toString();
    QList<bool> ready, ended, scalingChanges;
    QList<int> forwarded;
    DevicePage page;
    QWidget host;
    QWidget *panel = page.createMonitorPanel(&host);
    panel->resize(270, 620);
    host.resize(panel->size());
    host.show();
    auto button = [&](const QString &id) { return panel->findChild<QPushButton *>(id); };
#ifdef Q_OS_WIN
    {
        int opened = 0;
        QObject observer;
        QObject::connect(&page, &DevicePage::parametersRequested, &observer, [&] { ++opened; });
        button("monitorParameters")->click();
        auto *prompt = panel->findChild<QMessageBox *>("monitorSelectDevice");
        if (!prompt || !prompt->isVisible() || !prompt->windowTitle().contains("4") ||
            !prompt->text().contains("选择设备") || opened || server.hasPendingConnections())
            return false;
        prompt->accept();
        qInfo("PASS Windows monitor parameter shortcut stays on monitor without a selected device");
    }
#endif
    auto *up = button("motion8"), *zoom = button("monitorZoomIn"), *apply = button("monitorSetAI");
    auto *mode = panel->findChild<QComboBox *>("monitorAI");
    auto *type = panel->findChild<QCheckBox *>("monitorClass0");
    auto *pip = panel->findChild<QComboBox *>("monitorPip");
    auto *rain = panel->findChild<QSpinBox *>("monitorWiper");
    auto *table = panel->findChild<QTableWidget *>("monitorReadings");
    auto *fence = button("monitorFence");
    auto *overview = button("monitorOverview");
    auto *warning = panel->findChild<QLabel *>("monitorWarning");
    auto *id = panel->findChild<QSpinBox *>("monitorPtzId");
    auto *manualUp = page.findChild<QPushButton *>("deviceMotion8");
    auto *manualId = page.findChild<QSpinBox *>("devicePtzId");
    if (!up || !zoom || !mode || !type || !apply || !pip || !rain || !table || !fence ||
        !warning || !id || !manualUp || !manualId || !overview || !overview->isVisible() ||
        up->isEnabled() || apply->isEnabled() || manualUp->isEnabled())
        return false;
    QObject::connect(&page, &DevicePage::monitorReady, &page, [&](const QString &address, bool authenticated) {
        if (address == ip)
            ready << authenticated;
    });
    QObject::connect(&page, &DevicePage::monitorEnded, &page, [&](const QString &address, bool retryable) {
        if (address == ip)
            ended << retryable;
    });
    QObject::connect(&page, &DevicePage::controlReading, &page,
                     [&](const QString &address, int code, const QByteArray &payload) {
                         if (address == ip && !payload.isEmpty())
                             forwarded << code;
                     });
    page.setMonitorTarget(ip);
    QTcpSocket *peer = nullptr;
    auto commandBytes = [&] { return controlBytes(peer); };
    auto expect = [&](int code, const QByteArray &data = {}) {
        const auto frame = encode(code, data);
        if (!waitFor([&] { return commandBytes() >= frame.size(); }) || peer->read(frame.size()) != frame) {
            qCritical() << "Monitor frame mismatch, expected command" << hex(code);
            return false;
        }
        return true;
    };
    auto begin = [&] {
        if (!page.connectFromMonitor(ip, server.serverPort(), account, secret) ||
            !waitFor([&] { return server.hasPendingConnections(); }))
            return false;
        peer = server.nextPendingConnection();
        return expect(0x0A01, loginPayload(ip, account, secret));
    };
    if (page.connectFromMonitor(ip, 0, {}, {}) || page.connectFromMonitor(ip, server.serverPort(), account, {}) ||
        !begin() || !ready.isEmpty())
        return false;
    peer->write(encode(0x0A01, QByteArray(1, 0)));
    for (const int code : {0x0E05, 0x0B1E}) {
        if (!expect(code))
            return false;
        peer->write(example(code));
    }
    const QList<QPair<int, QByteArray>> reads{
        {0x0B09, QByteArray(2, 0)},                 {0x0B13, QByteArray(1, 9) + ip.toLatin1()},
        {0x0B34, QByteArray(17, 0)},                {0x0B05, QByteArray::fromHex("000500")},
        {0x0B20, QByteArray::fromHex("0010")},      {0x0D08, QByteArray::fromHex("00010000003700")},
        {0x0B44, QByteArray::fromHex("0001")}};
    for (const auto &read : reads) {
        if (!expect(read.first, read.first == 0x0D08 ? QByteArray(1, 1) : QByteArray()) ||
            up->isEnabled() || manualUp->isEnabled())
            return false;
        peer->write(encode(read.first, read.second));
    }
    if (!waitFor([&] { return up->isEnabled() && apply->isEnabled(); }) || ready != QList<bool>{true} ||
        forwarded != QList<int>{0x0E05, 0x0B1E, 0x0B09, 0x0B13, 0x0B34} || mode->currentData().toInt() != 0 ||
        !type->isChecked() || type->text() != "无人机" || pip->currentData().toInt() != 16 ||
        rain->value() != 1 || table->item(0, 1)->text() != model(5) ||
        table->item(1, 1)->text() != "ALG0003" || table->item(2, 1)->text() != "SW_B002" ||
        !overview->isEnabled() || !manualUp->isEnabled() || id->value() != 7 || commandBytes())
        return false;

    // The default selection alone must never send the five device changes.
    QString acquisitionHost;
    QByteArray preamble;
    int modeChanges = 0;
    QObject::connect(&page, &DevicePage::acquisitionRequested, &page, [&](const QString &host) {
        acquisitionHost = host;
        const auto *photo = panel->findChild<QSpinBox *>("monitorCameraId");
        if (!photo || photo->value() != 3)
            return;
        const int addr = photo->value();
        const auto inner = QByteArray(1, char(addr)) + char(0xff) + char(addr) +
                           QByteArray::fromHex("12080000") + char(addr + 0x1a);
        preamble = encode(0x0B16, QByteArray(228, 0)) + encode(0x0B33, QByteArray::fromHex("0dff00")) +
                   encode(0x0D0C, inner) + encode(0x0B28, pack(0x0B27, {}, {0})) +
                   encode(0x0B0A, pack(0x0B09, {}, {0, 0, 0, 0, 0}));
    });
    QObject::connect(&page, &DevicePage::modeConfirmed, &page,
                     [&](const QString &host) { modeChanges += host == ip; });
    mode->setCurrentIndex(mode->findData(7));
    apply->click();
    QCoreApplication::processEvents();
    const auto reference =
        QByteArray::fromHex("eb900000000b1600e4") + QByteArray(228, 0) +
        QByteArray::fromHex("f9fa90eb900000000b3300030dff00c9fa90eb900000000d0c000803ff03120800001df1fa90eb90"
                            "0000000b2800010022fa90eb900000000b0a000900000000000000000008fa90");
    if (acquisitionHost != ip || mode->currentData().toInt() != 0 || commandBytes() || modeChanges ||
        preamble != reference)
        return false;
    qInfo() << "PASS acquisition entry: in-memory five-frame original preamble, zero writes to camera";
    if (!setupChecks(page, peer, reference) || commandBytes() || modeChanges)
        return false;
    for (int n : {16, 32, 64, 128}) {
        auto *gate = panel->findChild<QRadioButton *>("monitorGate" + QString::number(n));
        gate->click();
        if (!gate->isChecked())
            return false;
    }
    for (int i = 0; i < 4; ++i) {
        auto *box = panel->findChild<QCheckBox *>("monitorClass" + QString::number(i));
        if (!box->isVisible())
            continue;
        const bool old = box->isChecked();
        box->click();
        if (box->isChecked() == old)
            return false;
        box->click();
    }
    auto *speed = panel->findChild<QSlider *>("monitorHandSpeed");
    if (!speed || speed->value() != initialHandSpeed)
        return false;
    speed->setValue(19);
    for (int d : {12, 8, 10, 4, 0, 2, 20, 16, 18}) {
        button(!d ? "motionStop" : d == 64 ? "monitorZoomOut" : "motion" + QString::number(d))->click();
        if (!expect(0x0D0C, pelco(7, d, 19)) || (d && !expect(0x0D0C, pelco(7, 0, 0))))
            return false;
    }
    speed->setValue(13);
    // Separate route (7) and lens (3), plus distinct release commands for zoom and focus.
    const QStringList lensKeys{"monitorZoomIn", "monitorZoomOut", "monitorFocusIn", "monitorFocusOut"};
    const QList<QByteArray> frames{"07ff030020000023", "07ff030040000043", "07ff030100000004", "07ff030080000083"};
    for (int i = 0; i < lensKeys.size(); ++i) {
        auto *key = button(lensKeys[i]);
        if (!key || !key->isEnabled())
            return false;
        key->click();
        if (!expect(0x0D0C, QByteArray::fromHex(frames[i])) ||
            !expect(0x0D0C, QByteArray::fromHex(i < 2 ? "07ff030060000063" : "07ff030180000084")))
            return false;
    }
    QElapsedTimer elapsed;
    elapsed.start();
    QMetaObject::invokeMethod(up, "pressed", Qt::DirectConnection);
    QEvent deactivate(QEvent::WindowDeactivate);
    QApplication::sendEvent(&host, &deactivate);
    // Verify an immediate stop, independent of the two-second fallback timer.
    if (!expect(0x0D0C, pelco(7, 8, 13)) || !expect(0x0D0C, pelco(7, 0, 0)) || elapsed.elapsed() >= 1500)
        return false;
    elapsed.restart();
    QMetaObject::invokeMethod(zoom, "pressed", Qt::DirectConnection);
    panel->hide();
    if (!expect(0x0D0C, QByteArray::fromHex("07ff030020000023")) || !expect(0x0D0C, QByteArray::fromHex("07ff030060000063")) || elapsed.elapsed() >= 1500)
        return false;
    panel->show();
    QMetaObject::invokeMethod(up, "pressed", Qt::DirectConnection);
    page.setMonitorTarget("127.0.0.2");
    if (!expect(0x0D0C, pelco(7, 8, 13)) || !expect(0x0D0C, pelco(7, 0, 0)) || up->isEnabled() ||
        apply->isEnabled() || mode->currentIndex() != -1 || id->text() != "—" || overview->isEnabled())
        return false;
    page.setMonitorTarget(ip);
    if (id->value() != 7 || manualId->value() != 7)
        return false;
    // A channel change while the operator is confirming must invalidate that write.
    mode->setCurrentIndex(mode->findData(2));
    QTimer::singleShot(50, &page, [&] {
        if (auto *msg = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            page.setMonitorTarget("127.0.0.2");
            msg->button(QMessageBox::Yes)->click();
        }
    });
    apply->click();
    if (apply->isEnabled())
        return false;
    page.setMonitorTarget(ip);
    if (mode->currentData().toInt() != 0 || commandBytes())
        return false;
    auto write = [&](QPushButton *set, int code, const char *out, int read, const char *in) {
        if (!set || !set->isEnabled())
            return false;
        QTimer::singleShot(50, &page, [] {
            if (auto *msg = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                msg->button(QMessageBox::Yes)->click();
        });
        set->click();
        if (!expect(code, QByteArray::fromHex(out)) || set->isEnabled())
            return false;
        peer->write(encode(code, QByteArray(1, 0)));
        if (!expect(read))
            return false;
        peer->write(encode(read, QByteArray::fromHex(in)));
        return waitFor([&] { return set->isEnabled(); });
    };
    mode->setCurrentIndex(mode->findData(2));
    if (!write(apply, 0x0B0A, "020000000000000000", 0x0B09, "0002") || mode->currentData().toInt() != 2 ||
        page.canDragVideo())
        return false;
    mode->setCurrentIndex(mode->findData(3));
    if (!write(apply, 0x0B0A, "030000000000000000", 0x0B09, "0003") || modeChanges != 2 ||
        !page.canDragVideo())
        return false;
    type->click();
    if (!write(button("monitorSetClasses"), 0x0B06, "0400", 0x0B05, "000400") || type->isChecked())
        return false;
    pip->setCurrentIndex(pip->findData(1));
    if (!write(button("monitorSetPip"), 0x0B1B, "01", 0x0B20, "0001") || pip->currentData().toInt() != 1)
        return false;
    auto *wiperMode = panel->findChild<QComboBox *>("monitorWiperMode");
    if (!wiperMode || !wiperMode->isEnabled() || wiperMode->currentData().toInt() != 1)
        return false;
    QKeyEvent manualMode(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
    QApplication::sendEvent(wiperMode, &manualMode);
    if (wiperMode->currentData().toInt() != 0 || rain->value() || commandBytes())
        return false;
    QKeyEvent autoMode(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(wiperMode, &autoMode);
    if (wiperMode->currentData().toInt() != 1 || rain->value() != 1 || commandBytes())
        return false;
    rain->setValue(2);
    if (!write(button("monitorSetWiper"), 0x0B45, "02", 0x0B44, "0002") || rain->value() != 2)
        return false;
    // A valid reply can disagree with the requested value. Keep the actual reading.
    rain->setValue(3);
    if (!write(button("monitorSetWiper"), 0x0B45, "03", 0x0B44, "0002") || rain->value() != 2 ||
        !warning->isVisible() || !warning->text().contains("不同"))
        return false;
    type->click();
    QTimer::singleShot(50, &page, [] {
        if (auto *msg = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            msg->button(QMessageBox::Yes)->click();
    });
    button("monitorSetClasses")->click();
    if (!expect(0x0B06, QByteArray::fromHex("0500")))
        return false;
    peer->write(encode(0x0B06, QByteArray(1, 3)) + encode(0x0C08, QByteArray(14, 0)));
    if (!waitFor([&] { return warning->text().contains("类别掩码写入未确认"); }) ||
        !warning->isVisible() || type->isChecked() || type->isEnabled() ||
        !page.findChild<QListWidget *>()->item(3)->text().endsWith("!"))
        return false;
    int opened = 0;
    QObject::connect(&page, &DevicePage::parametersRequested, &page, [&] { ++opened; });
    fence->click();
    if (opened != 1 || !expect(0x0B17) || fence->isEnabled())
        return false;
    peer->write(encode(0x0B17, QByteArray(229, 0)));
    if (!waitFor([&] { return fence->isEnabled(); }) || commandBytes())
        return false;
    overview->click();
    if (opened != 2 || page.findChild<QTabWidget *>()->currentIndex() != 0)
        return false;
    int regions = 0;
    QObject::connect(&page, &DevicePage::regionsRequested, &page, [&] { ++regions; });
    button("monitorRegions")->click();
    button("monitorParameters")->click();
    if (opened != 3 || regions != 1 || page.findChild<QTabWidget *>()->currentIndex() != 1)
        return false;
    button("monitorRefresh")->click();
    if (!expect(0x0B1E))
        return false;
    // Exercise the fourth checkbox only after a model that actually advertises four categories.
    auto *fourth = panel->findChild<QCheckBox *>("monitorClass3");
    if (!fourth || fourth->isVisible() || fourth->isEnabled())
        return false;
    peer->write(encode(0x0B1E, QByteArray::fromHex("0028")));
    for (const auto &read : reads) {
        if (read.first == 0x0B13 || read.first == 0x0B34)
            continue;
        if (!expect(read.first, read.first == 0x0D08 ? QByteArray(1, 1) : QByteArray()))
            return false;
        peer->write(encode(read.first, read.second));
    }
    if (!waitFor([&] { return !warning->isVisible() && type->isEnabled() && type->isChecked(); }) ||
        type->text() != "人" || !fourth->isVisible() || !fourth->isEnabled() || fourth->isChecked() ||
        fourth->text() != "无人机")
        return false;
    fourth->click();
    if (!fourth->isChecked() || !type->isChecked())
        return false;
    fourth->click();
    if (fourth->isChecked() || commandBytes())
        return false;
    QImage snapshot(640, 360, QImage::Format_RGB32);
    snapshot.fill(Qt::darkBlue);
    page.setMonitorFrameProvider([&](const QString &device) { return device == ip ? snapshot : QImage(); });
    button("monitorPanorama")->click();
    auto *positions = panel->findChild<QTableWidget *>("monitorPositions");
    button("monitorRecord")->click();
    if (up->isVisible() || positions->rowCount() != 1 || !positions->item(0, 1)->text().contains("水平"))
        return false;
    button("monitorDelete")->click();
    QTemporaryDir folder;
    const auto file = folder.filePath("test.png");
    if (!snapshot.save(file))
        return false;
    QTimer::singleShot(40, &page, [file] {
        auto *chooser = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!chooser)
            qFatal("Missing panorama chooser");
        chooser->findChild<QLineEdit *>("fileNameEdit")->setText(file);
        QMetaObject::invokeMethod(chooser, "accept");
    });
    button("monitorLoad")->click();
    if (positions->rowCount() || panel->findChild<QLabel *>("monitorMosaic")->pixmap().isNull() ||
        commandBytes())
        return false;
    button("monitorMotion")->click();
    for (const int side : {0, 20, 128}) {
        const int code = side == 20 ? 6 : 5;
        mode->setCurrentIndex(side == 128 ? mode->findText("波门跟踪") : mode->findData(code));
        QTimer respond;
        QByteArray expected;
        QObject::connect(&respond, &QTimer::timeout, &page, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto *msg = qobject_cast<QMessageBox *>(dialog))
                return msg->button(QMessageBox::Yes)->click();
            if (dialog->objectName() != "monitorSelection")
                return dialog->reject();
            auto *canvas = dialog->findChild<QWidget *>("boxCanvas");
            const QSize fitted = snapshot.size().scaled(canvas->size(), Qt::KeepAspectRatio);
            dialog->findChild<QSpinBox *>("boxWidth")->setValue(fitted.width());
            dialog->findChild<QSpinBox *>("boxHeight")->setValue(fitted.height());
            const QPoint origin((canvas->width() - fitted.width()) / 2, (canvas->height() - fitted.height()) / 2);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                const auto point = origin + (type == QEvent::MouseButtonPress ? QPoint(120, 110) : QPoint(200, 170));
                QMouseEvent input(type, point, canvas->mapToGlobal(point), Qt::LeftButton,
                                  Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(canvas, &input);
            }
            expected = QByteArray(1, char(code));
            for (int n : {side ? 119 : 160, side ? 109 : 140, side ? side : 81, side ? side : 61})
                expected += QByteArray(1, 0) + char(n);
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        });
        respond.start(15);
        apply->click();
        respond.stop();
        if (expected.isEmpty() || !expect(0x0B0A, expected))
            return false;
        peer->write(encode(0x0B0A, QByteArray(1, 0)));
        if (!expect(0x0B09))
            return false;
        peer->write(encode(0x0B09, QByteArray(1, 0) + char(code)));
        if (!waitFor([&] { return apply->isEnabled(); }) || mode->currentData().toInt() != code)
            return false;
    }
    auto *draw = button("monitorDrawFence");
    if (!draw || !draw->isEnabled())
        return false;
    QByteArray zones(229, 0);
    zones[77] = 1;
    draw->click();
    if (!expect(0x0B17))
        return false;
    peer->write(encode(0x0B17, zones));
    if (!waitFor([&] { return warning->text().contains("多组围栏"); }) || commandBytes())
        return false;
    zones[77] = 0;
    for (int step = 0; step < 3; ++step) {
        draw->click();
        if (!expect(0x0B17))
            return false;
        QTimer respond;
        bool visited = false, confirmed = false;
        QByteArray expected(228, 0);
        QObject::connect(&respond, &QTimer::timeout, &page, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto *confirm = qobject_cast<QMessageBox *>(dialog)) {
                confirmed = confirm->text().contains(ip) && confirm->text().contains("围栏");
                confirm->button(QMessageBox::Yes)->click();
                return;
            }
            if (dialog->objectName() != "fenceEditor")
                return dialog->reject();
            if (page.canDragVideo())
                qFatal("Channel drag enabled during fence editing");
            visited = true;
            auto click = [&](const QString &key) {
                auto *b = dialog->findChild<QPushButton *>(key);
                if (!b || !b->isEnabled())
                    qFatal("Unavailable fence control %s", qPrintable(key));
                b->click();
            };
            if (step == 0)
                return click("fenceCancel");
            dialog->findChild<QSpinBox *>("fenceWidth")->setValue(1920);
            dialog->findChild<QSpinBox *>("fenceHeight")->setValue(1080);
            if (step == 2)
                return click("fenceClear");
            auto *canvas = dialog->findChild<QWidget *>("fenceCanvas");
            const QSize fitted = snapshot.size().scaled(canvas->size(), Qt::KeepAspectRatio);
            const QPoint origin((canvas->width() - fitted.width()) / 2, (canvas->height() - fitted.height()) / 2);
            auto point = [&](int x, int y) {
                const QPoint p = origin + QPoint(x, y);
                QMouseEvent press(QEvent::MouseButtonPress, p, canvas->mapToGlobal(p),
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(canvas, &press);
            };
            point(40, 30);
            click("fenceUndo");
            point(50, 30);
            click("fenceReset");
            expected[0] = 1;
            int i = 0;
            for (auto p : {QPoint(30, 30), QPoint(210, 60), QPoint(100, 160)}) {
                point(p.x(), p.y());
                char *slot = expected.data() + 4 + 12 * i;
                qToLittleEndian<qint32>(++i, slot);
                qToLittleEndian<qint32>(p.x() * 1920 / fitted.width(), slot + 4);
                qToLittleEndian<qint32>(p.y() * 1080 / fitted.height(), slot + 8);
            }
            click("fenceSave");
        });
        respond.start(15);
        peer->write(encode(0x0B17, zones));
        if (!waitFor([&] { return visited; }))
            return false;
        if (step == 0) {
            if (commandBytes() || confirmed)
                return false;
            continue;
        }
        if (!confirmed || !expect(0x0B16, expected))
            return false;
        peer->write(encode(0x0B16, QByteArray(1, 0)));
        if (!expect(0x0B17))
            return false;
        zones = QByteArray(1, 0) + expected;
        peer->write(encode(0x0B17, zones));
        if (!waitFor([&] { return draw->isEnabled(); }) || warning->isVisible())
            return false;
    }
    // 8888 ignore areas have neither the 228-byte fence layout nor a demonstrated readback.
    {
#define CHECK_IGNORE(expr)                                                                                   \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Ignore-area check" << __LINE__ << #expr;                                         \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
        auto *add = button("btnIgnoreArea"), *clear = button("btnClearIgnoreArea");
        auto *notice = panel->findChild<QLabel *>("ignoreStatus");
        auto *scroll = qobject_cast<QScrollArea *>(panel);
        const auto dir = qEnvironmentVariable("CAMERA_UI_OUTPUT");
        CHECK_IGNORE(scroll && notice && !notice->isVisible());
        CHECK_IGNORE(add && clear && !add->isEnabled() && !clear->isEnabled());
        page.setMonitorDeviceType(ip, "IPC", 1);
        CHECK_IGNORE(!add->isEnabled() && !clear->isEnabled());
        page.setMonitorDeviceType("127.0.0.2", "AI-Camera", 1);
        CHECK_IGNORE(!add->isEnabled() && !clear->isEnabled());
        page.setMonitorDeviceType(ip, "AI-Camera", -1);
        CHECK_IGNORE(!add->isEnabled() && !clear->isEnabled());
        page.setMonitorDeviceType(ip, "AI-Camera", 1);
        CHECK_IGNORE(add->isEnabled() && clear->isEnabled());
        const auto saved = snapshot;
        snapshot = {};
        clear->click();
        CHECK_IGNORE(warning->text().contains("视频") && !commandBytes());
        snapshot = saved;
        for (int test = 0; test < 13; ++test) {
            const bool roll = test == 9 || test == 10;
            const bool drawing = test < 3 || roll;
            bool visited = false, confirmed = false;
            QByteArray body = QByteArray::fromHex(drawing ? (test == 2 ? "0a0003" : "0a0008") : "0dff00");
            QTimer answer;
            QObject::connect(&answer, &QTimer::timeout, &host, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                if (page.canDragVideo())
                    qFatal("Dragging was enabled during ignore-area confirmation");
                if (auto *box = qobject_cast<QMessageBox *>(dialog)) {
                    confirmed = box->text().contains(ip) && box->text().contains("屏蔽区") &&
                                box->text().contains("无法自动读回") &&
                                box->text().contains(test >= 5 && test <= 8 ? "通道 2" : "通道 1") &&
                                box->text().contains("仅发送最近 8 点") == roll &&
                                box->defaultButton() == box->button(QMessageBox::Cancel);
                    if (test == 4)
                        page.setMonitorDeviceType(ip, "Littro-IPC", 2);
                    if (test == 11)
                        snapshot = saved.scaled(320, 180);
                    box->button(test == 3 || test == 10 ? QMessageBox::Cancel : QMessageBox::Yes)->click();
                    return;
                }
                if (dialog->objectName() != "ignoreEditor" || visited)
                    return dialog->reject();
                visited = true;
                auto key = [&](const char *name) { return dialog->findChild<QPushButton *>(name); };
                if (test == 0)
                    return key("fenceCancel")->click();
                dialog->findChild<QSpinBox *>("fenceWidth")->setValue(1920);
                dialog->findChild<QSpinBox *>("fenceHeight")->setValue(1080);
                auto *canvas = dialog->findChild<QWidget *>("fenceCanvas");
                auto *draft = dialog->findChild<QLabel *>("ignoreDraft");
                if (!draft || !canvas->hasMouseTracking())
                    qFatal("No exclusion draft preview");
                const QSize fitted = snapshot.size().scaled(canvas->size(), Qt::KeepAspectRatio);
                const QPoint origin((canvas->width() - fitted.width()) / 2,
                                    (canvas->height() - fitted.height()) / 2);
                auto click = [&](QPoint p, bool finish = false) {
                    const QPoint pos = origin + p;
                    QMouseEvent event(finish ? QEvent::MouseButtonDblClick : QEvent::MouseButtonPress, pos,
                                      canvas->mapToGlobal(pos), Qt::LeftButton, Qt::LeftButton,
                                      Qt::NoModifier);
                    QApplication::sendEvent(canvas, &event);
                };
                click({30, 30});
                click({30, 30}, true);
                if (key("fenceUndo")->isEnabled())
                    qFatal("Opening double click left a vertex in the draft");
                click({30, 30});
                const auto pos = origin + QPoint(130, 30);
                QMouseEvent move(QEvent::MouseMove, pos, canvas->mapToGlobal(pos), Qt::NoButton, Qt::NoButton,
                                 Qt::NoModifier);
                QApplication::sendEvent(canvas, &move);
                const auto preview = canvas->grab().toImage();
                const auto red = preview.pixelColor((origin + QPoint(80, 30)) * preview.devicePixelRatio());
                if (red.red() < 160 || red.blue() > 100 || key("fenceSave")->isEnabled())
                    qFatal("Invalid mouse preview of exclusion area");
                key("fenceUndo")->click();
                click({40, 30});
                key("fenceReset")->click();
                click({30, 30});
                click({70, 30});
                click({110, 30});
                if (key("fenceSave")->isEnabled())
                    qFatal("Accepted degenerate ignore area");
                key("fenceReset")->click();
                for (auto point : {QPoint(30, 30), QPoint(90, 90), QPoint(90, 30), QPoint(30, 90)})
                    click(point);
                if (key("fenceSave")->isEnabled())
                    qFatal("Accepted intersecting ignore area");
                key("fenceReset")->click();
                const QList<QPoint> points{{60, 100},  {80, 50},   {160, 40},  {210, 75},
                                           {220, 130}, {190, 170}, {100, 180}, {70, 165}};
                auto append = [&](QPoint p) {
                    const int x = p.x() * 1920 / fitted.width(), y = p.y() * 1080 / fitted.height();
                    body += char(x / 256);
                    body += char(x % 256);
                    body += char(y / 256);
                    body += char(y % 256);
                };
                for (const auto &p : points.first(test == 2 ? 3 : 8)) {
                    click(p);
                    append(p);
                }
                if (test == 2) {
                    click(points[2], true);
                    return;
                }
                const auto original = draft->text();
                const QPoint last(47, 128);
                click(last);
                click(last, true);
                if (!dialog->isVisible() || !draft->text().contains("已移除 1 点"))
                    qFatal("Rollover must require an explicit review");
                if (roll) {
                    body.remove(3, 4);
                    append(last);
                } else {
                    key("fenceUndo")->click();
                    if (draft->text() != original)
                        qFatal("Undo lost the displaced exclusion vertex");
                }
                const auto file = roll ? "ignore-preview.png" : "ignore-editor.png";
                if (!dir.isEmpty() && !dialog->grab().save(QDir(dir).filePath(file)))
                    qFatal("Unable to capture ignore editor");
                if (!key("fenceSave")->isEnabled())
                    qFatal("Did not accept a valid eight-point polygon");
                key("fenceSave")->click();
            });
            answer.start(15);
            (drawing ? add : clear)->click();
            answer.stop();
            CHECK_IGNORE(visited == drawing && confirmed == (test != 0));
            if (test == 11)
                snapshot = saved;
            if (test == 0 || test == 3 || test == 4 || test == 10 || test == 11) {
                CHECK_IGNORE(!commandBytes());
                if (test == 4)
                    CHECK_IGNORE(notice->isHidden() && notice->text().isEmpty());
                continue;
            }
            CHECK_IGNORE(expect(0x0B33, body) && !add->isEnabled() && !clear->isEnabled());
            CHECK_IGNORE(notice->isVisible() && notice->text().contains("等待设备应答"));
            if (test == 1) {
                peer->write(encode(0x0B17, QByteArray(229, 0)) + encode(0x0C08, QByteArray(14, 0)));
                CHECK_IGNORE(!waitFor([&] { return clear->isEnabled(); }, 75));
            }
            if (test == 8) {
                page.setMonitorDeviceType(ip, "AI-Camera", 1);
                CHECK_IGNORE(notice->isHidden());
            }
            const auto payload = test == 5 ? QByteArray(1, 3)
                                           : QByteArray(test == 6    ? 2
                                                        : test == 12 ? 0
                                                                     : 1,
                                                        0);
            peer->write(encode(0x0B33, payload));
            CHECK_IGNORE(waitFor([&] { return clear->isEnabled(); }) && !commandBytes());
            const bool bad = test == 5 || test == 6 || test == 12;
            CHECK_IGNORE(bad ? warning->text().contains("未确认") : !warning->isVisible());
            if (test == 8) {
                CHECK_IGNORE(notice->isHidden() && notice->text().isEmpty());
                continue;
            }
            CHECK_IGNORE(notice->text().contains(bad ? "未确认" : "已应答，未读回"));
            CHECK_IGNORE(notice->text().contains(drawing ? "写入屏蔽区" : "清空全部屏蔽区"));
            if (test == 1) {
                scroll->ensureWidgetVisible(notice);
                if (!dir.isEmpty())
                    CHECK_IGNORE(panel->grab().save(QDir(dir).filePath("ignore-status.png")));
            }
        }
        page.setMonitorDeviceType({}, {}, -1);
        CHECK_IGNORE(!add->isEnabled() && !clear->isEnabled() && notice->isHidden());
        CHECK_IGNORE(!waitFor([&] { return commandBytes() != 0; }, 80));
        qInfo() << "PASS exclusion status scope, preview, eight-point rollover, undo, confirmation and empty "
                   "reply";
        qInfo() << "PASS 0B33: both styles, stale channel, cancellation, 3/8 vertices, clear, errors and no "
                   "readback";
#undef CHECK_IGNORE
    }
    // Compare fixed wire bytes independently of the production PTZ builder.
    auto *format = page.findChild<QComboBox *>("devicePtzFormat");
    auto *scale = page.findChild<QCheckBox *>("deviceScalePtz");
    auto *limit = page.findChild<QSpinBox *>("devicePtzLimit");
    auto *step = page.findChild<QSpinBox *>("devicePtzStep");
    auto *rate = page.findChild<QSpinBox *>("devicePtzSpeed");
    QObject::connect(&page, &DevicePage::proportionalSpeedChanged, &page,
                     [&](bool enabled) { scalingChanges << enabled; });
    auto savedScale = [&](bool enabled) {
        QSettings settings;
        settings.sync();
        const auto key = QStringLiteral("desktop/proportionalSpeed");
        if (settings.status() != QSettings::NoError || !settings.contains(key) ||
            settings.value(key).toBool() != enabled || page.proportionalSpeed() != enabled)
            return false;
        DevicePage reopened;
        auto *box = reopened.findChild<QCheckBox *>("deviceScalePtz");
        return reopened.proportionalSpeed() == enabled && box && !box->isEnabled() && !box->isChecked();
    };
    if (!format || !scale || !limit || !step || !rate || !format->isEnabled() || format->currentIndex() ||
        format->count() != 3 || scale->isEnabled() || scale->isChecked() || !page.proportionalSpeed() ||
        (format->model()->flags(format->model()->index(1, 0)) & Qt::ItemIsEnabled))
        return false;
    format->setCurrentIndex(1);
    if (format->currentIndex() || commandBytes())
        return false;
    format->setCurrentIndex(2);
    if (!scale->isEnabled() || !scale->isChecked() || !scalingChanges.isEmpty() ||
        speed->maximum() != 30000 || speed->singleStep() != 500 || speed->value() != 1000 ||
        rate->value() != 1000 || button("monitorScan")->isEnabled())
        return false;
    auto *tabs = page.findChild<QTabWidget *>();
    tabs->setCurrentIndex(2);
    page.resize(850, 530);
    page.show();
    QApplication::processEvents();
    for (QWidget *item : QList<QWidget *>{manualUp, format, limit, step, scale, rate})
        if (!item->isVisible() || !page.rect().contains(item->mapTo(&page, item->rect().center())))
            return false;
    const auto destination = qEnvironmentVariable("CAMERA_UI_OUTPUT");
    if (!destination.isEmpty() && !page.grab().save(QDir(destination).filePath("extended-ptz.png")))
        return false;
    // The unscaled reference frames below require an explicit opt-out.
    scale->click();
    if (scale->isChecked() || scalingChanges != QList<bool>{false} || !savedScale(false) ||
        waitFor([&] { return commandBytes(); }, 120))
        return false;
    auto ptz = [&](const char *hex) { return expect(0x0D0C, QByteArray::fromHex(hex)); };
    const char *north = "07ff0700a303e895", *south = "07ff0700a3fc18be", *stopV = "07ff0700a30000aa";
    const char *west = "07ff0700a103e893", *east = "07ff0700a1fc18bc", *stopH = "07ff0700a10000a8";
    rate->setValue(30000);
    manualUp->click();
    if (!ptz("07ff0700a375304f") || !ptz(stopV))
        return false;
    limit->setValue(2000);
    step->setValue(50);
    if (rate->maximum() != 2000 || speed->value() != 2000 || speed->singleStep() != 50)
        return false;
    speed->setValue(1000);
    for (int d : {8, 16, 4, 2}) {
        button("motion" + QString::number(d))->click();
        if (!ptz(d == 8 ? north : d == 16 ? south : d == 4 ? west : east) || !ptz(d >= 8 ? stopV : stopH))
            return false;
    }
    for (int d : {10, 12, 18, 20}) {
        auto *key = button("motion" + QString::number(d));
        elapsed.restart();
        QMetaObject::invokeMethod(key, "pressed", Qt::DirectConnection);
        format->setCurrentIndex(0);
        if (format->isEnabled() || format->currentIndex() != 2 || page.canDragVideo() ||
            page.showThresholdDetails(ip) || !ptz(d & 8 ? north : south) || !ptz(d & 4 ? west : east) ||
            elapsed.elapsed() < 90)
            return false;
        QMetaObject::invokeMethod(key, "released", Qt::DirectConnection);
        if (!ptz(stopV) || !ptz(stopH) || !page.canDragVideo() || !format->isEnabled())
            return false;
    }
    button("motion12")->click();
    if (!ptz(north) || !ptz(stopV) || !ptz(stopH) || waitFor([&] { return commandBytes(); }, 180))
        return false;
    button("motionStop")->click();
    if (!ptz(stopV) || !ptz(stopH))
        return false;
    zoom->click();
    if (!ptz("07ff030020000023") || !ptz("07ff030060000063"))
        return false;
    scale->click();
    if (!scale->isChecked() || scalingChanges != QList<bool>{false, true} || !savedScale(true) ||
        waitFor([&] { return commandBytes(); }, 120))
        return false;
    manualUp->click();
    if (!scale->isChecked() || !warning->text().contains("变倍值") || commandBytes())
        return false;
    bool fresh = false;
    const auto track = QObject::connect(&page, &DevicePage::activity, &page, [&](const QString &line) {
        if (line.contains("变倍 2 倍"))
            fresh = true;
    });
    peer->write(encode(0x0C08, QByteArray::fromHex("00c8") + QByteArray(12, 0)));
    if (!waitFor([&] { return fresh; }) || !warning->text().isEmpty())
        return false;
    QObject::disconnect(track);
    QMetaObject::invokeMethod(button("motion12"), "pressed", Qt::DirectConnection);
    if (!ptz("07ff0700a301f49f") || !ptz("07ff0700a101f49d") || !ptz(stopV) || !ptz(stopH) ||
        !page.canDragVideo())
        return false;
    manualUp->click(); // The last zoom report is now stale.
    if (!warning->text().contains("变倍值") || commandBytes())
        return false;
    scale->click();
    if (scale->isChecked() || page.proportionalSpeed() || scalingChanges != QList<bool>{false, true, false})
        return false;
    QMetaObject::invokeMethod(button("motion12"), "pressed", Qt::DirectConnection);
    page.stopMotion();
    if (!ptz(north) || !ptz(stopV) || !ptz(stopH))
        return false;
    QMetaObject::invokeMethod(button("motion10"), "pressed", Qt::DirectConnection);
    if (!ptz(north) || !ptz(east))
        return false;
    elapsed.restart();
    peer->write(encode(0x0D0C, QByteArray(1, 3)));
    if (!ptz(stopV) || !ptz(stopH) || elapsed.elapsed() >= 1500 || !warning->text().contains("应答异常") ||
        !page.canDragVideo())
        return false;
    // Changing the global setting during a diagonal must stop both axes and cancel the delayed start.
    scalingChanges.clear();
    QMetaObject::invokeMethod(button("motion12"), "pressed", Qt::DirectConnection);
    page.setProportionalSpeed(true);
    if (!ptz(north) || !ptz(stopV) || !ptz(stopH) || !scale->isChecked() || !page.canDragVideo() ||
        scalingChanges != QList<bool>{true} || waitFor([&] { return commandBytes(); }, 180))
        return false;
    format->setCurrentIndex(0);
    if (scale->isEnabled() || scale->isChecked() || !savedScale(true))
        return false;
    format->setCurrentIndex(2);
    if (!scale->isEnabled() || !scale->isChecked() || scalingChanges != QList<bool>{true})
        return false;
    format->setCurrentIndex(0);
    page.setProportionalSpeed(false);
    if (scale->isEnabled() || scale->isChecked() || !savedScale(false))
        return false;
    format->setCurrentIndex(2);
    if (!scale->isEnabled() || scale->isChecked() || scalingChanges != QList<bool>{true, false})
        return false;
    format->setCurrentIndex(0);
    QMetaObject::invokeMethod(up, "pressed", Qt::DirectConnection);
    page.setProportionalSpeed(true);
    if (!expect(0x0D0C, pelco(7, 8, initialHandSpeed)) || scale->isChecked() || page.canDragVideo() ||
        scalingChanges != QList<bool>{true, false, true} || waitFor([&] { return commandBytes(); }, 120))
        return false;
    QMetaObject::invokeMethod(up, "released", Qt::DirectConnection);
    if (!expect(0x0D0C, pelco(7, 0, 0)) || !page.canDragVideo() || !savedScale(true) ||
        waitFor([&] { return commandBytes(); }, 120))
        return false;
    page.hide();
    if (scale->isEnabled() || speed->maximum() != 63 || speed->singleStep() != 1 || speed->value() != initialHandSpeed ||
        !button("monitorScan")->isEnabled())
        return false;
    qInfo() << "PASS extended Pelco-D, 8 directions, stops, zoom scaling and protected LPP";
    QMetaObject::invokeMethod(up, "pressed", Qt::DirectConnection);
    if (!expect(0x0D0C, pelco(7, 8, initialHandSpeed)))
        return false;
    peer->abort();
    if (!waitFor([&] { return !ended.isEmpty(); }) || !ended.first() || up->isEnabled() ||
        !warning->text().contains("无法确认停止") || manualUp->isEnabled() || manualId->text() != "—" ||
        !begin() || manualUp->isEnabled())
        return false;
    peer->write(encode(0x0A01, QByteArray(1, 3)));
    if (!waitFor([&] { return ended.size() == 2; }) || ended.last() || !begin())
        return false;
    // A broken frame followed by a disconnected socket is not a clean transport failure.
    peer->write(encode(0x0A01, QByteArray(1, 0)));
    if (!expect(0x0E05))
        return false;
    auto broken = example(0x0E05);
    broken[10] = char(quint8(broken[10]) ^ 1);
    peer->write(broken);
    if (!expect(0x0B1E))
        return false;
    peer->abort();
    if (!waitFor([&] { return ended.size() == 3; }) || ended.last() || !begin())
        return false;
    page.stopAll();
    return ended.size() == 4 && !ended.last() && ready.size() == 1 && !up->isEnabled();
}
// An authenticated single-camera fixture records and answers the exact serial and maintenance frames.
bool cameraActionChecks() {
#define CHECK_CAMERA(expr)                                                                                 \
    do {                                                                                                   \
        if (!(expr)) {                                                                                     \
            qCritical() << "Camera control check failed" << __LINE__ << #expr;                             \
            return false;                                                                                  \
        }                                                                                                  \
    } while (false)
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    CHECK_CAMERA(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    QTcpSocket *peer = nullptr;
    QByteArray pending, maintenanceReply(1, 0);
    QList<QPair<int, QByteArray>> commands;
    QStringList reports, maintenance;
    QList<bool> retries;
    bool reject = false;
    int pan = 0;
    DevicePage page;
    QWidget host;
    auto *panel = page.createMonitorPanel(&host);
    panel->resize(275, 850);
    host.resize(panel->size());
    host.show();
    auto button = [&](const QString &key) { return panel->findChild<QPushButton *>(key); };
    auto *ready = button("cameraPreset0Row0");
    CHECK_CAMERA(ready && !ready->isEnabled());
    auto pose = [&] {
        QByteArray data(14, 0);
        qToBigEndian<quint16>(100, data.data());
        qToBigEndian<qint32>(pan, data.data() + 2);
        qToBigEndian<qint32>(-100, data.data() + 6);
        peer->write(encode(0x0C08, data));
    };
    QObject::connect(&server, &QTcpServer::newConnection, &page, [&] {
        peer = server.nextPendingConnection();
        pending.clear();
        QObject::connect(peer, &QTcpSocket::readyRead, &page, [&, client = peer] {
            if (client != peer)
                return;
            pending += client->readAll();
            while (pending.size() >= 12) {
                const int n = number(pending, 7), code = number(pending, 5);
                if (pending.size() < 12 + n)
                    return;
                const auto p = pending.mid(9, n);
                if (encode(code, p) != pending.left(12 + n))
                    qFatal("Incorrect packet in camera fixture");
                pending.remove(0, 12 + n);
                QByteArray answer(1, 0);
                if (code == 0x0D0C || code == 0x0D0B || code == 0x0B36) {
                    commands.append({code, p});
                    answer =
                        reject ? QByteArray(1, 9) : QByteArray::fromHex(code == 0x0D0B ? "00abc0" : "00ab");
                    reject = false;
                } else if (code == 0x0B14 || code == 0x0E04 || code == 0x0E02 || code == 0x0E03) {
                    commands.append({code, p});
                    if (maintenanceReply.isEmpty())
                        continue;
                    answer = maintenanceReply;
                } else {
                    for (const auto &cmd : catalog()) {
                        if (cmd.code != code)
                            continue;
                        answer = QByteArray(qMax(1, cmd.length), 0);
                        if (code == 0x0D08)
                            answer[5] = 0x11;
                        if (code == 0x0B13)
                            answer = QByteArray(1, 9) + ip.toLatin1();
                        if (code == 0x0B34)
                            answer = QByteArray(17, 0);
                    }
                }
                client->write(encode(code, answer));
            }
        });
    });
    QObject::connect(&page, &DevicePage::activity, &page, [&](const QString &s) { reports << s; });
    QObject::connect(&page, &DevicePage::maintenanceResult, &page,
                     [&](const QString &, int, const QString &issue) { maintenance << issue; });
    QObject::connect(&page, &DevicePage::monitorEnded, &page,
                     [&](const QString &, bool retry) { retries << retry; });
    auto login = [&] {
        page.setMonitorTarget(ip);
        return page.connectFromMonitor(ip, server.serverPort(), "fixture", "fixture") &&
               waitFor([&] { return ready->isEnabled(); });
    };
    auto confirm = [&](QPushButton *control, bool yes = true) {
        bool answered = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &page, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                answered = true;
                box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        timer.start(20);
        control->click();
        return answered;
    };
    auto expect = [&](int code, const QByteArray &payload) {
        if (!waitFor([&] { return !commands.isEmpty(); }, 6500))
            return false;
        const auto seen = commands.takeFirst();
        if (seen.first != code || seen.second != payload) {
            qCritical() << "Expected" << code << payload.toHex() << "saw" << seen.first << seen.second.toHex();
            return false;
        }
        return true;
    };
    auto packet = [](int code, int value) {
        return QByteArray::fromHex("01ff0100") + char(code) + char(value >> 8) + char(value) +
               char(1 + code + (value >> 8) + value);
    };
    auto idle = [&] { return waitFor([&] { return ready->isEnabled(); }); };
    auto snapshot = [](QWidget *widget, const QString &label) {
        const auto dest = qEnvironmentVariable("CAMERA_UI_OUTPUT");
        if (!dest.isEmpty()) {
            QDir().mkpath(dest);
            if (!widget->grab().save(QDir(dest).filePath(label + ".png")))
                qFatal("Failed to save camera verification image");
        }
    };
    CHECK_CAMERA(checkQuerySimulation(panel, false) && !peer && commands.isEmpty());
    CHECK_CAMERA(login());
    snapshot(panel, "ptz");
    auto *slider = panel->findChild<QSlider *>("monitorZoomSpeed");
    CHECK_CAMERA(slider && slider->value() == 1);
    for (int n : {0, 1, 2, 3}) {
        slider->setValue(n);
        CHECK_CAMERA(expect(0x0D0C, packet(0x25, n)) && idle());
    }
    reject = true;
    slider->setValue(1);
    CHECK_CAMERA(expect(0x0D0C, packet(0x25, 1)) && idle() && slider->value() == 3);
    button("cameraDiagnostics")->click();
    auto *feedback = panel->findChild<QLineEdit *>("cameraQueryResult");
    QCoreApplication::processEvents();
    snapshot(feedback->window(), "diagnostics");
    auto *clearQuery = button("cameraQueryClear");
    CHECK_CAMERA(feedback->window()->rect().contains(clearQuery->geometry()));
    for (int i = 0; i < 4; ++i) {
        button("cameraQuery" + QString::number(i))->click();
        const auto payload = i == 2 ? QByteArray::fromHex("0181090447ff") : packet(i == 0 ? 0x51 : i == 1 ? 0x53 : 0, 0);
        CHECK_CAMERA(expect(i == 2 ? 0x0D0B : 0x0D0C, payload));
        CHECK_CAMERA(idle());
        CHECK_CAMERA(feedback->text() == (i == 2 ? "AB C0" : "00 AB"));
        CHECK_CAMERA(feedback->toolTip() == (i == 2 ? "00 AB C0" : ""));
        if (i == 0) {
            CHECK_CAMERA(checkQuerySimulation(panel, true));
            CHECK_CAMERA(!waitFor([&] { return !commands.isEmpty(); }, 100) && pending.isEmpty() && idle());
        }
        button("cameraQueryClear")->click();
        CHECK_CAMERA(feedback->text().isEmpty() && feedback->toolTip().isEmpty());
    }
    feedback->window()->close();
    CHECK_CAMERA(confirm(button("monitorWiperOn")) && expect(0x0D0C, packet(9, 1)) && idle());
    CHECK_CAMERA(confirm(button("monitorWiperOff")) && expect(0x0D0C, packet(11, 1)) && idle());
    auto focusMode = [&](bool on, bool yes) {
        QTimer steps;
        int stage = 0;
        QObject::connect(&steps, &QTimer::timeout, &page,[&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box) return;
            if (!stage) {
                for (auto *b : box->buttons())
                    if (b->text() == (on ? "自动聚焦" : "手动聚焦")) {
                        ++stage;
                        return b->click();
                    }
                return box->reject();
            }
            steps.stop();
            ++stage;
            box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
        });
        steps.start(20);
        button("cameraFocusMode")->click();
        return stage == 2;
    };
    CHECK_CAMERA(focusMode(true,false) && commands.isEmpty());
    CHECK_CAMERA(focusMode(true,true) && expect(0x0D0C,QByteArray::fromHex("018101043802ff")) && idle());
    CHECK_CAMERA(focusMode(false,true) && expect(0x0D0C,QByteArray::fromHex("018101043803ff")) && idle());
    auto *calibrate = button("cameraCalibrate");
    CHECK_CAMERA(confirm(calibrate, false) && commands.isEmpty());
    CHECK_CAMERA(confirm(calibrate));
    CHECK_CAMERA(expect(0x0D0C, packet(7, 101)));
    calibrate->click();
    CHECK_CAMERA(expect(0x0D0C, packet(0, 0)) && idle());
    CHECK_CAMERA(confirm(calibrate));
    CHECK_CAMERA(expect(0x0D0C, packet(7, 101)));
    QElapsedTimer waiting;
    waiting.start();
    page.requestMaintenance(ip, 0x0E04, {});
    CHECK_CAMERA(!maintenance.isEmpty() && !maintenance.takeFirst().isEmpty());
    for (auto hex : {"018101043802ff", "01810109832c0201ff", "018101043812ff", "01810104370201ff"}) {
        CHECK_CAMERA(expect(0x0D0B, QByteArray::fromHex(hex)));
    }
    CHECK_CAMERA(waiting.elapsed() >= 10000 && idle());
    button("monitorPanorama")->click();
    auto *table = panel->findChild<QTableWidget *>("monitorPresets");
    snapshot(panel, "presets");
    auto initialPreset = [](int row) {
#ifdef Q_OS_WIN
        return row + 1;
#else
        return row < 2 ? row + 100 : row;
#endif
    };
    CHECK_CAMERA(table && table->rowCount() == 20 && table->item(0, 0)->text().toInt() == initialPreset(0));
    table->item(2, 0)->setText(QString::number(initialPreset(0)));
    CHECK_CAMERA(table->item(2, 0)->text().toInt() == initialPreset(2));
    table->item(2, 0)->setText("513");
    table->item(2, 1)->setText("West");
    CHECK_CAMERA(confirm(ready, false) && commands.isEmpty());
    for (int row = 0; row < 20; ++row) {
        const int value = row == 2 ? 513 : initialPreset(row);
        for (int col : {1, 0, 2}) {
            auto *b = button(QString("cameraPreset%1Row%2").arg(col).arg(row));
            table->scrollToItem(table->item(row, 0));
            CHECK_CAMERA(b && confirm(b));
            CHECK_CAMERA(expect(0x0D0C, packet(col == 0 ? 7 : col == 1 ? 3 : 5, value)) && idle());
        }
    }
    page.setMonitorTarget("127.0.0.2");
    CHECK_CAMERA(!ready->isEnabled() && table->item(2, 1)->text() != "West");
    page.setMonitorTarget(ip);
    CHECK_CAMERA(idle() && table->item(2, 1)->text() == "West" && slider->value() == 3);
    page.setMonitorFrameProvider([&](const QString &target) {
        if (target != ip)
            return QImage();
        QImage frame(320, 180, QImage::Format_RGB32);
        frame.fill(pan ? Qt::blue : Qt::red);
        return frame;
    });
    button("monitorMotion")->click();
    auto *reference = button("monitorReference");
    auto *resetReference = button("monitorReferenceReset");
    CHECK_CAMERA(reference && resetReference && reference->isEnabled());
    CHECK_CAMERA(confirm(resetReference, false) && commands.isEmpty());
    QTimer pick;
    bool selected = false;
    QObject::connect(&pick, &QTimer::timeout, &page, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        if (auto *msg = qobject_cast<QMessageBox *>(dialog))
            return msg->button(QMessageBox::Yes)->click();
        if (dialog->objectName() != "cameraReference")
            return dialog->reject();
        auto *canvas = dialog->findChild<QWidget *>("referenceCanvas");
        const auto fitted = QSize(320, 180).scaled(canvas->size(), Qt::KeepAspectRatio);
        dialog->findChild<QSpinBox *>("referenceWidth")->setValue(fitted.width());
        dialog->findChild<QSpinBox *>("referenceHeight")->setValue(fitted.height());
        const QPoint p(300 + (canvas->width() - fitted.width()) / 2, 90 + (canvas->height() - fitted.height()) / 2);
        QMouseEvent click(QEvent::MouseButtonPress, p, canvas->mapToGlobal(p), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &click);
        for (auto key : {Qt::Key_Up, Qt::Key_Left, Qt::Key_Right, Qt::Key_Down, Qt::Key_Right}) {
            QKeyEvent step(QEvent::KeyPress, key, Qt::NoModifier);
            QApplication::sendEvent(canvas, &step);
        }
        selected = true;
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    pick.start(25);
    reference->click();
    pick.stop();
    CHECK_CAMERA(selected && expect(0x0B36, QByteArray::fromHex("012d005a")) && idle());
    CHECK_CAMERA(confirm(resetReference) && expect(0x0B36, QByteArray(4, 0)) && idle());
    button("monitorPanorama")->click();
    page.setMonitorDeviceType(ip, "AI-Camera", 1, 1);
    button("monitorScan")->click();
    auto *scanner = panel->findChild<QDialog *>("cameraPanorama");
    auto *scan = button("scanStart");
    auto *current = button("scanCurrent");
    auto number = [&](const QString &id) { return scanner->findChild<QDoubleSpinBox *>("scan" + id); };
    auto *status = scanner->findChild<QLabel *>("scanStatus");
    auto *style = scanner->findChild<QComboBox *>("scanMode");
    auto *mode = scanner->findChild<QComboBox *>("scanClickMode");
    auto *reverse = scanner->findChild<QCheckBox *>("scanReversed");
    CHECK_CAMERA(reverse && reverse->isChecked());
    reverse->click();
    page.setMonitorDeviceType(ip, "AI-Camera", 1, 1);
    CHECK_CAMERA(!reverse->isChecked() && commands.isEmpty());
    CHECK_CAMERA(scanner->isVisible() && style && mode && style->currentIndex() == 1 &&
                 mode->currentIndex() == 1 && number("Arc")->value() == 360 && !number("Arc")->isEnabled());
    style->setCurrentIndex(0);
    CHECK_CAMERA(number("Arc")->isEnabled() && commands.isEmpty());
    scan->click();
    CHECK_CAMERA(status->text().contains("视场角"));
    number("Fov")->setValue(2);
    number("Arc")->setValue(1);
    number("Rate")->setValue(1);
    pose();
    CHECK_CAMERA(waitFor([&] { return current->isEnabled(); }));
    current->click();
    CHECK_CAMERA(number("Yaw")->value() == 0 && number("Pitch")->value() == -1);
    CHECK_CAMERA(confirm(scan, false) && idle() && commands.isEmpty());
    auto start = [&] {
        pose();
        if (!waitFor([&] { return current->isEnabled() && scan->isEnabled(); }))
            return false;
        return confirm(scan) && expect(0x0D0C, packet(0x4b, 0)) && expect(0x0D0C, packet(0x4d, 100)) &&
               expect(0x0D0C, packet(2, 8 << 8));
    };
    CHECK_CAMERA(start());
    pan = 100;
    pose();
    CHECK_CAMERA(expect(0x0D0C, packet(0, 0)) && idle());
    CHECK_CAMERA(status->text().contains("完成") && button("scanSave")->isEnabled());
    snapshot(scanner, "panorama");
    CHECK_CAMERA(reverse && reverse->isVisible() && reverse->isEnabled() && !reverse->isChecked());
    reverse->click();
    current->click();
    CHECK_CAMERA(reverse->isChecked() && qAbs(number("Yaw")->value() + 1.01) < .0001 &&
                 number("Pitch")->value() == -1);
    reverse->click();
    current->click();
    CHECK_CAMERA(!reverse->isChecked() && number("Yaw")->value() == 1 && number("Pitch")->value() == -1);
    number("Yaw")->setValue(0);
    QTemporaryDir root;
    const auto file = root.filePath("panorama.png");
    QTimer::singleShot(60, &page, [file] {
        auto *chooser = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!chooser)
            qFatal("Missing panorama capture save dialog");
        chooser->findChild<QLineEdit *>("fileNameEdit")->setText(file);
        QMetaObject::invokeMethod(chooser, "accept");
    });
    button("scanSave")->click();
    const QImage joined(file);
    CHECK_CAMERA(!joined.isNull() && joined.width() * 9 == joined.height() * 24 &&
                 joined.pixelColor(0, 10) == QColor(Qt::red) && joined.pixelColor(joined.width() - 1, 10) == QColor(Qt::blue));
    auto *view = scanner->findChild<QLabel *>("scanPreview");
    CHECK_CAMERA(view && mode && view->isVisible());
    mode->setCurrentIndex(0);
    scanner->resize(710, 740);
    QApplication::processEvents();
    auto tap = [&](QPointF at, int choice) {
        bool seen = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &page, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                seen = box->text().contains("0.50°");
                box->button(choice > 0 ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            } else if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                       d && d->objectName() == "panoramaDetail") {
                seen = choice == -1 && d->windowTitle().contains("0.50°");
                snapshot(d, "panorama-detail");
                d->reject();
            }
        });
        timer.start(35);
        QMouseEvent click(QEvent::MouseButtonPress,at,view->mapToGlobal(at),Qt::LeftButton,
                          Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&click);
        return seen;
    };
    const auto viewport = view->contentsRect();
    const auto shown = QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter,
        joined.size().scaled(viewport.size(), Qt::KeepAspectRatio), viewport);
    const auto mid = QRectF(shown).center();
    CHECK_CAMERA(tap(mid,-1) && commands.isEmpty());
    mode->setCurrentIndex(1);
    CHECK_CAMERA(!shown.contains({0,0}) && !tap({0,0},0) && commands.isEmpty());
    CHECK_CAMERA(!tap({shown.left()+1.,mid.y()},0) && commands.isEmpty());
    pose();
    CHECK_CAMERA(tap(mid,0) && commands.isEmpty());
    CHECK_CAMERA(tap(mid,1) && expect(0x0D0C,packet(0x4b,50)));
    pan = 50;
    pose();
    CHECK_CAMERA(idle() && status->text().contains("目标方向") && commands.isEmpty());
    CHECK_CAMERA(CameraWire::panoramaHeading(1, 35950, true) == packet(0x4b,49));
    CHECK_CAMERA(CameraWire::panoramaHeading(1,0,true) == packet(0x4b,0));
    CHECK_CAMERA(CameraWire::panoramaHeading(1,36000,false).isEmpty());
    CHECK_CAMERA(tap(mid,1) && expect(0x0D0C,packet(0x4b,50)));
    page.stopMotion();
    CHECK_CAMERA(expect(0x0D0C,packet(0,0)) && idle());
    // An old preview cannot be used to position another device.
    page.setMonitorTarget("127.0.0.2");
    CHECK_CAMERA(!scanner->isVisible() && view->text().contains("等待扫描") && commands.isEmpty());
    page.setMonitorTarget(ip);
    page.setMonitorDeviceType(ip, "AI-Camera", 2, 0);
    button("monitorScan")->click();
    CHECK_CAMERA(scanner->isVisible() && mode->currentIndex() == 1 && style->currentIndex() == 1 &&
                 !reverse->isChecked());
    pan = 0;
    style->setCurrentIndex(0);
    CHECK_CAMERA(number("Arc")->isEnabled() && number("Arc")->value() == 1);
    style->setCurrentIndex(1);
    CHECK_CAMERA(!number("Arc")->isEnabled() && number("Arc")->value() == 360);
    number("Fov")->setValue(180);
    number("Rate")->setValue(60);
    CHECK_CAMERA(commands.isEmpty());
    CHECK_CAMERA(start());
    // The single-scan limit was 1 degree. A loop must reach 360 and cross zero before starting again.
    for (int heading : {12000, 24000, 35000}) {
        if (heading != 35000)
            CHECK_CAMERA(!waitFor([&] { return !commands.isEmpty(); }, 540));
        pan = heading;
        pose();
        CHECK_CAMERA(
            waitFor([&] { return status->text().contains(QString::number(heading / 100.) + ".00°"); }) &&
            commands.isEmpty());
    }
    snapshot(scanner, "panorama-loop");
    pan = 0;
    pose();
    CHECK_CAMERA(expect(0x0D0C, packet(0, 0)) && expect(0x0D0C, packet(0x4b, 0)) && expect(0x0D0C, packet(0x4d, 100)));
    pose();
    CHECK_CAMERA(expect(0x0D0C, packet(2, 8 << 8)));
    qInfo() << "PASS panorama: confirmed single sweep, 360-degree loop through zero and second lap";
    button("scanStop")->click();
    CHECK_CAMERA(expect(0x0D0C, packet(0, 0)) && idle());
    CHECK_CAMERA(start());
    page.stopMotion();
    CHECK_CAMERA(expect(0x0D0C, packet(0, 0)) && idle());
    CHECK_CAMERA(start());
    CHECK_CAMERA(expect(0x0D0C, packet(0, 0)) && idle() && status->text().contains("姿态"));
    button("scanClose")->click();
    CHECK_CAMERA(!scanner->isVisible());
    const QByteArray network = "192.168.000.100255.255.255.000192.168.000.0010.0.0.0";
    page.requestMaintenance("127.0.0.2", 0x0E04, {});
    page.requestMaintenance(ip, 0x0B14, network.chopped(1));
    page.requestMaintenance(ip, 0x0E04, "bad");
    page.requestMaintenance(ip, 0x0E03, {});
    CHECK_CAMERA(maintenance.size() == 4 && !maintenance.contains(QString()) && commands.isEmpty());
    maintenance.clear();
    const QByteArray startUpdate = QByteArray(1, 9) + "127.0.0.1" + char(8) + "test.dev" + be16(5555);
    const QByteArray invalidPath = QByteArray(1, 9) + "127.0.0.1" + char(10) + "../bad.dev" + be16(5555);
    page.requestMaintenance(ip, 0x0E02, invalidPath);
    page.requestMaintenance(ip, 0x0E02, startUpdate.chopped(1) + char(0));
    CHECK_CAMERA(maintenance.size() == 2 && !maintenance.contains(QString()) && commands.isEmpty());
    maintenance.clear();
    auto acknowledge = [&](int code, const QByteArray &payload, int reply) {
        maintenanceReply = QByteArray(1, char(reply));
        page.requestMaintenance(ip, code, payload);
        return expect(code, payload) && waitFor([&] { return maintenance.size() == 1; }) &&
               maintenance.takeFirst().isEmpty() == (reply == 0);
    };
    CHECK_CAMERA(acknowledge(0x0E02, startUpdate, 255) && idle());
    CHECK_CAMERA(acknowledge(0x0E02, startUpdate, 0) && !ready->isEnabled());
    page.requestMaintenance(ip, 0x0E04, {});
    CHECK_CAMERA(maintenance.size() == 1 && !maintenance.takeFirst().isEmpty());
    CHECK_CAMERA(acknowledge(0x0E03, {}, 0) && idle());
    CHECK_CAMERA(acknowledge(0x0E02, startUpdate, 0) && !ready->isEnabled());
    page.requestMaintenance(ip, 0, {});
    CHECK_CAMERA(idle());
    page.requestMaintenance(ip, 0x0E03, {});
    CHECK_CAMERA(maintenance.size() == 1 && !maintenance.takeFirst().isEmpty());
    CHECK_CAMERA(acknowledge(0x0E02, startUpdate, 0));
    maintenanceReply.clear();
    page.requestMaintenance(ip, 0x0E03, {});
    CHECK_CAMERA(expect(0x0E03, {}));
    page.requestMaintenance(ip, 0, {});
    CHECK_CAMERA(!retries.isEmpty() && !retries.takeFirst() && maintenance.size() == 1 &&
                 !maintenance.takeFirst().isEmpty() && login());
    for (int i = 0; i < 4; ++i) {
        const int code = i == 0 ? 0x0B14 : 0x0E04;
        const auto payload = i ? QByteArray() : network;
        maintenanceReply = i == 3 ? QByteArray() : QByteArray(1, char(i == 0 ? 0 : i == 1 ? 255 : 3));
        page.requestMaintenance(ip, code, payload);
        CHECK_CAMERA(expect(code, payload) && waitFor([&] { return !retries.isEmpty(); }));
        CHECK_CAMERA(!retries.takeFirst() && maintenance.size() == 1 && maintenance.takeFirst().isEmpty() == (i < 2));
        if (i < 3)
            CHECK_CAMERA(login());
    }
    qInfo() << "Camera fixture passed: focus, 4 zoom speeds, wiper, reference, diagnostics, calibration, 60 preset actions,"
               " panorama, loop, channel change, telemetry loss, IP, firmware handshake and restart";
    return commands.isEmpty();
#undef CHECK_CAMERA
}
// The mock handles one predetermined query/write pair at a time. These vectors deliberately
// do not use the production setting encoder to calculate the expected request or reply.
struct SettingTrial {
    int query, write, value;
    bool combo;
    QByteArray initial, request, result;
};
#include "parameter_files.h"
bool checkSettingEditors(DevicePage &page, QWidget *tab, QListWidget *catalogList,
                         std::function<void(int, const QByteArray &, QTcpSocket *)> &respond) {
    const QList<SettingTrial> cases{
        {0x0B1E, 0x0B1F, 8, true, "0025", "08", "0028"},
        {0x0B09, 0x0B0A, 0, true, "0002", "000000000000000000", "0000"},
        {0x0B05, 0x0B06, 0, true, "000500", "0400", "000400"},
        {0x0B34, 0x0B35, 4, false, "0000010000000000000000000000000000", "00040000000000000000000000000000",
         "0000040000000000000000000000000000"},
        {0x0B10, 0x0B0F, 1, false, "003230303030313031303030303030", {}, {}},
        {0x0B0D, 0x0B0E, 1, false, "00000033000000000000000000", "010033000000000000000000",
         "00010033000000000000000000"},
        {0x0B11, 0x0B12, 1, false, "000000000000000000000000000000", "0000000100000000000000000000",
         "000000000100000000000000000000"},
        {0x0B20, 0x0B1B, 2, true, "0000", "02", "0002"},
        {0x0B21, 0x0B22, -2, false, "00000000001122334400002710000027100000000000000000",
         "fffe00001122334400002710000027100000000000000000",
         "00fffe00001122334400002710000027100000000000000000"},
        {0x0B23, 0x0B24, 0, true, "0001", "00", "0000"},
        {0x0B25, 0x0B26, 0, false, "0001", "00", "0000"},
        {0x0B27, 0x0B28, 0, false, "0001", "00", "0000"},
        {0x0B40, 0x0B41, 0, true, "0001", "00", "0000"},
        {0x0B42, 0x0B43, 0, true, "0001", "00", "0000"},
        {0x0B44, 0x0B45, 2, false, "0001", "02", "0002"},
        {0x0D08, 0x0D09, 2, false, "00010000000001", "0200000001", "00010200000001"},
        {0x0E0E, 0x0E0F, 1, true, "00aabbcc00ddee000000110000000000000000",
         "aabbcc01ddee000000110000000000000000", "00aabbcc01ddee000000110000000000000000"}};
    auto *read = tab->findChild<QPushButton *>("deviceReadItem");
    QPushButton *apply = nullptr;
    for (auto *b : tab->findChildren<QPushButton *>()) {
        if (b->text() == "确认修改…")
            apply = b;
    }
    if (!read || !apply || !read->isVisible() || !apply->isVisible())
        return false;
    auto *image = tab->findChild<QToolButton *>("deviceImageConfig");
    auto *custom = tab->findChild<QToolButton *>("deviceCustomParameters");
    auto *mix = tab->findChild<QToolButton *>("deviceImageMix");
    auto *progress = page.findChild<QLabel *>("deviceEncodingStatus");
    if (!image || !custom || !mix || !progress || progress->isVisible())
        return false;
    for (auto *group : {mix, custom}) {
        qInfo() << "Checking parameter group" << group->objectName();
        if (!group->isVisible() || group->arrowType() != Qt::RightArrow)
            return false;
        group->click();
        QCoreApplication::processEvents();
        const int code = group == mix ? 0x0B21 : 0x0B34;
        if (catalogList->currentItem()->data(Qt::UserRole).toInt() != code ||
            group->arrowType() != Qt::DownArrow || !apply->isEnabled())
            return false;
        auto *edit = tab->findChild<QSpinBox *>();
        if (!edit || !edit->isVisible())
            return false;
        edit->setValue(7);
        group->click();
        QCoreApplication::processEvents();
        if (edit->isVisible() || apply->isEnabled() || group->arrowType() != Qt::RightArrow)
            return false;
        group->click();
        QCoreApplication::processEvents();
        if (!edit->isVisible() || !apply->isEnabled() || edit->value() != 7)
            return false;
    }
    image->click();
    QCoreApplication::processEvents();
    if (catalogList->currentItem()->data(Qt::UserRole).toInt() != 0x0E0E || !apply->isEnabled())
        return false;
    QStringList lifecycle;
    QElapsedTimer elapsed;
    QObject tracker;
    auto event = [&](const QString &ip, const QString &kind) {
        if (ip != "127.0.0.1")
            qFatal("Video settings signalled on wrong device");
        if (kind == "pause")
            elapsed.start();
        qInfo() << "Encoding 2.1.3.9" << kind << elapsed.elapsed() << "ms";
        if ((kind == "resume" && elapsed.elapsed() < 10000) ||
            (kind == "finish" && elapsed.elapsed() < 13000))
            qFatal("Video settings countdown ended early");
        lifecycle << kind;
    };
    QObject::connect(&page, &DevicePage::encodingPreviewPaused, &tracker,
                     [&](const QString &ip) { event(ip, "pause"); });
    QObject::connect(&page, &DevicePage::encodingPreviewResumeRequested, &tracker,
                     [&](const QString &ip) { event(ip, "resume"); });
    QObject::connect(&page, &DevicePage::encodingPreviewFinished, &tracker,
                     [&](const QString &ip) { event(ip, "finish"); });
    int checked = 0, guarded = 0;
    for (int i = 0; i < catalogList->count(); ++i) {
        catalogList->setCurrentRow(i);
        const int query = catalogList->item(i)->data(Qt::UserRole).toInt();
        auto it = std::find_if(cases.cbegin(), cases.cend(), [=](const auto &c) { return c.query == query; });
        if (it == cases.cend()) {
            if (apply->isEnabled()) {
                qCritical() << "Read-only parameter allowed editing" << hex(query);
                return false;
            }
            ++guarded;
            continue;
        }
        const auto &c = *it;
        qInfo() << "Checking setting" << hex(query) << hex(c.write);
        const auto initial = QByteArray::fromHex(c.initial);
        auto result = QByteArray::fromHex(c.result);
        int step = 0;
        QStringList events;
        QObject observer;
        QObject::connect(&page, &DevicePage::activity, &observer, [&](const QString &s) { events << s; });
        const auto reset = qScopeGuard([&] { respond = {}; });
        respond = [&](int code, const QByteArray &data, QTcpSocket *peer) {
            QByteArray response(1, 0);
            if (step == 1 || step == 3) {
                if (code != c.write)
                    qFatal("Unexpected write code %x", code);
                if (query == 0x0B10) {
                    const auto t = QDateTime::fromString(QString::fromLatin1(data), "yyyyMMddHHmmss");
                    if (data.size() != 14 || !t.isValid() || qAbs(t.secsTo(QDateTime::currentDateTime())) > 5)
                        qFatal("Invalid clock payload");
                    result = QByteArray(1, 0) + data;
                } else if (data != QByteArray::fromHex(c.request))
                    qFatal("Unexpected write body %x %s", code, data.toHex().constData());
            } else {
                if (step > 4 || code != query || data != (query == 0x0D08 ? QByteArray(1, 1) : QByteArray()))
                    qFatal("Unexpected read request %x", code);
                response = step == 4 ? result : initial;
            }
            ++step;
            peer->write(encode(code, response));
        };
        read->click();
        auto saw = [&](const QString &s) {
            return std::any_of(events.cbegin(), events.cend(),
                               [&](const QString &event) { return event.contains(s); });
        };
        auto field = [&](bool edit) {
            if (c.combo) {
                for (auto *w : tab->findChildren<QComboBox *>())
                    if (w->isEnabled() && w->isVisible()) {
                        if (edit)
                            w->setCurrentIndex(w->findData(c.value));
                        return w->currentData().toInt();
                    }
            } else {
                for (auto *w : tab->findChildren<QSpinBox *>())
                    if (w->isEnabled() && w->isVisible()) {
                        if (edit)
                            w->setValue(c.value);
                        return w->value();
                    }
            }
            return -999;
        };
        auto fail = [&](const char *stage) {
            qCritical() << "Setting editor failed" << hex(query) << hex(c.write) << stage << "step" << step
                        << "field" << field(false) << "target" << c.value << "apply" << apply->isEnabled()
                        << "read" << read->isEnabled() << "events" << events;
            return false;
        };
        // A read rebuilds the form. The new editors can still be waiting for Qt's queued show event.
        auto editorReady = [&] { return apply->isEnabled() && field(false) != -999; };
        if (!waitFor([&] { return step == 1 && saw("已读取") && editorReady(); }))
            return fail("initial read or editor visibility");
        const auto before = field(false);
        if (before == -999 || before == c.value)
            return fail("initial value");
        auto submit = [&](bool yes) {
            bool accepted = false;
            QTimer timer;
            QObject::connect(&timer, &QTimer::timeout, &observer, [&] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    accepted = box->text().contains(commandName(query));
                    if (query == 0x0E0E)
                        accepted = accepted && box->text().contains("停止录像") &&
                                   box->text().contains("手动恢复") && box->text().contains("10 秒");
                    box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
                }
            });
            timer.start(10);
            apply->click();
            return accepted;
        };
        if (query == 0x0B23 && !parameterFiles(tab, catalogList, [&] { return field(false); }))
            return fail("parameter file");
        if (field(query != 0x0B23) != c.value || !submit(false) || step != 1)
            return fail("edit or cancel");
        if (!submit(true))
            return fail("first confirmation");
        auto settled = [&](int n, const QString &text) {
            if (!waitFor([&] { return step == n && saw(text); }))
                return false;
            if (query == 0x0E0E) {
                if (!progress->isVisible() || read->isEnabled() || apply->isEnabled() ||
                    page.canDragVideo() || lifecycle != QStringList{"pause"} ||
                    page.showThresholdDetails("127.0.0.1"))
                    return false;
                if (!waitFor([&] { return !progress->isVisible(); }, 15500))
                    return false;
                const QStringList wanted =
                    n == 3 ? QStringList{"pause", "finish"} : QStringList{"pause", "resume", "finish"};
                if (lifecycle != wanted || !read->isEnabled())
                    return false;
                lifecycle.clear();
            }
            return waitFor(editorReady);
        };
        if (!settled(3, "读回与发送值不同") || saw("读回一致") || field(false) != before)
            return fail("mismatched readback");
        if (query == 0x0B23 && tab->findChild<QPushButton *>("deviceDiscardGroups")->isVisible())
            return fail("stale file draft survived readback");
        events.clear();
        if (field(true) != c.value || !submit(true))
            return fail("second confirmation");
        if (!settled(5, "读回一致") || saw("读回与发送值不同") ||
            field(false) != (query == 0x0B10 ? 0 : c.value))
            return fail("matched readback");
        ++checked;
    }
    qInfo() << "Settings editor checks, cancelled, mismatched and matched:" << checked
            << "read-only:" << guarded;
    return checked == 17 && guarded == 6;
}
// This fixture uses a random loopback port and checks the original main client network
// layouts independently of the 48M maintenance payloads.
#include "factory_defaults.h"

bool networkEditorChecks() {
#define CHECK_NET(expr)                                                                                      \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Network UI failed" << __LINE__ << #expr;                                         \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
    QTcpServer listener;
    listener.setProxy(QNetworkProxy::NoProxy);
    CHECK_NET(listener.listen(QHostAddress::LocalHost, 0));
    const QString host = "127.0.0.1", secret = QUuid::createUuid().toString();
    DevicePage page;
    page.setHost(host);
    page.setPort(listener.serverPort());
    page.resize(850, 530);
    page.show();
    auto *tabs = page.findChild<QTabWidget *>();
    auto *list = page.findChild<QListWidget *>();
    auto *connect = page.findChild<QPushButton *>("deviceConnect");
    auto *panel = page.findChild<QWidget *>("networkSettings");
    auto *link = page.findChild<QPushButton *>("deviceNetworkSettings");
    CHECK_NET(tabs && list && connect && panel && link && page.canDragVideo() &&
              !page.showThresholdDetails(host));
    tabs->setCurrentIndex(1);
    list->setCurrentRow(5);
    CHECK_NET(link->isVisible());
    link->click();
    QApplication::processEvents();
    CHECK_NET(panel->isVisible());
    auto button = [&](const QString &key) { return panel->findChild<QPushButton *>("network" + key); };
    auto edit = [&](const QString &key) { return panel->findChild<QLineEdit *>("network" + key); };
    auto *read = button("Read"), *address = button("WriteDevice"), *serial = button("WriteServer"),
         *stream = button("WriteStream");
    auto *ip = edit("Address"), *mask = edit("Mask"), *gw = edit("Gateway"), *srv = edit("Server"),
         *url = edit("Stream");
    auto *report = panel->findChild<QLabel *>("networkResult");
    CHECK_NET(read && address && serial && stream && ip && mask && gw && srv && url && report);
    auto *range = edit("RangeIp"), *light = edit("LightIp");
    auto *open = panel->findChild<QPushButton *>("btnAILaserRangingTest"),
         *writeRange = panel->findChild<QPushButton *>("btnAI_LaserRanging"),
         *writeLight = panel->findChild<QPushButton *>("btnLaserFillLight");
    CHECK_NET(range && light && open && writeRange && writeLight);
    for (auto *key : {read, address, serial, stream, open, writeRange, writeLight})
        CHECK_NET(!key->isEnabled() && key->isVisible() &&
                  panel->rect().contains(key->mapTo(panel, key->rect().center())));
    QList<bool> ends;
    QStringList restarts, events;
    QObject::connect(&page, &DevicePage::monitorEnded, &page,
                     [&](const QString &, bool retry) { ends << retry; });
    QObject::connect(&page, &DevicePage::networkRestartRequested, &page,
                     [&](const QString &ip) { restarts << ip; });
    QObject::connect(&page, &DevicePage::activity, &page, [&](const QString &event) { events << event; });
    QTcpSocket *peer = nullptr;
    auto expect = [&](int code, const QByteArray &payload = {}) {
        const auto packet = encode(code, payload);
        return waitFor([&] { return controlBytes(peer) >= packet.size(); }) &&
               peer->read(packet.size()) == packet;
    };
    auto fields = [](const QStringList &addresses) {
        QByteArray response;
        for (const auto &address : addresses)
            response += char(address.size()) + address.toLatin1();
        return response;
    };
    const auto network = fields({host, "255.255.255.0", "127.0.0.254", "10.5.0.2"});
    const auto current = fields({"127.0.0.8"});
    auto send = [&](int code, const QByteArray &p) { peer->write(encode(code, p)); };
    auto start = [&](bool auth, const QByteArray &fw = {}) {
        if (auth) {
            page.findChild<QLineEdit *>("deviceUser")->setText("fixture");
            page.findChild<QLineEdit *>("devicePassword")->setText(secret);
        }
        connect->click();
        if (!waitFor([&] { return listener.hasPendingConnections(); }) || page.canDragVideo())
            return false;
        peer = listener.nextPendingConnection();
        if (auth) {
            if (!expect(0x0A01, loginPayload(host, "fixture", secret)))
                return false;
            send(0x0A01, QByteArray(1, 0));
        }
        for (int cmd : {0x0E05, 0x0B1E, 0x0B09, 0x0B13, 0x0B34}) {
            if (!expect(cmd))
                return false;
            if (cmd == 0x0B13)
                send(cmd, network);
            else if (cmd == 0x0E05 && !fw.isEmpty())
                send(cmd, QByteArray(1, 0) + fw + "TEST_SW" + QByteArray(36, 0));
            else if (cmd == 0x0B34 || cmd == 0x0B09)
                send(cmd, QByteArray(cmd == 0x0B34 ? 17 : 2, 0));
            else
                peer->write(example(cmd));
        }
        return waitFor([&] { return read->isEnabled() && page.canDragVideo(); });
    };
    auto reread = [&](const QByteArray &net) {
        read->click();
        if (!expect(0x0B13) || read->isEnabled() || page.canDragVideo() || page.showThresholdDetails(host))
            return false;
        send(0x0B13, net);
        if (!expect(0x0B29))
            return false;
        send(0x0B29, current);
        if (!expect(0x0B31))
            return false;
        send(0x0B31, fields({"127.0.0.6"}));
        if (!expect(0x0B38))
            return false;
        send(0x0B38, fields({"127.0.0.7"}));
        return waitFor([&] { return read->isEnabled(); });
    };
    auto confirm = [&](QPushButton *key, bool allow, bool interrupt = false, const QString &detail = {}) {
        bool opened = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &page, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                opened = box->text().contains(host) && !box->text().contains("private-query") &&
                         box->text().contains(detail);
                if (interrupt)
                    page.stopAll();
                box->button(allow ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        timer.start(15);
        key->click();
        return opened;
    };
    CHECK_NET(start(false, "2.1.3.9") && reread(network) && !page.showThresholdDetails(host));
    CHECK_NET(!serial->isEnabled() && !address->isEnabled() && !stream->isEnabled());
    CHECK_NET(!open->isEnabled() && !writeRange->isEnabled() && !writeLight->isEnabled());
    auto *image = page.findChild<QToolButton *>("deviceImageConfig");
    auto *apply = page.findChild<QPushButton *>("deviceWriteItem");
    auto *progress = page.findChild<QLabel *>("deviceEncodingStatus");
    CHECK_NET(image && apply && progress);
    const auto initial = QByteArray::fromHex("00aabbcc00ddee100000110000000000000000");
    const auto expected = QByteArray::fromHex("aabbcc03ddee060001110000000000000000");
    auto loadEncoding = [&](const QByteArray &reply = {}) {
        tabs->setCurrentIndex(1);
        image->click();
        if (!expect(0x0E0E))
            return false;
        send(0x0E0E, reply.isEmpty() ? initial : reply);
        return waitFor([&] { return page.findChild<QComboBox *>("deviceResolution") != nullptr; });
    };
    CHECK_NET(loadEncoding() && !apply->isEnabled());
    auto *readItem = page.findChild<QPushButton *>("deviceReadItem");
    CHECK_NET(readItem);
    for (int row = 0; row < list->count(); ++row)
        if (list->item(row)->data(Qt::UserRole).toInt() == 0x0B44)
            list->setCurrentRow(row);
    readItem->click();
    CHECK_NET(expect(0x0B44));
    send(0x0B44, QByteArray::fromHex("0001"));
    CHECK_NET(waitFor([&] { return list->currentItem()->text().endsWith("✓"); }) && !apply->isEnabled());
    CHECK_NET(!waitFor([&] { return controlBytes(peer); }, 120));
    list->setCurrentRow(5);
    link->click();
    connect->click();
    CHECK_NET(waitFor([&] { return ends.size() == 1; }) && page.canDragVideo());
    CHECK_NET(start(true) && !serial->isEnabled() && address->isEnabled() && stream->isEnabled());
    CHECK_NET(!page.showThresholdDetails("127.0.0.2") && page.showThresholdDetails(host));
    CHECK_NET(tabs->currentIndex() == 1 && list->currentItem() &&
              list->currentItem()->data(Qt::UserRole).toInt() == 0x0B34 && !controlBytes(peer));
    list->setCurrentRow(5);
    link->click();
    CHECK_NET(panel->isVisible());
    CHECK_NET(reread(fields({host, "255.255.255.0", "0.0.0.0"})) && !address->isEnabled() &&
              !serial->isEnabled());
    CHECK_NET(reread(fields({"127.0.0.2", "255.255.255.0", "0.0.0.0", "0.0.0.0"})) && !address->isEnabled() &&
              !stream->isEnabled());
    CHECK_NET(reread(network) && ip->text() == host && mask->text() == "255.255.255.0" &&
              gw->text() == "127.0.0.254" && srv->text() == "127.0.0.8");
    const auto dest = qEnvironmentVariable("CAMERA_UI_OUTPUT");
    if (!dest.isEmpty()) {
        QDir().mkpath(dest);
        CHECK_NET(page.grab().save(QDir(dest).filePath("network.png")));
    }
    auto reject = [&](QPushButton *key) {
        QTimer timer;
        bool dialog = false;
        QObject::connect(&timer, &QTimer::timeout, &page, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                dialog = true;
                box->reject();
            }
        });
        timer.start(15);
        key->click();
        return !dialog && !report->text().isEmpty() && !controlBytes(peer);
    };
    CHECK_NET(reject(address));
    mask->setText("255.0.255.0");
    CHECK_NET(reject(address));
    mask->setText("255.255.255.0");
    gw->setText("10.0.0.1");
    CHECK_NET(reject(address));
    gw->setText("127.0.0.254");
    for (const auto &v : {"127.0.1.20", "127.0.0.1", "127.0.0.0", "127.0.0.255", "127.0.0.8", "not-an-ip"}) {
        srv->setText(v);
        CHECK_NET(reject(serial));
    }
    QUrl withAccount("rtsp://127.0.0.2/live");
    withAccount.setUserName(QUuid::createUuid().toString(QUuid::WithoutBraces));
    for (const auto &v : QStringList{"", "file:///invalid", withAccount.toString(), "rtsp://127.0.0.2:0/video",
                                     "rtsp://224.0.0.1/video"}) {
        url->setText(v);
        CHECK_NET(reject(stream));
    }
    const QByteArray suffix = "255.255.255.000127.000.000.254010.005.000.002";
    const auto serialPacket = "127.000.000.009" + suffix;
    srv->setText("127.0.0.9");
    CHECK_NET(confirm(serial, false) && !controlBytes(peer));
    for (auto ack : {QByteArray(1, 1), QByteArray(2, 0)}) {
        CHECK_NET(confirm(serial, true) && expect(0x0B30, serialPacket) && !read->isEnabled());
        send(0x0B30, ack);
        CHECK_NET(waitFor([&] { return read->isEnabled(); }) && !serial->isEnabled() &&
                  report->text().contains("未确认"));
        CHECK_NET(reread(network));
        srv->setText("127.0.0.9");
    }
    for (bool match : {false, true}) {
        srv->setText("127.0.0.9");
        CHECK_NET(confirm(serial, true) && expect(0x0B30, serialPacket) && !page.canDragVideo());
        send(0x0B30, QByteArray(1, 0));
        CHECK_NET(expect(0x0B29) && !serial->isEnabled());
        send(0x0B29, match ? fields({"127.000.000.009"}) : current);
        CHECK_NET(waitFor([&] { return serial->isEnabled(); }) && page.canDragVideo());
        CHECK_NET(srv->text() == (match ? "127.0.0.9" : "127.0.0.8") &&
                  report->text().contains(match ? "一致" : "不符"));
    }
    CHECK_NET(range->text() == "127.0.0.6" && light->text() == "127.0.0.7" && open->isEnabled());
    bool seenDialog = false;
    QTimer closeDialog;
    QObject::connect(&closeDialog, &QTimer::timeout, &page, [&] {
        if (auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
            seenDialog = dlg->objectName() == "rangingDialog";
            dlg->reject();
        }
    });
    closeDialog.start(15);
    open->click();
    CHECK_NET(seenDialog && !controlBytes(peer));
    seenDialog = false;
    range->setText("127.0.0.10");
    open->click();
    closeDialog.stop();
    CHECK_NET(!seenDialog && report->text().contains("核对") && !controlBytes(peer));
    range->setText("127.0.0.6");
    for (bool isRange : {true, false}) {
        auto *key = isRange ? writeRange : writeLight;
        auto *field = isRange ? range : light;
        int set = isRange ? 0x0B32 : 0x0B39, query = isRange ? 0x0B31 : 0x0B38;
        const QString old = isRange ? "127.0.0.6" : "127.0.0.7", next = isRange ? "127.0.0.10" : "127.0.0.11";
        const auto packet = (isRange ? "127.000.000.010" : "127.000.000.011") + suffix;
        CHECK_NET(key->isEnabled() && field->text() == old && reject(key));
        for (auto invalid :
             {"127.0.1.20", "127.0.0.1", "127.0.0.0", "127.0.0.255", "127.0.0.254", "224.0.0.1", "invalid"}) {
            field->setText(invalid);
            CHECK_NET(reject(key));
        }
        field->setText(next);
        CHECK_NET(confirm(key, false) && !controlBytes(peer));
        for (auto ack : {QByteArray(1, 1), QByteArray(2, 0)}) {
            CHECK_NET(confirm(key, true) && expect(set, packet) && !read->isEnabled());
            send(set, ack);
            CHECK_NET(waitFor([&] { return read->isEnabled(); }) && !key->isEnabled() &&
                      report->text().contains("未确认") && !controlBytes(peer));
            CHECK_NET(reread(network));
            field->setText(next);
        }
        for (int mode : {0, 1, 2}) {
            field->setText(next);
            mask->setText("255.255.0.0");
            gw->setText("127.0.0.201");
            CHECK_NET(confirm(key, true) && expect(set, packet) && !page.canDragVideo());
            send(set, QByteArray(1, 0));
            CHECK_NET(expect(query) && !key->isEnabled());
            send(query, mode == 0 ? QByteArray::fromHex("0f3132372e") : fields({mode == 1 ? old : next}));
            CHECK_NET(waitFor([&] { return read->isEnabled(); }) && page.canDragVideo());
            if (!mode) {
                CHECK_NET(!key->isEnabled() && field->text().isEmpty() && report->text().contains("未确认"));
                CHECK_NET(reread(network));
            } else {
                CHECK_NET(key->isEnabled() && field->text() == (mode == 1 ? old : next) &&
                          report->text().contains(mode == 1 ? "不符" : "一致"));
            }
        }
    }
    CHECK_NET(restarts.isEmpty() && reread(network));
    qInfo() << "PASS peripheral IP controls: cancel, validation, 60-byte requests, bad ack, missing, stale "
               "and matching readback, passive dialog";
    ip->setText("127.0.0.13");
    CHECK_NET(confirm(address, false) && !controlBytes(peer));
    CHECK_NET(confirm(address, true) && expect(0x0B14, "127.000.000.013" + suffix));
    send(0x0B14, QByteArray(1, char(0xff)));
    CHECK_NET(waitFor([&] { return ends.size() == 2; }) && !ends.last() && restarts == QStringList{host} &&
              report->text().contains("已应答"));
    CHECK_NET(start(true));
    const auto source = QString("rtsp://127.0.0.8:554/示例?fixture=private-query");
    url->setText(source);
    CHECK_NET(confirm(stream, false) && !controlBytes(peer));
    CHECK_NET(confirm(stream, true) && expect(0x0B18, source.toUtf8()) && url->text().isEmpty());
    send(0x0B18, QByteArray(1, 0));
    CHECK_NET(waitFor([&] { return ends.size() == 3; }) && !ends.last() && restarts.size() == 2 &&
              !events.join(' ').contains("private-query"));
    CHECK_NET(start(true));
    url->setText(source);
    CHECK_NET(confirm(stream, true) && expect(0x0B18, source.toUtf8()));
    peer->abort();
    CHECK_NET(waitFor([&] { return ends.size() == 4; }) && !ends.last() && report->text().contains("未确认"));
    CHECK_NET(start(true));
    ip->setText("127.0.0.13");
    CHECK_NET(confirm(address, true, true) && restarts.size() == 3);
    CHECK_NET(waitFor([&] { return !read->isEnabled(); }));
    qInfo() << "PASS main network settings: four-field IP, serial verification, RTSP update and interruption";
    int pauses = 0, resumes = 0, finishes = 0;
    QObject tracker;
    QObject::connect(&page, &DevicePage::encodingPreviewPaused, &tracker, [&](const QString &) { ++pauses; });
    QObject::connect(&page, &DevicePage::encodingPreviewResumeRequested, &tracker,
                     [&](const QString &) { ++resumes; });
    QObject::connect(&page, &DevicePage::encodingPreviewFinished, &tracker,
                     [&](const QString &) { ++finishes; });
    auto updateEncoding = [&] {
        auto *resolution = page.findChild<QComboBox *>("deviceResolution");
        auto *rate = page.findChild<QComboBox *>("deviceBitRate");
        auto *codec = page.findChild<QComboBox *>("deviceCodec");
        if (!resolution || !rate || !codec || resolution->count() != 4 || rate->count() != 5 ||
            codec->count() != 2 || resolution->currentIndex() != 1 || rate->currentIndex() ||
            codec->currentIndex() || rate->itemData(4).toInt() != 512)
            return false;
        resolution->setCurrentIndex(0);
        rate->setCurrentIndex(2);
        codec->setCurrentIndex(1);
        return confirm(apply, true) && expect(0x0E0F, expected);
    };
    CHECK_NET(start(true, "2.1.3.9"));
    CHECK_NET(!waitFor([&] { return controlBytes(peer); }, 90)); // Network page only.
    tabs->setCurrentIndex(1);
    tabs->setCurrentIndex(0);
    CHECK_NET(!waitFor([&] { return controlBytes(peer); }, 90));
    QElapsedTimer delay;
    delay.start();
    tabs->setCurrentIndex(1);
    CHECK_NET(expect(0x0B21) && delay.elapsed() >= 45 && !page.canDragVideo());
    send(0x0B21, QByteArray(25, 0));
    CHECK_NET(waitFor([&] { return events.contains("图像融合 已读取"); }));
    tabs->setCurrentIndex(0);
    tabs->setCurrentIndex(1);
    CHECK_NET(!waitFor([&] { return controlBytes(peer); }, 120));
    page.stopAll();
    CHECK_NET(start(true, "2.1.3.9") && expect(0x0B21));
    send(0x0B21, QByteArray(24, 0));
    CHECK_NET(waitFor([&] { return page.canDragVideo(); }));
    CHECK_NET(!waitFor([&] { return controlBytes(peer); }, 120));
    qInfo() << "PASS fusion initial read: 50 ms, visible parameter page, once per authenticated session";
#ifdef Q_OS_WIN
    const auto menuMatches = [](QComboBox *box, const QList<QPair<int, QString>> &items) {
        if (!box || box->count() != items.size())
            return false;
        for (int i = 0; i < items.size(); ++i)
            if (box->itemData(i) != items.at(i).first || box->itemText(i) != items.at(i).second)
                return false;
        return true;
    };
    const QList<QPair<int, QString>> rates = {{4096, "4M (4096)"}, {2048, "2M (2048)"}, {1536, "1.5M (1536)"},
                                             {1024, "1M (1024)"}, {512, "0.5M (512)"}};
    const QList<QPair<int, QString>> sizes = {{3, "1440P"}, {0, "1080P"}, {1, "720P"}, {2, "PAL D1"}};
    const QList<QPair<int, QString>> codecs = {{0, "H264"}, {1, "H265"}};
    auto rejectEncoding = [&] {
        send(0x0E0F, QByteArray(1, 1));
        return waitFor([&] { return !page.findChild<QComboBox *>("deviceResolution"); }) && !pauses &&
               !finishes && !progress->isVisible();
    };
    // Different resolution and codec bytes on every turn catch any switch to presentation order.
    for (int i = 0; i < 8; ++i) {
        const int reading = i < 5 ? rates.at(i).first : QList<int>{0, 4000, 65535}.at(i - 5);
        auto reply = initial;
        reply[4] = char(i % 4);
        reply[7] = char(reading >> 8);
        reply[8] = char(reading);
        reply[9] = char(i % 2);
        CHECK_NET(loadEncoding(reply));
        QApplication::processEvents();
        auto *resolution = page.findChild<QComboBox *>("deviceResolution");
        auto *rate = page.findChild<QComboBox *>("deviceBitRate");
        auto *codec = page.findChild<QComboBox *>("deviceCodec");
        auto choices = rates;
        if (i >= 5)
            choices.append({reading, QString("保留原值 %1（原厂显示 4M）").arg(reading)});
        CHECK_NET(menuMatches(resolution, sizes) && menuMatches(codec, codecs) && menuMatches(rate, choices));
        CHECK_NET(resolution->y() < codec->y() && codec->y() < rate->y());
        CHECK_NET(resolution->currentData().toInt() == i % 4 && codec->currentIndex() == i % 2 &&
                  rate->currentIndex() == qMin(i, 5) && rate->currentData().toInt() == reading);
        // Changing only the codec must not normalise unknowns, including zero, to 4096.
        codec->setCurrentIndex(1 - i % 2);
        auto changed = reply.mid(1);
        changed[8] = char(1 - i % 2);
        CHECK_NET(confirm(apply, true) && expect(0x0E0F, changed) && rejectEncoding());
    }
    {
        const auto reply = QByteArray::fromHex("00aabbcc00ddee0fa000110000000000000000");
        CHECK_NET(loadEncoding(reply));
        auto *rate = page.findChild<QComboBox *>("deviceBitRate");
        CHECK_NET(rate && rate->currentData().toInt() == 4000);
        rate->setCurrentIndex(0);
        const QString change = "设备读数 4000 → 拟提交 4M (4096)";
        CHECK_NET(confirm(apply, false, false, change) && !controlBytes(peer));
        rate->setCurrentIndex(5);
        CHECK_NET(rate->currentData().toInt() == 4000);
        QTemporaryDir temp;
        const auto path = temp.filePath("video.json");
        auto *load = page.findChild<QPushButton *>("deviceLoadGroups");
        CHECK_NET(temp.isValid() && load && load->isEnabled() &&
                  ParameterFile::save(path, {{0x0E0E, {2, 4096, 1}}}));
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &page, [&] {
            auto *dialog = QApplication::activeModalWidget();
            if (!dialog)
                return;
            if (auto *file = qobject_cast<QFileDialog *>(dialog)) {
                file->findChild<QLineEdit *>("fileNameEdit")->setText(path);
                QMetaObject::invokeMethod(file, "accept");
                return;
            }
            auto *all = dialog->findChild<QCheckBox *>("deviceParameterSelectAll");
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            if (!all || !buttons || !all->isEnabled() || all->isChecked())
                qFatal("Expected the saved video group to be selectable");
            all->click();
            buttons->button(QDialogButtonBox::Ok)->click();
        });
        timer.start(25);
        load->click();
        timer.stop();
        auto *resolution = page.findChild<QComboBox *>("deviceResolution");
        auto *codec = page.findChild<QComboBox *>("deviceCodec");
        rate = page.findChild<QComboBox *>("deviceBitRate");
        CHECK_NET(resolution && codec && rate && resolution->currentText() == "PAL D1" &&
                  codec->currentText() == "H265" && rate->currentText() == "4M (4096)");
        CHECK_NET(!controlBytes(peer) && confirm(apply, true, false, change) &&
                  expect(0x0E0F, QByteArray::fromHex("aabbcc02ddee100001110000000000000000")) && rejectEncoding());
    }
    qInfo() << "PASS Windows encoding menus, exact raw bit rates, explicit preset and video file field order";
#endif
    for (const auto &ack : {QByteArray(1, 1), QByteArray(2, 0)}) {
        CHECK_NET(loadEncoding() && updateEncoding());
        send(0x0E0F, ack);
        CHECK_NET(waitFor([&] { return !page.findChild<QComboBox *>("deviceResolution"); }) && !pauses &&
                  !finishes && !progress->isVisible());
    }
    CHECK_NET(loadEncoding() && updateEncoding());
    send(0x0E0F, QByteArray(1, 0));
    CHECK_NET(expect(0x0E0E) && pauses == 1 && !finishes);
    peer->abort();
    CHECK_NET(waitFor([&] { return finishes == 1 && !progress->isVisible(); }));
    CHECK_NET(start(true, "2.1.3.8") && loadEncoding() && updateEncoding());
    send(0x0E0F, QByteArray(1, 0));
    CHECK_NET(expect(0x0E0E) && pauses == 2 && progress->isVisible());
    send(0x0E0E, QByteArray(1, 0) + expected);
    CHECK_NET(waitFor([&] { return events.contains("视频编码 读回一致"); }));
    if (!dest.isEmpty())
        CHECK_NET(page.grab().save(QDir(dest).filePath("encoding-wait.png")));
    CHECK_NET(waitFor(
        [&] {
            controlBytes(peer);
            return finishes == 2;
        },
        15500));
    CHECK_NET(!resumes && !progress->isVisible() && apply->isEnabled() && !controlBytes(peer));
    if (!dest.isEmpty())
        CHECK_NET(page.grab().save(QDir(dest).filePath("encoding.png")));
    page.stopAll();
    qInfo()
        << "PASS video encoding controls, invalid acknowledgments, interrupted readback and older firmware";
    auto *service = page.findChild<QWidget *>("mainMaintenance");
    auto *restart = page.findChild<QPushButton *>("btnDeviceRestart");
    auto *restore = page.findChild<QPushButton *>("btnRestoreFactory");
    auto *upgrade = page.findChild<QPushButton *>("btnUpDate");
    auto *trial = page.findChild<QPushButton *>("deviceFirmwareTrial");
    auto *cancel = page.findChild<QPushButton *>("deviceFirmwareCancel");
    auto *choice = page.findChild<QComboBox *>("deviceRestoreItem");
    auto *result = page.findChild<QLabel *>("deviceMaintenanceResult");
    CHECK_NET(service && restart && restore && upgrade && trial && cancel && choice && result);
    tabs->setCurrentIndex(tabs->count() - 1);
    QApplication::processEvents();
    CHECK_NET(service->isVisible() && !restart->isEnabled() && !trial->isEnabled());
    page.setMaintenanceAdmin(true);
    CHECK_NET(!restart->isEnabled() && !restore->isEnabled() && !upgrade->isEnabled() && trial->isEnabled());
    QStringList stopped;
    QObject::connect(&page, &DevicePage::maintenancePreviewStopped, &page,
                     [&](const QString &ip) { stopped << ip; });
    auto *dry = page.findChild<QPushButton *>("deviceDefaultsTrial");
    auto *stopDry = page.findChild<QPushButton *>("deviceDefaultsStop");
    CHECK_NET(dry && stopDry && dry->isEnabled());
    dry->click();
    CHECK_NET(stopDry->isEnabled() && !restore->isEnabled());
    stopDry->click();
    CHECK_NET(waitFor([&] { return dry->isEnabled() && result->text().contains("已停止"); }));
    CHECK_NET(start(true, "unknown") && !upgrade->isEnabled() && !restart->isEnabled() &&
              !restore->isEnabled());
    page.stopAll();
    CHECK_NET(start(true, "2.1.3.9"));
    page.setMaintenanceAdmin(false);
    CHECK_NET(!restart->isEnabled() && !restore->isEnabled() && !trial->isEnabled());
    page.setMaintenanceAdmin(true);
    CHECK_NET(confirm(restart, false) && confirm(restore, false) && !controlBytes(peer));
    CHECK_NET(confirm(restart, true) && expect(0x0E04));
    send(0x0E04, QByteArray(1, char(0xff)));
    CHECK_NET(waitFor([&] { return peer->state() == QAbstractSocket::UnconnectedState; }) &&
              stopped.isEmpty());
    CHECK_NET(start(true, "2.1.3.9") && restart->isEnabled() && upgrade->isEnabled());
    if (!dest.isEmpty())
        CHECK_NET(page.grab().save(QDir(dest).filePath("device-maintenance.png")));
    const QByteArray zero(1, 0);
    for (int i = 0; i < 2; ++i) {
        choice->setCurrentIndex(i);
        const int query = i ? 0x0B27 : 0x0B20;
        CHECK_NET(confirm(restore, true) && expect(query) && !restart->isEnabled());
        send(query, zero + char(1));
        CHECK_NET(expect(i ? 0x0B28 : 0x0B1B, zero));
        send(i ? 0x0B28 : 0x0B1B, zero);
        CHECK_NET(expect(query));
        send(query, zero + zero);
        CHECK_NET(waitFor([&] { return result->text().contains("读回一致") && restore->isEnabled(); }));
    }
    CHECK_NET(confirm(restore, true) && expect(0x0B27));
    send(0x0B27, zero + char(9));
    CHECK_NET(waitFor([&] { return restore->isEnabled(); }) && !controlBytes(peer));
    CHECK_NET(confirm(restore, true) && expect(0x0B27));
    send(0x0B27, zero + char(1));
    CHECK_NET(expect(0x0B28, zero));
    send(0x0B28, zero);
    CHECK_NET(expect(0x0B27));
    send(0x0B27, zero + char(1));
    CHECK_NET(waitFor([&] { return result->text().contains("不同"); }));
    CHECK_NET(factoryDefaultsChecks(page, peer, expect, send, dest));
    CHECK_NET(confirm(restart, true) && expect(0x0E04));
    send(0x0E04, zero);
    CHECK_NET(waitFor([&] { return stopped.size() == 1 && !restart->isEnabled(); }) && stopped[0] == host);
    QTemporaryDir files;
    const auto path = files.filePath("test.dev");
    QFile dev(path);
    const QByteArray raw(1024, 'x');
    CHECK_NET(files.isValid() && dev.open(QIODevice::WriteOnly) && dev.write(raw) == raw.size());
    dev.close();
    auto chooseFirmware = [&](QPushButton *key, bool yes) {
        bool selected = false, reviewed = false, accepted = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &page, [&] {
            auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (auto *file = qobject_cast<QFileDialog *>(d)) {
                file->findChild<QLineEdit *>("fileNameEdit")->setText(path);
                selected = true;
                QMetaObject::invokeMethod(file, "accept", Qt::DirectConnection);
            } else if (d && d->objectName() == "deviceFirmwareReview") {
                auto *ok = d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
                reviewed = !ok->isEnabled();
                d->findChild<QCheckBox *>("deviceFirmwareConsent")->click();
                ok->click();
            } else if (auto *box = qobject_cast<QMessageBox *>(d)) {
                accepted = box->text().contains(path);
                box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        timer.start(30);
        key->click();
        return selected && accepted && (key == trial || reviewed);
    };
    CHECK_NET(chooseFirmware(trial, true) &&
              waitFor([&] { return result->text().contains("模拟收发一致"); }));
    const auto offer = QByteArray::fromHex("09") + host.toLatin1() + char(8) + "test.dev" + be16(5555);
    CHECK_NET(start(true, "2.0.2.3") && chooseFirmware(upgrade, false) && !controlBytes(peer));
    CallbackGuard callbackGuard;
    CHECK_NET(callbackGuard.acquire());
    CHECK_NET(chooseFirmware(upgrade, true) && expect(0x0E02, offer) && cancel->isEnabled());
    cancel->click();
    CHECK_NET(waitFor([&] { return peer->state() == QAbstractSocket::UnconnectedState; }) &&
              stopped.size() == 1);
    for (int block : {512, 1024}) {
        CHECK_NET(start(true, block == 512 ? "2.0.2.3" : "2.0.2.4"));
        CHECK_NET(chooseFirmware(upgrade, true) && expect(0x0E02, offer));
        send(0x0E02, zero);
        QTcpSocket callback;
        callback.setProxy(QNetworkProxy::NoProxy);
        callback.connectToHost(QHostAddress::LocalHost, 5555);
        CHECK_NET(waitFor([&] { return callback.state() == QAbstractSocket::ConnectedState; }));
        for (int n = 0; n <= 1024 / block; ++n) {
            QByteArray packet(8, 0);
            qToBigEndian<quint32>(3, packet.data());
            qToBigEndian<quint32>(n + 1, packet.data() + 4);
            packet += raw.mid(n * block, block);
            CHECK_NET(callback.write("R", 1) == 1 &&
                      waitFor([&] { return callback.bytesAvailable() >= packet.size(); }) &&
                      callback.readAll() == packet);
        }
        QElapsedTimer lastBlock;
        lastBlock.start();
        CHECK_NET(callback.write("R", 1) == 1);
        // Close from the simulated receiver so TIME_WAIT uses its ephemeral port, not 5555.
        callback.disconnectFromHost();
        CHECK_NET(expect(0x0E03) && lastBlock.elapsed() >= 195 && !cancel->isEnabled());
        send(0x0E03, zero);
        CHECK_NET(waitFor([&] { return peer->state() == QAbstractSocket::UnconnectedState; }) &&
                  result->text().contains("传输已应答"));
    }
    CHECK_NET(stopped == QStringList({host, host, host}));
    qInfo() << "PASS main maintenance controls, role lock, restart, display defaults and 512/1024 firmware";
    return true;
#undef CHECK_NET
}
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir preferences;
    if (!preferences.isValid())
        return 99;
    app.setOrganizationName("device-tests");
    app.setApplicationName("camera");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, preferences.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, preferences.filePath("system"));
    if (QSettings().contains("desktop/proportionalSpeed"))
        return 98;
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    if (app.arguments().contains("--monitor-only"))
        return monitorChecks() ? 0 : 15;
    if (!panoramaStripChecks())
        return 20;
    if (!panoramaPreferences())
        return 19;
    if (!networkEditorChecks())
        return 18;
    if (!cameraActionChecks())
        return 16;
    if (!connectionChecks())
        return 14;
    if (!monitorChecks())
        return 15;
    QTcpServer listener;
    listener.setProxy(QNetworkProxy::NoProxy);
    if (!listener.listen(QHostAddress::LocalHost, 0))
        return 2;

    std::function<void(int, const QByteArray &, QTcpSocket *)> respond;
    int connected = 0, closed = 0, writes = 0, reads = 0, logout = 0, alarms = 0, controls = 0, confirmed = 0;
    int protocol = 1;
    int bandWrites = 0, combination = 0x25;
    QList<int> bandResults;
    QByteArray pending;
    QList<QByteArray> motions;
    DevicePage page;
    page.setHost("127.0.0.1");
    page.setPort(listener.serverPort());
    page.resize(850, 530);
    page.show();
    auto press = [&](const QString &label) {
        for (auto *key : page.findChildren<QPushButton *>())
            if (key->text() == label && key->isEnabled() && key->isVisible()) {
                key->click();
                return;
            }
        qFatal("Button missing or disabled %s", qPrintable(label));
    };
    QObject::connect(&listener, &QTcpServer::newConnection, &page, [&] {
        auto *peer = listener.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::readyRead, &page, [&, peer] {
            pending += peer->readAll();
            while (pending.size() >= 12) {
                const int n = number(pending, 7), code = number(pending, 5);
                if (pending.size() < 12 + n)
                    return;
                const auto p = pending.mid(9, n);
                if (encode(code, p) != pending.left(12 + n))
                    qFatal("Invalid outgoing packet");
                pending.remove(0, 12 + n);
                if (code == 0x0A03 && p == QByteArray::fromHex("000f")) {
                    peer->write(encode(code, QByteArray(1, 0)));
                    continue;
                }
                if (respond) {
                    respond(code, p, peer);
                    continue;
                }
                QByteArray answer(1, 0);
                for (const auto &cmd : catalog())
                    if (cmd.code == code) {
                        ++reads;
                        answer = QByteArray(qMax(cmd.length, 1), 0);
                        if (code == 0x0E05)
                            answer.replace(1, 7, "2.1.3.9");
                        if (code == 0x0B1E)
                            answer[1] = char(combination);
                        if (code == 0x0B34) {
                            answer = QByteArray(17, 0);
                            answer[2] = char(protocol);
                        } else if (cmd.length < 0)
                            answer = QByteArray(1, 9) + "127.0.0.1";
                    }
                if (code == 0x0B35) {
                    if (p.size() != 16 || number(p, 0) != 3)
                        qFatal("Incorrect parameter write");
                    protocol = 3;
                    ++writes;
                }
                if (code == 0x0B1F) {
                    ++bandWrites;
                    if (p.size() != 1 || p.at(0) != (bandWrites == 1 ? 1 : 2))
                        qFatal("Incorrect band selection");
                    if (bandWrites == 1)
                        combination = 0x15;
                    // Deliberately match only the low nibble on the second attempt.
                    if (bandWrites == 2)
                        combination = 0x12;
                    if (bandWrites == 3)
                        answer[0] = 3;
                }
                if (code == 0x0A02)
                    ++logout;
                if (code == 0x0D0C) {
                    if (motions.isEmpty() || p != motions.takeFirst())
                        qFatal("Incorrect PTZ action");
                    ++controls;
                }
                auto wire = encode(code, answer);
                if (code == 0x0B1E)
                    wire += encode(0x0C01, QByteArray(1, 0));
                peer->write(wire);
            }
        });
    });
    QObject::connect(&page, &DevicePage::readyForData, [&] { ++connected; });
    QObject::connect(&page, &DevicePage::sessionClosed, [&] { ++closed; });
    QObject::connect(&page, &DevicePage::alarm, [&] { ++alarms; });
    QObject::connect(&page, &DevicePage::activity, [&](const QString &s) {
        if (s.contains("读回一致"))
            ++confirmed;
    });
    QObject::connect(&page, &DevicePage::bandResult, [&](const QString &ip, int value, bool ok) {
        if (ok && ip != "127.0.0.1")
            qFatal("Wrong result address");
        bandResults.append(ok ? value : -value);
    });
    page.requestBand("127.0.0.1", 1);
    auto *tabs = page.findChild<QTabWidget *>();
    for (auto *edit : page.findChildren<QLineEdit *>()) {
        if (edit->placeholderText().contains("账号"))
            edit->setText("fixture");
        if (edit->placeholderText() == "密码")
            edit->setText(QUuid::createUuid().toString());
    }
    press("建立会话");
    auto *list = page.findChild<QListWidget *>();
    if (!waitFor([&] { return connected == 1 && list->item(4)->text().endsWith("✓"); }))
        return 3;
    tabs->setCurrentIndex(1);
    press("读取全部");
    if (!waitFor([&] { return list->item(list->count() - 1)->text().endsWith("✓"); }))
        return 4;
    for (int i = 0; i < list->count(); ++i) {
        if (!list->item(i)->text().endsWith("✓"))
            return 5;
        list->setCurrentRow(i);
    }
    list->setCurrentRow(4);
    QCoreApplication::processEvents();
    for (auto *spin : tabs->currentWidget()->findChildren<QSpinBox *>())
        if (spin->isEnabled() && spin->value() == 1)
            spin->setValue(3);
    QTimer::singleShot(50, &page, [] {
        if (auto *msg = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            msg->button(QMessageBox::Yes)->click();
    });
    press("确认修改…");
    if (!waitFor([&] { return confirmed == 1; }))
        return 6;
    if (!checkSettingEditors(page, tabs->currentWidget(), list, respond))
        return 17;
    page.requestBand("127.0.0.2", 1); // Wrong IP
    page.requestBand("127.0.0.1", 3); // Unsupported value
    page.requestBand("127.0.0.1", 1);
    page.requestBand("127.0.0.1", 2); // Busy
    if (!waitFor([&] { return bandResults.size() == 5; }))
        return 10;
    page.requestBand("127.0.0.1", 2);
    if (!waitFor([&] { return bandResults.size() == 6; }))
        return 11;
    page.requestBand("127.0.0.1", 2);
    if (!waitFor([&] { return bandResults.size() == 7; }))
        return 12;
    if (bandWrites != 3 || bandResults != QList<int>{-1, -1, -3, -2, 1, -2, -2})
        return 13;
    tabs->setCurrentIndex(2);
    press("读取串口 ID");
    if (!waitFor([&] { return reads == 32 && page.findChild<QPushButton *>("deviceMotion8")->isEnabled(); }))
        return 7;
    for (int d : {12, 8, 10, 4, 0, 2, 20, 16, 18, 32, 64, 256, 128}) {
        if (d == 32 || d == 64)
            motions << lensCommand(0, 0, d == 32 ? Lens::ZoomIn : Lens::ZoomOut) << lensCommand(0, 0, Lens::ZoomStop);
        else if (d == 256 || d == 128)
            motions << lensCommand(0, 0, d == 256 ? Lens::FocusIn : Lens::FocusOut) << lensCommand(0, 0, Lens::FocusStop);
        else {
            motions << pelco(0, d, initialHandSpeed);
            if (d)
                motions << pelco(0, 0, 0);
        }
        page.findChild<QPushButton *>("deviceMotion" + QString::number(d))->click();
    }
    if (!waitFor([&] { return controls == 25; }))
        return 7;
    tabs->setCurrentIndex(3);
    for (auto sample : {"0E05 示例", "0B1E 示例"}) {
        press(sample);
        press("解析");
        for (auto *box : tabs->currentWidget()->findChildren<QPlainTextEdit *>())
            if (box->toPlainText().isEmpty())
                return 14;
    }
    tabs->setCurrentIndex(0);
    press("清空日志");
    press("断开 / 取消");
    if (!waitFor([&] { return closed == 1; }))
        return 8;
    if (connected != 1 || writes != 1 || reads != 32 || logout != 1 || alarms != 4 || controls != 25)
        return 9;
    return 0;
}
