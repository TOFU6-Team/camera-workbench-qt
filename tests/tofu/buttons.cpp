// Standalone, temporary, offscreen 48M front-end exercise. Only connects to a local test server.
#include "../callback_guard.h"
#include "tofu/TofuPage.h"
#include "tofu/FirmwareReview.h"
#include "tofu/Stream.h"
#include "device/DeviceWire.h"
#include "device/DevicePage.h"
#include "desk/ConsoleStyle.h"
#include "desk/Language.h"
#include "desk/MonitorKeys.h"
#include "desk/Fleet.h"
#include <QNetworkProxy>
#include <QtWidgets>
#include <QTcpServer>
#include <QtEndian>

#define VERIFY(expr) do { if (!(expr)) { qCritical() << "FAIL line" << __LINE__ << #expr; return 1; } } while (0)
namespace {
void wait(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
template<class F> bool until(F done) {
    for (int i = 0; i < 250 && !done(); ++i)
        wait(10);
    return done();
}
bool cropAligned(const QLabel *crop, const QGraphicsView *view) {
    const auto area = view->viewport()->rect();
    const auto box = crop->geometry();
    if (!crop->isVisible() || !area.contains(box) || box.bottom() != area.bottom())
        return false;
#ifdef Q_OS_WIN
    return box.right() == area.right();
#else
    return box.left() == (area.width() - box.width()) / 2;
#endif
}
// A loopback peer may receive a heartbeat while returning a deliberately
// fragmented frame. Queue its replies on that socket until the frame is whole.
constexpr auto pendingPongs = "fixtureDeferredPongs";
bool beginSplit(QTcpSocket *socket, const QByteArray &prefix) {
    if (socket->property(pendingPongs).isValid())
        return false;
    socket->setProperty(pendingPongs, QByteArray());
    if (socket->write(prefix) != prefix.size())
        return false;
    socket->flush();
    return true;
}
bool endSplit(QTcpSocket *socket, const QByteArray &suffix) {
    const auto queued = socket->property(pendingPongs);
    if (!queued.isValid())
        return false;
    socket->setProperty(pendingPongs, QVariant());
    const auto bytes = suffix + queued.toByteArray();
    return socket->write(bytes) == bytes.size();
}
QByteArray picture(const QByteArray &jpg, int index) {
    QByteArray h(25, 0);
    h.replace(0, 3, QByteArray::fromHex("eb900d"));
    qToLittleEndian<quint64>(index, h.data() + 3);
    qToLittleEndian<quint32>(jpg.size(), h.data() + 11);
    qToLittleEndian<quint16>(1, h.data() + 15);
    qToLittleEndian<quint16>(jpg.size(), h.data() + 17);
    quint8 sum = 0;
    for (int i = 3; i < 13; ++i)
        sum += quint8(h[i]);
    return h + jpg + char(sum) + QByteArray::fromHex("eb900a");
}
QByteArray read(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}

#include "pairing.h"
#include "protocol_check.h"

int checkDirectionKeys() {
    QTcpServer server;
    VERIFY(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    QWidget monitor; // The monitor is hidden while the 48M control page is active.
    MonitorKeys keys(&monitor, &monitor, [] { return false; }, [] { return false; });
    keys.reload({});
    bool allowed = true;
    TofuPage page;
    page.setTransmissionPermission([&] { return allowed; });
    page.setMotionKeys(&keys);
    page.resize(1320, 800);
    page.show();
    auto *tabs = page.findChild<QTabWidget *>("tofuPages");
    auto *arm = page.findChild<QCheckBox *>("tofuArm");
    auto *speed = page.findChild<QSpinBox *>("tofuSpeed");
    auto *up = page.findChild<QPushButton *>("tofuMove8");
    auto *view = page.findChild<QGraphicsView *>();
    VERIFY(tabs && arm && speed && up && view && !arm->isChecked() && !keys.armed);
    auto focus = [&] {
        page.activateWindow();
        view->setFocus();
        return until([&] { return page.isActiveWindow() && view->hasFocus(); });
    };
    page.connectDevice(ip, server.serverPort());
    VERIFY(until([&] { return server.hasPendingConnections() && arm->isEnabled(); }));
    auto *peer = server.nextPendingConnection();
    QByteArray received;
    auto collect = [&] {
        received += peer->readAll();
        received.replace(tofu::request(17), QByteArray());
    };
    auto take = [&](const QByteArray &expected) {
        if (!until([&] { collect(); return received.size() >= expected.size(); }) || received != expected)
            return false;
        received.clear();
        return true;
    };
    auto quiet = [&] { wait(35); collect(); return received.isEmpty() && !up->isDown(); };
    auto key = [&](int code, QEvent::Type type = QEvent::KeyPress, bool repeat = false,
                   Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QKeyEvent event(type, code, mods, QString(), repeat);
        QApplication::sendEvent(view, &event);
    };
    auto motion = [](QString bytes) {
        return tofu::request(3, {{"ControlType", "SerialControl"}, {"SerialType", "PELCO_D"},
                                 {"SerialData", QJsonObject{{"Data", bytes}, {"Lens", 7}}}});
    };
    const auto stop = motion("FF010000000001");
    const auto north = motion("FF010008000D16");
    VERIFY(take(tofu::request(5) + tofu::request(12) + tofu::request(14)) && focus());
    speed->setValue(13);
    arm->click();
    auto mouse = [](QPushButton *button, QEvent::Type type) {
        const auto pos = button->rect().center();
        QMouseEvent event(type, pos, button->mapToGlobal(pos),
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(button, &event);
    };
    // A click may give a QPushButton keyboard focus even when hold keys
    // are disarmed. Send Space to the actual focus widget, not to the view.
    const QMap<QString, QByteArray> mouseMoves{{"tofuMove8", north}, {"tofuMove16", motion("FF010010000D1E")},
                                              {"tofuMove4", motion("FF0100040D0012")},
                                              {"tofuMove2", motion("FF0100020D0010")},
                                              {"tofuMoveStop", QByteArray()}};
    for (auto it = mouseMoves.cbegin(); it != mouseMoves.cend(); ++it) {
        auto *button = page.findChild<QPushButton *>(it.key());
        VERIFY(button && button->isEnabled() && !keys.armed && focus());
        // Offscreen sendEvent bypasses the platform's click-to-focus step.
        if (button->focusPolicy() & Qt::ClickFocus)
            button->setFocus(Qt::MouseFocusReason);
        mouse(button, QEvent::MouseButtonPress);
        mouse(button, QEvent::MouseButtonRelease);
        VERIFY(take(it.value() + stop));
        auto *focused = QApplication::focusWidget();
        VERIFY(focused);
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent space(type, Qt::Key_Space, Qt::NoModifier, " ");
            QApplication::sendEvent(focused, &space);
        }
        if (!quiet())
            qCritical() << "Unexpected 48M Space traffic after mouse click" << it.key() << received;
        VERIFY(received.isEmpty() && !button->isDown());
        VERIFY(button->focusPolicy() == Qt::NoFocus && !button->autoRepeat());
    }
    qInfo() << "PASS 48M mouse movement and stop only, no extra Space traffic while keys are disarmed";
    keys.armed = true;
    key(Qt::Key_W); // A data connection alone is insufficient.
    VERIFY(quiet());
    page.setBandSession(ip, true);
    mouse(up, QEvent::MouseButtonPress);
    VERIFY(up->isDown() && take(north));
    page.setBandSession(ip, false);
    VERIFY(!up->isDown() && take(stop));
    page.setBandSession(ip, true);
    mouse(up, QEvent::MouseMove);
    mouse(up, QEvent::MouseButtonRelease);
    VERIFY(quiet());
    mouse(up, QEvent::MouseButtonPress);
    mouse(up, QEvent::MouseButtonRelease);
    VERIFY(take(north + stop));
    qInfo() << "PASS 48M session loss stops a mouse hold and suppresses stale drag until a new press";
    keys.armed = false;
    key(Qt::Key_W);
    keys.armed = true;
    arm->click();
    key(Qt::Key_W);
    arm->click();
    allowed = false;
    key(Qt::Key_W);
    allowed = true;
    key(Qt::Key_W, QEvent::KeyPress, false, Qt::ControlModifier);
    key(Qt::Key_W, QEvent::KeyPress, true);
    key(Qt::Key_Q); // The monitor's lens shortcut must never move this PTZ.
    speed->setFocus();
    key(Qt::Key_W);
    VERIFY(quiet() && focus());
    const QList<QPair<int, QString>> directions{{Qt::Key_W, "FF010008000D16"}, {Qt::Key_S, "FF010010000D1E"},
                                                {Qt::Key_A, "FF0100040D0012"}, {Qt::Key_D, "FF0100020D0010"}};
    for (const auto &direction : directions) {
        key(direction.first);
        key(direction.first, QEvent::KeyRelease, true);
        key(direction.first, QEvent::KeyPress, true);
        key(direction.first, QEvent::KeyRelease);
        VERIFY(take(motion(direction.second) + stop));
    }
    auto begin = [&] {
        if (!focus())
            return false;
        key(Qt::Key_W);
        return up->isDown() && take(north);
    };
    auto stopped = [&] {
        if (!take(stop) || up->isDown())
            return false;
        key(Qt::Key_W, QEvent::KeyRelease);
        return quiet();
    };
    VERIFY(begin());
    key(Qt::Key_A);
    VERIFY(stopped());
    VERIFY(begin());
    speed->setFocus();
    VERIFY(stopped());
    VERIFY(begin());
    tabs->setCurrentIndex(1);
    VERIFY(stopped());
    key(Qt::Key_W);
    VERIFY(quiet());
    tabs->setCurrentIndex(0);
    VERIFY(begin());
    QDialog dialog(&page);
    dialog.setModal(true);
    dialog.show();
    VERIFY(stopped());
    key(Qt::Key_W);
    VERIFY(quiet());
    dialog.close();
    VERIFY(begin());
    QEvent away(QEvent::WindowDeactivate);
    QApplication::sendEvent(&page, &away);
    VERIFY(stopped());
    VERIFY(begin());
    up->setEnabled(false);
    VERIFY(stopped());
    key(Qt::Key_W);
    VERIFY(quiet());
    up->setEnabled(true);
    VERIFY(begin());
    allowed = false;
    VERIFY(stopped());
    allowed = true;
    VERIFY(begin());
    keys.armed = false;
    VERIFY(stopped());
    keys.armed = true;
    VERIFY(begin());
    page.setBandSession(ip, false);
    VERIFY(stopped());
    page.setBandSession(ip, true);
    VERIFY(begin());
    arm->click();
    VERIFY(stopped());
    arm->click();
    VERIFY(begin());
    VERIFY(stopped()); // No release event until the existing two-second limit fires.
    QSettings settings;
    const QString action = "desktop/monitorKey/top";
    settings.setValue(action, "Y");
    keys.reload({});
    key(Qt::Key_W);
    VERIFY(quiet() && focus());
    key(Qt::Key_Y);
    key(Qt::Key_Y, QEvent::KeyRelease);
    VERIFY(take(north + stop));
    settings.setValue(action, "");
    keys.reload({});
    key(0);
    key(Qt::Key_W);
    key(Qt::Key_Y);
    VERIFY(quiet());
    settings.setValue(action, "F9");
    QShortcut navigation(QKeySequence(Qt::Key_F9), &monitor);
    keys.reload({&navigation});
    key(Qt::Key_F9);
    VERIFY(quiet());
    settings.remove(action);
    page.stopAll();
    qInfo() << "PASS 48M shared direction bindings, authorization, cancellation and two-second stop";
    return 0;
}

int checkAlarmImages(const QByteArray &jpg) {
    QTcpServer server;
    VERIFY(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    const int port = server.serverPort();
    const auto subscribe = QByteArray::fromHex("ec910900000028") +
                           R"({"ControlType":"ImageUpload","Upload":1})";
    const auto reads = tofu::request(5) + tofu::request(12) + tofu::request(14);
    QByteArray header = QByteArray::fromHex("eb920400000000");
    qToBigEndian<quint32>(jpg.size(), header.data() + 3);
    quint8 checksum = 0;
    for (auto c : header)
        checksum += quint8(c);
    // Deliberately non-zero extension bytes are opaque, never a frame ID or part of the sum.
    const auto image = header + QByteArray::fromHex("123456789abcdef0") + jpg + char(checksum) +
                       QByteArray::fromHex("fb92");
    TofuPage service;
    auto *timer = service.findChild<QTimer *>("tofuAlarmSubscription");
    auto *times = service.findChild<QTableWidget *>("tofuTimes");
    VERIFY(timer && timer->interval() == 100 && timer->isSingleShot() && times);
    service.setAutoReconnect(false);
    int events = 0;
    bool matched = true;
    QObject::connect(&service, &TofuPage::alarmImage, &service,
                     [&](const QString &peerIp, int dataPort, const QByteArray &bytes) {
                         matched &= peerIp == ip && dataPort == port && bytes == jpg;
                         ++events;
                     });
    auto take = [](QTcpSocket *peer, const QByteArray &expected) {
        return until([&] { return peer->bytesAvailable() >= expected.size(); }) &&
               peer->readAll() == expected;
    };
    service.setAlarmUpload(true);
    VERIFY(!timer->isActive() && !server.hasPendingConnections());
    // The client and server socket notifications may be delivered in either
    // order. Observe arming synchronously in the client's connected callback.
    // A poll after accept can easily miss the entire 100 ms timer on a busy host.
    int alarmsArmed = 0, expirations = 0;
    bool cancelOnConnect = false, cancelled = false, duplicateIgnored = false;
    QObject observer;
    QObject::connect(timer, &QTimer::timeout, &observer, [&] { ++expirations; });
    QObject::connect(&service, &TofuPage::dataStatus, &observer,
                     [&](const QString &host, int remotePort, const QString &) {
        if (host != ip || remotePort != port || !timer->isActive())
            return;
        ++alarmsArmed;
        if (cancelOnConnect) {
            service.stopAll();
            cancelled = !timer->isActive();
        } else if (alarmsArmed == 1) {
            const int id = timer->timerId();
            service.setAlarmUpload(true);
            duplicateIgnored = timer->isActive() && timer->timerId() == id;
        }
    }, Qt::DirectConnection);
    service.connectDevice(ip, port);
    VERIFY(until([&] { return server.hasPendingConnections() && alarmsArmed == 1; }));
    auto *peer = server.nextPendingConnection();
    VERIFY(duplicateIgnored && (expirations || !peer->bytesAvailable()));
    VERIFY(take(peer, subscribe + reads) && !timer->isActive() && expirations == 1);
    peer->write(picture(jpg, 500) + image.chopped(1));
    VERIFY(until([&] { return times->rowCount() == 1; }) && !events);
    peer->write(image.right(1) + tofu::request(17) + image);
    VERIFY(until([&] { return times->rowCount() == 3; }) && events == 2 && matched);
    service.setAlarmUpload(false);
    peer->write(image);
    VERIFY(until([&] { return times->rowCount() == 4; }) && events == 2);
    service.setAlarmUpload(true);
    VERIFY(timer->isActive());
    service.setAlarmUpload(false);
    wait(160);
    VERIFY(!timer->isActive() && !peer->bytesAvailable());
    service.setAlarmUpload(true);
    VERIFY(take(peer, subscribe));
    service.setAlarmUpload(true);
    wait(150);
    VERIFY(!peer->bytesAvailable());
    auto corrupt = image;
    corrupt[corrupt.size() - 3] ^= 1;
    peer->write(corrupt);
    VERIFY(until([&] { return peer->state() == QAbstractSocket::UnconnectedState; }) && events == 2);
    cancelOnConnect = true;
    const int beforeCancel = expirations;
    service.connectDevice(ip, port);
    // Deliberately do not sample the timer until after its full interval.
    wait(180);
    VERIFY(until([&] { return server.hasPendingConnections() && cancelled; }));
    peer = server.nextPendingConnection();
    VERIFY(alarmsArmed == 2 && !timer->isActive());
    VERIFY(until([&] { return peer->state() == QAbstractSocket::UnconnectedState; }));
    VERIFY(expirations == beforeCancel && !peer->bytesAvailable());
    cancelOnConnect = false;
    service.connectDevice(ip, port);
    VERIFY(until([&] { return server.hasPendingConnections(); }));
    peer = server.nextPendingConnection();
    VERIFY(take(peer, subscribe + reads) && alarmsArmed == 3 && expirations == beforeCancel + 1);
    const auto stop = tofu::request(9, {{"ControlType", "ImageUpload"}, {"Upload", 0}});
    VERIFY(service.send8089(9, {{"ControlType", "ImageUpload"}, {"Upload", 0}}) && take(peer, stop));
    peer->write(image);
    VERIFY(until([&] { return times->rowCount() == 1; }) && events == 2);
    service.stopAll();
    qInfo() << "PASS automatic 100ms ImageUpload, EB9204 split, coalesced, checksum, mute and reconnect";
    return 0;
}

// Select an item at its painted position, only in the popup currently on screen.
bool chooseItem(QMenu *popup, const QString &id) {
    if (popup != QApplication::activePopupWidget() || !popup->isVisible()) {
        qWarning() << "Unexpected popup" << QApplication::activePopupWidget() << popup;
        return false;
    }
    for (auto *action : popup->actions()) {
        if (action->objectName() != id || !action->isEnabled() || !action->isVisible())
            continue;
        const auto position = popup->actionGeometry(action).center();
        if (!popup->rect().contains(position) || popup->actionAt(position) != action) {
            qWarning() << "Unexpected menu geometry" << position << popup->rect();
            return false;
        }
        qInfo() << "Menu" << action->text() << id;
        bool triggered = false;
        QObject scope;
        QObject::connect(action, &QAction::triggered, &scope, [&] { triggered = true; });
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, position, popup->mapToGlobal(position), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                              Qt::NoModifier);
            QApplication::sendEvent(popup, &event);
        }
        return triggered && !popup->isVisible();
    }
    return false;
}

bool chooseMenu(TofuPage &page, const QString &buttonId, const QString &itemId) {
    auto *button = page.findChild<QToolButton *>(buttonId);
    if (!button || !button->isVisible() || !button->isEnabled() || !button->menu() ||
        button->popupMode() != QToolButton::InstantPopup)
        return false;
    bool chosen = false;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, [&] {
        chosen = chooseItem(button->menu(), itemId);
        if (!chosen)
            button->menu()->close();
    });
    timer.start(5);
    button->click();
    // Qt can display the popup asynchronously, depending on the platform.
    return until([&] { return !timer.isActive(); }) && chosen;
}

bool doubleClickValue(QTableWidget *table, int row) {
    if (!table || !table->isVisible() || table->isRowHidden(row))
        return false;
    auto *item = table->item(row, 1);
    if (!item)
        return false;
    table->scrollToItem(item, QAbstractItemView::PositionAtCenter);
    auto *view = table->viewport();
    const auto pos = table->visualItemRect(item).intersected(view->rect()).center();
    if (table->itemAt(pos) != item)
        return false;
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick,
                      QEvent::MouseButtonRelease}) {
        QMouseEvent event(type, pos, view->mapToGlobal(pos), Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(view, &event);
    }
    return true;
}
}

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir dir;
    VERIFY(dir.isValid());
    app.setOrganizationName("Tests");
    app.setApplicationName("TofuFront");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QStandardPaths::setTestModeEnabled(true);
    console::theme();
    // No network or file operation. Use documentation addresses to simulate
    // a multi-homed host independently of the test machine's adapters.
    for (int count : {0, 1, 2}) {
        const QStringList candidates{"192.0.2.10", "198.51.100.20"};
        QComboBox addresses;
        QCheckBox consent;
        QPushButton next;
        tofu::bindFirmwareInterfaces(&addresses, candidates.mid(0, count), &consent, &next);
        VERIFY(addresses.currentIndex() == (count == 1 ? 0 : -1) && !next.isEnabled());
        consent.click();
        VERIFY(next.isEnabled() == (count == 1));
        if (count == 2) {
            VERIFY(!addresses.placeholderText().isEmpty());
            addresses.setCurrentIndex(1);
            VERIFY(addresses.currentText() == candidates.last() && next.isEnabled());
            consent.click();
            VERIFY(!next.isEnabled());
            addresses.setCurrentIndex(0);
            VERIFY(!next.isEnabled());
            consent.click();
            VERIFY(next.isEnabled() && addresses.currentText() == candidates.first());
            addresses.setCurrentIndex(-1);
            VERIFY(!next.isEnabled());
        }
    }
    qInfo() << "PASS firmware interface review: zero, single, multiple, selection and consent";
    if (app.arguments().contains("--check-tvms-txt")) {
        VERIFY(app.arguments().size() == 4 && app.arguments().at(1) == "--check-tvms-txt");
        return checkTvmsTxt(app.arguments().at(2), app.arguments().at(3));
    }
    if (app.arguments().contains("--alarm-images")) {
        QImage source(160, 120, QImage::Format_RGB32);
        source.fill(Qt::darkBlue);
        QByteArray jpg;
        QBuffer buffer(&jpg);
        VERIFY(buffer.open(QIODevice::WriteOnly) && source.save(&buffer, "JPEG") && jpg.size() <= 4096);
        return checkAlarmImages(jpg);
    }
    VERIFY(checkDirectionKeys() == 0);
    VERIFY(checkPairedEntry() == 0);
    VERIFY(checkTransmission() == 0);
    TofuPage page;
    page.resize(1320, 800);
    page.show();
    wait(30);
    auto click = [&](const QString &text) {
        for (auto *b : page.findChildren<QAbstractButton *>())
            if (b->text() == text && b->isVisible() && b->isEnabled()) {
                qInfo() << "Click" << text;
                b->click();
                return true;
            }
        return false;
    };
    auto fileMenu = [&](const QString &item) { return chooseMenu(page, "tofuFileMenu", item); };
    auto disabledTool = [&](const QString &name) {
        for (auto *b : page.findChildren<QPushButton *>())
            if (b->text() == name && b->isVisible())
                return !b->isEnabled();
        return false;
    };
    for (const auto *name : {"保存本帧", "上一帧", "下一帧", "−", "适配", "+"})
        VERIFY(disabledTool(name));
    auto uploadMenu = [&](int option) {
        return chooseMenu(page, "tofuUploadMenu", option ? "tofuUploadStart" : "tofuUploadStop");
    };
    int dialogs = 0;
    auto confirm = [&](bool yes) {
        QTimer::singleShot(20, &page, [&, yes] {
            if (auto *box = qobject_cast<QMessageBox *>(app.activeModalWidget())) {
                ++dialogs;
                box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
    };
    auto file = [&](QString path) {
        QTimer::singleShot(50, &page, [path] {
            auto *d = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            if (d->fileMode() == QFileDialog::Directory)
                d->setDirectory(path);
            else {
                d->setDirectory(QFileInfo(path).absolutePath());
                d->selectFile(path);
            }
            if (auto *edit = d->findChild<QLineEdit *>("fileNameEdit"))
                edit->setText(d->fileMode() == QFileDialog::Directory ? QString() : path);
            QMetaObject::invokeMethod(d, "accept", Qt::DirectConnection);
            if (d->isVisible())
                d->reject();
        });
    };
    auto *tabs = page.findChild<QTabWidget *>("tofuPages");
    auto *view = page.findChild<QGraphicsView *>();
    auto *guide = page.findChild<QTableWidget *>("tofuGuidance");
    auto *times = page.findChild<QTableWidget *>("tofuTimes");
    auto *speed = page.findChild<QSpinBox *>("tofuSpeed");
    VERIFY(tabs && view && guide && times && speed && !tabs->isTabVisible(3));
#ifdef Q_OS_WIN
    {
        auto *ptz = page.findChild<QComboBox *>("tofuPtzProtocol");
        auto *mode48 = page.findChild<QComboBox *>("tofuMode");
        auto *slider = page.findChild<QSlider *>("tofuSpeedSlider");
        auto *osd = page.findChild<QCheckBox *>("tofuCrosshair");
        auto *save = page.findChild<QCheckBox *>("tofuAutoSave");
        auto *upload = page.findChild<QCheckBox *>("tofuUploadChoice");
        auto *draw = page.findChild<QPushButton *>("tofuMaskDraw");
        auto *hide = page.findChild<QPushButton *>("tofuMaskHide");
        auto *fields = page.findChild<QTableWidget *>("tofuSettings");
        VERIFY(ptz && mode48 && slider && osd && save && upload && draw && hide && fields);
        VERIFY(!page.hasPreview() && !page.connectedPort() && mode48->currentIndex() == -1);
        VERIFY(mode48->itemText(0) == "关闭" && mode48->itemText(1) == "识别");
        VERIFY(ptz->currentText() == "Pelco-D" && ptz->itemText(1) == "LPP" &&
               !(ptz->model()->flags(ptz->model()->index(1, 0)) & Qt::ItemIsEnabled));
        VERIFY(speed->value() == 13 && slider->value() == 13 && slider->minimum() == 0 && slider->maximum() == 63);
        osd->click();
        VERIFY(!osd->isChecked());
        osd->click();
        bool blankMenu = false;
        QObject guard;
        QTimer::singleShot(40, &guard, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                blankMenu = menu->actions().size() == 4;
                for (auto *action : menu->actions())
                    blankMenu &= !action->isEnabled();
                menu->close();
            }
        });
        const QPoint center48 = view->viewport()->rect().center();
        QContextMenuEvent ctx(QContextMenuEvent::Mouse, center48, view->viewport()->mapToGlobal(center48));
        QApplication::sendEvent(view->viewport(), &ctx);
        VERIFY(blankMenu && !page.connectedPort());
        slider->setValue(18);
        VERIFY(speed->value() == 18);
        speed->setValue(13);
        VERIFY(slider->value() == 13 && osd->isChecked() && upload->isChecked() && !save->isChecked());
        upload->click(); // No connection, so the request cannot be submitted.
        VERIFY(upload->isChecked() && !page.connectedPort());
        const QStringList references{"0.8", "12", "0.0", "0"};
        for (int i = 0; i < references.size(); ++i)
            VERIFY(fields->item(i, 1)->text() == "参考 " + references[i]);
        VERIFY(fields->isVisible() && guide->isVisible() && guide->rowCount() == 0);
        draw->click();
        hide->click();
        VERIFY(draw->text() == "结束绘制区域" && hide->text() == "显示区域");
        draw->click();
        hide->click();
        VERIFY(draw->text() == "开始绘制区域" && hide->text() == "隐藏区域");
        VERIFY(tabs->currentIndex() == 0 && tabs->isTabVisible(0) && tabs->isTabVisible(1));
        for (int index : {2, 4, 5}) {
            VERIFY(!tabs->isTabVisible(index));
            VERIFY(chooseMenu(page, "tofuMore", "tofuMore" + QString::number(index)));
            VERIFY(tabs->currentIndex() == index && tabs->isTabVisible(index) && tabs->widget(index)->isVisible());
            tabs->setCurrentIndex(0);
            VERIFY(!tabs->isTabVisible(index));
            tabs->setCurrentIndex(index);
            VERIFY(tabs->currentIndex() == index && tabs->isTabVisible(index) && tabs->widget(index)->isVisible());
            tabs->setCurrentIndex(0);
        }
        qInfo() << "PASS Windows 48M offline defaults, draw/show, reference optics and extra pages";
    }
#endif
    auto *address = page.findChild<QLineEdit *>("tofuHost");
    VERIFY(address && address->isVisible());
    auto editAddress = [&](const QString &value) {
        address->setFocus();
        address->selectAll();
        if (value.isEmpty())
            address->backspace();
        else
            address->insert(value);
        QKeyEvent submit(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(address, &submit);
    };
    editAddress("127.000.000.001");
    VERIFY(page.currentHost() == "127.0.0.1" && QSettings().value("tofu/serverIp") == "127.0.0.1");
    editAddress("127.0.0.999");
    VERIFY(QSettings().value("tofu/serverIp") == "127.0.0.1");
    page.setHost("127.0.0.2");
    VERIFY(QSettings().value("tofu/serverIp") == "127.0.0.1");
    editAddress({});
    VERIFY(!QSettings().contains("tofu/serverIp"));
    editAddress("127.0.0.1");
    VERIFY(fileMenu("tofuDemo") && until([&]{return page.hasPreview();}));
    VERIFY(disabledTool("上一帧") && !disabledTool("下一帧") && !disabledTool("保存本帧"));
    auto origin = [&] { QString text; page.previewFrame(&text); return text; };
    auto *crop = page.findChild<QLabel *>("tofuPressImage");
    auto *expiry = page.findChild<QTimer *>("tofuPressExpiry");
    VERIFY(crop && !crop->isVisible() && expiry && expiry->interval() == 10000);
    auto pointEvent = [&](QEvent::Type type, QPointF pixel) {
        const auto pos = view->mapFromScene(pixel);
        QMouseEvent event(type, pos, view->viewport()->mapToGlobal(pos),
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &event);
    };
    pointEvent(QEvent::MouseButtonPress, {720, 405});
    VERIFY(!crop->isVisible() && until([&] { return crop->isVisible(); }));
    pointEvent(QEvent::MouseButtonRelease, {720, 405});
    VERIFY(crop->pixmap().size() == QSize(512, 512) && crop->height() <= 260 && cropAligned(crop, view) &&
           crop->pixmap().toImage().pixelColor(256, 256) == page.previewFrame().pixelColor(720, 405));
    const auto originalPage = page.size();
    const auto originalViewport = view->viewport()->size();
    page.resize(1040, 640);
    VERIFY(until([&] { return view->viewport()->size() != originalViewport && cropAligned(crop, view); }));
    page.resize(originalPage);
    VERIFY(until([&] { return view->viewport()->size() == originalViewport && cropAligned(crop, view); }));
    expiry->start(25);
    VERIFY(until([&] { return !crop->isVisible(); }));
    expiry->setInterval(10000);
    pointEvent(QEvent::MouseButtonPress, {720, 405});
    pointEvent(QEvent::MouseButtonRelease, {720, 405});
    pointEvent(QEvent::MouseButtonDblClick, {720, 405});
    pointEvent(QEvent::MouseButtonRelease, {720, 405});
    wait(350);
    VERIFY(!crop->isVisible() && !expiry->isActive());
    pointEvent(QEvent::MouseButtonPress, {720, 405});
    pointEvent(QEvent::MouseMove, {620, 405});
    pointEvent(QEvent::MouseButtonRelease, {620, 405});
    wait(350);
    VERIFY(!crop->isVisible() && !expiry->isActive() && click("适配"));
    pointEvent(QEvent::MouseButtonPress, {5, 5});
    pointEvent(QEvent::MouseButtonRelease, {5, 5});
    VERIFY(until([&] { return crop->isVisible(); }) &&
           crop->pixmap().toImage().pixelColor(12, 12) == page.previewFrame().pixelColor(12, 12));
    VERIFY(click("下一帧") && until([&]{return origin().startsWith("102");}));
    VERIFY(!crop->isVisible() && !expiry->isActive());
    VERIFY(click("上一帧") && until([&]{return origin().startsWith("101");}));
    auto ratio = view->transform().m11();
    VERIFY(click("+") && view->transform().m11() > ratio && click("−") && click("适配"));
    for (const auto *s : {"目标框", "轨迹", "十字线"})
        VERIFY(click(s) && click(s));
    VERIFY(click("开始绘制区域") && click("结束绘制区域") && click("取消绘制"));
    VERIFY(click("隐藏区域") && click("显示区域") && click("隐藏区域"));
    auto *fence = page.findChild<QGroupBox *>("tofuFence");
    auto *toggleFence = page.findChild<QPushButton *>("tofuFenceToggle");
    auto *drawFence = page.findChild<QPushButton *>("tofuFenceDraw");
    auto *clearFence = page.findChild<QPushButton *>("tofuFenceClear");
    auto *vertices = page.findChild<QLabel *>("tofuFenceCount");
    auto *fenceHint = page.findChild<QLabel *>("tofuFenceHint");
    auto *writeMask = [&]() -> QPushButton * {
        for (auto *b : page.findChildren<QPushButton *>())
            if (b->text() == "写入区域")
                return b;
        return nullptr;
    }();
    VERIFY(fence && toggleFence && drawFence && clearFence && vertices && fenceHint && writeMask);
    VERIFY(!toggleFence->isChecked() && !fence->isVisible() && !clearFence->isEnabled());
    VERIFY(click("检测区") && fence->isVisible() && fence->title().contains("仅本机"));
    wait(40);
    auto twice = [&](const QPointF &p) {
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick,
                          QEvent::MouseButtonRelease})
            pointEvent(type, p);
    };
    auto paintedAt = [&](const QPointF &p, auto matches) {
        const auto snapshot = view->viewport()->grab().toImage();
        const auto pos = view->mapFromScene(p) * snapshot.devicePixelRatio();
        for (int dx = -3; dx <= 3; ++dx)
            for (int dy = -3; dy <= 3; ++dy) {
                const QPoint at = pos + QPoint(dx, dy);
                if (snapshot.rect().contains(at) && matches(snapshot.pixelColor(at)))
                    return true;
            }
        return false;
    };
    auto redAt = [&](const QPointF &p) {
        return paintedAt(p, [](const QColor &c) { return c.red() > 216 && c.green() < 23 && c.blue() < 23; });
    };
    auto *pixels = page.findChild<QLabel *>("tofuFencePixels");
    auto *delay = page.findChild<QTimer *>("tofuVertexDelay");
    VERIFY(pixels && delay && delay->isSingleShot() && delay->interval() == 300);
    auto single = [&](const QPointF &p) {
        pointEvent(QEvent::MouseButtonPress, p);
        pointEvent(QEvent::MouseButtonRelease, p);
    };
    auto vertex = [&](int index, const QPointF &p) {
        const auto scene = view->mapToScene(view->mapFromScene(p));
        return QString("%1\u00a0(%2,\u00a0%3)").arg(index).arg(int(scene.x())).arg(int(scene.y()));
    };
    auto capture = [&](const QString &name) {
        const auto path = qEnvironmentVariable("TOFU6_FENCE_CAPTURE");
        if (path.isEmpty())
            return true;
        return QDir().mkpath(path) && page.grab().save(QDir(path).filePath(name + ".png"));
    };
    VERIFY(click("开始绘制围栏") && !writeMask->isEnabled() && clearFence->isEnabled());
    const QPointF first(100, 650), second(500, 150), third(850, 120);
    single(first);
    VERIFY(!delay->isActive() && vertices->text() == "0 / 6" && !redAt(first));
    twice(second);
    VERIFY(!delay->isActive() && vertices->text() == "0 / 6" && !redAt(second) &&
           fenceHint->text().contains("单击加入顶点"));
    single(first);
    VERIFY(delay->isActive() && !redAt(first) && until([&] { return !delay->isActive(); }));
    pointEvent(QEvent::MouseMove, second);
    VERIFY(vertices->text() == "1 / 6" && redAt(first) && redAt(second) && redAt((first + second) * .5) &&
           pixels->text().contains(vertex(1, first)));
    twice(second);
    VERIFY(!delay->isActive() && vertices->text() == "0 / 6" && !redAt(first) &&
           fenceHint->text().contains("不足 3 点") && !pixels->isVisible());
    VERIFY(click("结束绘制围栏") && drawFence->text() == "开始绘制围栏" && writeMask->isEnabled());
    VERIFY(click("开始绘制围栏"));
    twice(first);
    single({-10, -10});
    VERIFY(!delay->isActive() && vertices->text() == "0 / 6");
    for (const auto p : {first, second, third, QPointF(1260, 320), QPointF(1120, 640), QPointF(820, 710)})
        single(p);
    VERIFY(until([&] { return vertices->text() == "6 / 6"; }) && fenceHint->text().contains("移除最早的点") &&
           redAt(first));
    const QPointF last(500, 590);
    twice(last);
    VERIFY(!delay->isActive() && vertices->text() == "6 / 6" && !redAt(first) && redAt(second) &&
           pixels->isVisible() && pixels->text().contains(vertex(1, second)) &&
           pixels->text().contains(vertex(6, last)) && !writeMask->isEnabled());
    VERIFY(fenceHint->text().contains("仅本机预览") && capture("fence-local"));
    twice(third);
    VERIFY(vertices->text() == "0 / 6" && !redAt(second));
    single(first);
    VERIFY(delay->isActive() && click("清除本机草稿") && !delay->isActive() && writeMask->isEnabled());
    VERIFY(vertices->text() == "0 / 6" && !clearFence->isEnabled());
    VERIFY(click("开始绘制区域") && click("开始绘制围栏") && !click("结束绘制区域"));
    twice(first);
    single(first);
    VERIFY(delay->isActive() && click("开始绘制区域") && !delay->isActive() && !redAt(first));
    VERIFY(click("取消绘制") && click("开始绘制围栏") && click("+"));
    const QPointF nearCenter(680, 410);
    twice(nearCenter);
    single(nearCenter);
    single({830, 440});
    twice({725, 490});
    VERIFY(pixels->text().contains(vertex(1, nearCenter)) && vertices->text() == "3 / 6");
    VERIFY(click("适配") && redAt(nearCenter) && click("下一帧") &&
           until([&] { return origin().startsWith("102"); }));
    VERIFY(vertices->text() == "0 / 6" && !clearFence->isEnabled() && !redAt(nearCenter));
    VERIFY(click("上一帧") && until([&] { return origin().startsWith("101"); }) && click("检测区"));
    VERIFY(!fence->isVisible() && !crop->isVisible());
    speed->setValue(21);
    const auto png = dir.filePath("overlay.png");
    file(png);
    VERIFY(fileMenu("tofuFilePng") && !QImage(png).isNull());
    auto raw = dir.filePath("raw");
    VERIFY(QDir().mkpath(raw));
    file(raw);
    VERIFY(click("保存本帧"));
    VERIFY(QDir(raw).entryList({"*.jpg"}).size() == 1 && QDir(raw).entryList({"*.txt"}).size() == 1);
#ifdef Q_OS_WIN
    {
        auto *format = page.findChild<QAction *>("tofuTvmsTxt");
        VERIFY(format && !format->isChecked() && format->text().contains("不含类别"));
        const auto first = tofu::openFolder(raw);
        VERIFY(first.size() == 1 && first.first().id == "101" && first.first().targets.size() == 2 &&
               first.first().targets[0].label == 7 && first.first().targets[1].label == 23);
        const auto originalBytes = read(first.first().path);
        VERIFY(!originalBytes.isEmpty() && fileMenu("tofuTvmsTxt") && format->isChecked());
        const auto folder = dir.filePath("原厂 TXT");
        VERIFY(QDir().mkpath(folder));
        for (int i = 0; i < 2; ++i) {
            file(folder);
            VERIFY(click("保存本帧"));
        }
        const QByteArray expected = "index=0  _left=155 _top=170 _right=339 _bottom=333  \n"
                                    "index=1  _left=805 _top=409 _right=989 _bottom=572  \n";
        const auto saved = tofu::openFolder(folder);
        VERIFY(saved.size() == 2 && QDir(folder).entryList({"*.txt"}).size() == 2);
        for (const auto &frame : saved) {
            VERIFY(frame.hasInfo && frame.targets.size() == 2 && frame.note.isEmpty());
            VERIFY(read(frame.path) == originalBytes && read(frame.path.chopped(4) + ".txt") == expected);
            for (int i = 0; i < 2; ++i)
                VERIFY(frame.targets[i].label == -1 && frame.targets[i].bounds == first.first().targets[i].bounds);
        }
        // The third demo frame carries a valid report with no detections.
        VERIFY(click("下一帧") && until([&] { return origin().startsWith("102"); }));
        VERIFY(click("下一帧") && until([&] { return origin().startsWith("103"); }));
        const auto empty = dir.filePath("zero detections");
        VERIFY(QDir().mkpath(empty));
        file(empty);
        VERIFY(click("保存本帧") && QDir(empty).entryList({"103_*.jpg"}).size() == 1 &&
               QDir(empty).entryList({"*.txt"}).isEmpty());
        VERIFY(fileMenu("tofuTvmsTxt") && !format->isChecked());
        file(empty);
        VERIFY(click("保存本帧") && QDir(empty).entryList({"103_*.jpg"}).size() == 2);
        const auto labels = QDir(empty).entryInfoList({"103_*.txt"}, QDir::Files);
        VERIFY(labels.size() == 1 && labels.first().size() == 0);
        VERIFY(click("上一帧") && until([&] { return origin().startsWith("102"); }));
        VERIFY(click("上一帧") && until([&] { return origin().startsWith("101"); }));
        qInfo() << "PASS Windows manual zero detections, TVMS JPEG only and default empty TXT";
        qInfo() << "PASS Windows TVMS TXT manual menu, two boxes, repeat save and class-free readback";
    }
#endif
    tabs->setCurrentIndex(2);
    auto *filter = tabs->currentWidget()->findChild<QComboBox *>();
    VERIFY(filter && filter->findData(7) > 0);
    filter->setCurrentIndex(filter->findData(7));
    auto cat = dir.filePath("cat.csv"), all = dir.filePath("all.csv");
    file(cat);
    VERIFY(click("导出筛选结果 CSV…"));
    file(all);
    VERIFY(click("导出全部 CSV…"));
    VERIFY(read(cat).contains(",7,") && !read(cat).contains(",23,") && read(all).contains(",23,"));
    file(raw);
    VERIFY(click("打开图像目录…") && until([&]{return origin().endsWith("本地回放");}));
    VERIFY(disabledTool("上一帧") && disabledTool("下一帧") && !disabledTool("保存本帧"));
    VERIFY(fileMenu("tofuDemo") && until([&] { return origin().endsWith("合成演示"); }));
    file(raw);
    VERIFY(fileMenu("tofuFileOpen") && until([&] { return origin().endsWith("本地回放"); }));
    tabs->setCurrentIndex(1);
    bool details = false;
    QObject::connect(&page, &TofuPage::deviceDetailsRequested, &page, [&]{details = true;});
    VERIFY(click("打开设备参数…") && details);
    tabs->setCurrentIndex(0);
    QTcpServer server;
    VERIFY(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    page.setHost(ip);
    page.setPort(server.serverPort());
    VERIFY(click("自动重连") && click("连接") && until([&]{return server.hasPendingConnections();}));
    // Run the independent control and data keepalives just like the simulated
    // device. A slower UI run can span both timers during the maintenance test.
    auto acknowledgePulse = [](QTcpSocket *peer, const QByteArray &pulse, const QByteArray &reply) {
        while (peer->bytesAvailable() >= pulse.size() && peer->peek(pulse.size()) == pulse) {
            peer->read(pulse.size());
            const auto queue = peer->property(pendingPongs);
            if (queue.isValid())
                peer->setProperty(pendingPongs, queue.toByteArray() + reply);
            else
                peer->write(reply);
            qInfo() << "Loopback heartbeat" << pulse.toHex();
        }
    };
    auto controlPulse = [=](QTcpSocket *peer) {
        acknowledgePulse(peer, CameraWire::encode(0x0A03, QByteArray::fromHex("000f")),
                         CameraWire::encode(0x0A03, QByteArray(1, 0)));
    };
    auto dataPulse = [=](QTcpSocket *peer) {
        acknowledgePulse(peer, tofu::request(17), tofu::request(18));
    };
    // A 48M write and its delayed readback are separate frames. An idle
    // heartbeat may arrive between them, even in a single TCP read.
    auto takeData = [&](QTcpSocket *peer, const QByteArray &expected) {
        qsizetype pos = 0;
        while (pos < expected.size()) {
            if (expected.size() - pos < 7 || expected.mid(pos, 2) != QByteArray::fromHex("ec91"))
                return false;
            const auto length = qFromBigEndian<quint32>(expected.constData() + pos + 3);
            if (length > quint32(expected.size() - pos - 7))
                return false;
            const auto frame = expected.mid(pos, 7 + length);
            if (!until([&] {
                    dataPulse(peer);
                    return peer->bytesAvailable() >= frame.size();
                }) || peer->read(frame.size()) != frame)
                return false;
            pos += frame.size();
        }
        dataPulse(peer);
        return true;
    };

    // Every write schedules its own readback after 450 ms. A slow sequence
    // of dialogs can interleave replies with later writes. Require exact
    // frames in write order and one query per preceding write.
    auto takeWrites = [&](QTcpSocket *socket, const QList<QByteArray> &writes, const QByteArray &query) {
        int sent = 0, queries = 0;
        while (sent < writes.size() || queries < writes.size()) {
            if (!until([&] {
                    dataPulse(socket);
                    return socket->bytesAvailable() >= 7;
                })) {
                qWarning() << "Missing write or query after" << sent << "writes and" << queries << "queries";
                return false;
            }
            if (socket->peek(query.size()) == query) {
                if (queries >= sent)
                    return false;
                socket->read(query.size());
                ++queries;
            } else {
                if (sent >= writes.size() || !takeData(socket, writes.at(sent))) {
                    qWarning() << "Unexpected 48M write" << sent << "after" << queries << "queries";
                    return false;
                }
                ++sent;
            }
        }
        dataPulse(socket);
        return !socket->bytesAvailable();
    };
    auto *peer = server.nextPendingConnection();
    QObject::connect(peer, &QTcpSocket::readyRead, peer, [dataPulse, peer] { dataPulse(peer); });
    const auto reads = tofu::request(5) + tofu::request(12) + tofu::request(14);
    VERIFY(takeData(peer, reads) && !peer->bytesAvailable());
    VERIFY(click("读取参数") && takeData(peer, reads) && !peer->bytesAvailable());
    QImage source(160, 120, QImage::Format_RGB32);
    source.fill(Qt::darkBlue);
    QByteArray jpg;
    QBuffer buffer(&jpg);
    VERIFY(buffer.open(QIODevice::WriteOnly) && source.save(&buffer, "JPEG") && jpg.size() <= 4096);
    auto info = QJsonDocument::fromJson(R"({"ControlType":"AIInfo","Index":73,"ObjectCount":3,"Object":{
      "01":{"Class":7,"Track":1,"Points":{"Left":10,"Top":11,"Right":30,"Bottom":32}},
      "02":{"Class":8,"Track":1,"Points":{"Left":50,"Top":41,"Right":90,"Bottom":69}},
      "03":{"Class":8,"Track":0,"Points":{"Left":60,"Top":11,"Right":90,"Bottom":22}}}})").object();
    auto settings = tofu::request(12, {{"ControlType","48MTofu7Getting"},{"ControlDoubleTofu6",1},{"Tofu6ExpectedSize",48}});
    peer->write(settings + tofu::request(5,info));
    VERIFY(until([&]{return guide->rowCount()==2;}) && !page.hasPreview());
    auto autoDir = dir.filePath("auto");
    VERIFY(QDir().mkpath(autoDir));
    file(autoDir);
    VERIFY(click("自动保存"));
    peer->write(picture(jpg,73) + picture(jpg,74));
    VERIFY(until([&]{return origin().startsWith("74");}) && times->rowCount()==2 && guide->rowCount()==2);
    VERIFY(QDir(autoDir).entryList({"*.jpg"}).size()==2 && QDir(autoDir).entryList({"*.txt"}).size()==1);
    guide->cellDoubleClicked(0,0);
    VERIFY(until([&]{return origin().startsWith("73");}));
    VERIFY(click("跟随最新帧") && until([&]{return origin().startsWith("74");}));
    info["Index"]=74;
    for(int i=0;i<6;i++)
        peer->write(tofu::request(5,info));
    VERIFY(until([&]{return guide->rowCount()==10 && guide->item(0,0)->text()=="14";}));
    VERIFY(guide->item(9,0)->text()=="5" && QDir(autoDir).entryList({"*.txt"}).size()==2);
    auto history=dir.filePath("guide.csv");
    file(history);
    VERIFY(fileMenu("tofuFileGuidance") && read(history).count('\n')==11);
    VERIFY(click("自动保存") && click("启用云台"));
    for (const auto *s : {"▲","▼","◀","▶","■"})
        VERIFY(click(s));
    // TCP may deliver several actions together, or split a frame between reads.
    QByteArray pending;
    int packets = 0;
    VERIFY(until([&]{
        pending += peer->readAll();
        while (pending.size() >= 7) {
            const auto beat = tofu::request(17);
            if (pending.startsWith(beat)) {
                pending.remove(0, beat.size());
                peer->write(tofu::request(18));
                continue;
            }
            const auto length = qFromBigEndian<quint32>(pending.constData() + 3);
            if (length > 65536 || pending.size() < int(length) + 7)
                return false;
            if (!pending.startsWith(QByteArray::fromHex("ec91")) ||
                !pending.mid(7, length).contains("SerialControl"))
                return false;
            pending.remove(0, 7 + length);
            ++packets;
        }
        return packets == 9 && pending.isEmpty();
    }));
    for (const auto *s : {"水平归零","垂直归零","变倍","雨刷 ＋","雨刷 −","清空区域"}) {
        confirm(false);
        VERIFY(click(s));
    }
    for (int option : {1, 0}) {
        confirm(false);
        VERIFY(uploadMenu(option));
    }
    VERIFY(dialogs==8 && !peer->bytesAvailable());
    VERIFY(click("读取区域") && takeData(peer, tofu::request(14)) && !peer->bytesAvailable());
    {
        // Sample the orange outline on the rendered dark-blue frame, away from targets and OSD.
        const auto orangeAt = [&](const QPointF &point) {
            return paintedAt(point, [](const QColor &c) {
                return c.red() > 214 && qAbs(c.green() - 133) < 28 && qAbs(c.blue() - 94) < 28;
            });
        };
        const auto triangle = [](int x, int item) {
            const QJsonArray points{QJsonObject{{"X", x - 12}, {"Y", 90}},
                                    QJsonObject{{"X", x + 12}, {"Y", 90}},
                                    QJsonObject{{"X", x}, {"Y", 110}}};
            return QJsonObject{{"AreaItem", item}, {"AreaPoint", points}};
        };
        const auto reply = [&](const QJsonArray &areas) {
            const auto data = tofu::request(14, {{"ControlType", "GetIgnoreArea"}, {"IgnoreArea", areas}});
            return peer->write(data) == data.size();
        };
        const QPointF edge(126, 90), inactive(36, 90);
        VERIFY(click("显示区域") && !orangeAt(edge));
        VERIFY(reply({triangle(126, 1), triangle(36, 0)}));
        VERIFY(until([&] { return orangeAt(edge); }) && !orangeAt(inactive) && capture("mask-readback"));
        VERIFY(click("隐藏区域") && !orangeAt(edge) && click("显示区域") && orangeAt(edge));
        VERIFY(reply({}) && until([&] { return !orangeAt(edge); }));
        VERIFY(click("隐藏区域") && click("显示区域") && !orangeAt(edge));
        VERIFY(click("隐藏区域") && !peer->bytesAvailable());
        qInfo() << "PASS rendered GetIgnoreArea, inactive item, hide, show and empty readback";
    }
    VERIFY(click("检测区") && click("开始绘制围栏"));
    twice({19, 23});
    single({18, 22});
    single({72, 22});
    twice({55, 100});
    VERIFY(vertices->text() == "3 / 6" && !writeMask->isEnabled() && !click("清空区域") &&
           pixels->text().contains(vertex(3, {55, 100})) && capture("fence-loopback"));
    auto *draftArea = page.findChild<QPlainTextEdit *>("tofuFenceMessage");
    VERIFY(draftArea && draftArea->isVisible() && !peer->bytesAvailable());
    const auto areaMessage = QJsonDocument::fromJson(draftArea->toPlainText().toUtf8()).object();
    const auto areaPoints = areaMessage["WarnArea"].toObject()["AreaPoint"].toArray();
    // The viewport quantizes synthetic mouse positions on scaled displays.
    const auto lastPixel = view->mapToScene(view->mapFromScene(QPointF(55, 100)));
    VERIFY(areaMessage["ControlType"] == "SetAreaDot" && areaPoints.size() == 3 &&
           areaPoints.last().toObject()["X"] == int(lastPixel.x()) + 1 &&
           areaPoints.last().toObject()["Y"] == int(lastPixel.y()) + 1);
    VERIFY(click("结束绘制围栏") && !pixels->isVisible() && writeMask->isEnabled());
    VERIFY(!draftArea->isVisible() && draftArea->toPlainText().isEmpty());
    VERIFY(click("开始绘制围栏"));
    twice({19, 23});
    single({18, 22});
    VERIFY(click("检测区") && !fence->isVisible() && vertices->text() == "0 / 6" && writeMask->isEnabled());
    wait(350);
    VERIFY(!peer->bytesAvailable() && dialogs == 8 && !delay->isActive() && vertices->text() == "0 / 6");
    qInfo() << "PASS first double starts, 300 ms single clicks add points, final double closes, red preview,"
               " rolling 6 vertices, native coordinates, clear, switch, delayed cancel and no outbound bytes";
    VERIFY(click("开始绘制区域"));
    twice({17, 23});
    VERIFY(!writeMask->isEnabled());
    single({18, 22});
    single({72, 22});
    twice({55, 100});
    VERIFY(writeMask->isEnabled() && !delay->isActive() && !peer->bytesAvailable());
    confirm(false);
    VERIFY(click("写入区域") && dialogs==9 && !peer->bytesAvailable() && click("取消绘制"));
    auto *mode=page.findChild<QComboBox *>("tofuMode");
    VERIFY(mode);
    peer->write(tofu::request(5,{{"ControlType","ImageSetting"},{"WorkMode",0}}));
    VERIFY(until([&]{return mode->currentIndex()==0;}));
    confirm(true);
    mode->activated(1);
    VERIFY(takeData(peer, tofu::request(3,{{"ControlType","SetWorkMode"},{"SetWorkMode",1}})));
    VERIFY(mode->currentIndex()==0);
    peer->write(tofu::request(5,{{"ControlType","ImageSetting"},{"WorkMode",1}}));
    VERIFY(until([&]{return mode->currentIndex()==1;}));
    VERIFY(takeData(peer, tofu::request(5)) && !peer->bytesAvailable());
    auto *params=page.findChild<QTableWidget *>("tofuSettings");
    VERIFY(params && params->item(4,1)->text()=="48");
    params->cellDoubleClicked(4,0);
    VERIFY(tabs->currentIndex()==4 && click("读取当前参数"));
    VERIFY(takeData(peer, reads) && !peer->bytesAvailable());
    page.findChild<QLineEdit *>("tofuNewValue")->setText("49");
    confirm(true);
    VERIFY(click("确认并写入此项"));
    VERIFY(takeData(peer, tofu::request(13, {{"ControlType", "48MTofu7Setting"}, {"Tofu6ExpectedSize", 49}})));
    VERIFY(params->item(4,1)->text()=="48");
    auto updated=settings;
    updated.replace("48}", "49}");
    peer->write(updated);
    VERIFY(until([&]{return params->item(4,1)->text()=="49";}));
    const auto reread = tofu::request(12);
    VERIFY(takeData(peer, reread) && !peer->bytesAvailable());
    VERIFY(tabs->isTabVisible(3));
    page.setBandSession(ip,true);
    tabs->setCurrentIndex(3);
    auto *from=page.findChild<QTimeEdit *>("tofuIRStart");
    auto *to=page.findChild<QTimeEdit *>("tofuIREnd");
    auto *toggle=page.findChild<QPushButton *>("tofuBandToggle");
    VERIFY(from && to && toggle && toggle->isEnabled());
    from->setTime(QTime(22,0));
    to->setTime(QTime(5,30));
    confirm(true);
    toggle->click();
    VERIFY(toggle->text()=="开启" && !from->isEnabled());
    toggle->click();
    VERIFY(toggle->text()=="关闭" && to->isEnabled());
    confirm(false);
    VERIFY(click("停止并切至可见光"));
    int visibleRequests = 0;
    QObject::connect(&page, &TofuPage::bandRequested, &page, [&](const QString &host, int band) {
        if (host == ip && band == 2)
            ++visibleRequests;
        page.bandResult(host, band, true);
    });
    confirm(true);
    VERIFY(click("停止并切至可见光") && visibleRequests == 1);
    tabs->setCurrentIndex(0);
    for (int option : {1, 0}) {
        confirm(true);
        VERIFY(uploadMenu(option));
        const auto command = tofu::request(9, {{"ControlType", "ImageUpload"}, {"Upload", option}});
        VERIFY(takeData(peer, command) && !peer->bytesAvailable());
    }
    QList<QByteArray> axis;
    const QList<QPair<QString, QString>> motionCodes{{"水平归零", "FF01004B00004C"},
                                                     {"垂直归零", "FF01004D00004E"},
                                                     {"变倍", "FF01005F0064C4"},
                                                     {"雨刷 ＋", "FF01000900010B"},
                                                     {"雨刷 −", "FF01000B00010D"}};
    for (const auto &item : motionCodes) {
        confirm(true);
        VERIFY(click(item.first));
        // Force at least one 450 ms readback between two writes, even on fast hosts.
        if (axis.size() == 1)
            wait(520);
        axis += tofu::request(3, {{"ControlType", "SerialControl"},
                                  {"SerialType", "PELCO_D"},
                                  {"SerialData", QJsonObject{{"Data", item.second}, {"Lens", 7}}}});
    }
    VERIFY(takeWrites(peer, axis, tofu::request(5)));
    VERIFY(click("开始绘制区域"));
    QJsonArray points;
    for (auto point : {QPointF(14, 21), QPointF(64, 21), QPointF(40, 73)}) {
        const QPoint pos = view->mapFromScene(point);
        auto scene = view->mapToScene(pos);
        points.append(QJsonObject{{"X", int(scene.x())}, {"Y", int(scene.y())}});
        QMouseEvent press(QEvent::MouseButtonPress, pos, pos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &press);
    }
    VERIFY(click("结束绘制区域"));
    confirm(true);
    VERIFY(click("写入区域"));
    const auto replace =
        tofu::request(15, {{"ControlType", "SetIgnoreArea"},
                           {"AreaCount", 1},
                           {"IgnoreArea", QJsonArray{QJsonObject{{"AreaItem", 1}, {"AreaPoint", points}}}}});
    confirm(true);
    VERIFY(click("清空区域"));
    const auto clear =
        tofu::request(15, {{"ControlType", "SetIgnoreArea"}, {"IgnoreArea", QJsonObject{{"AreaItem", 0}}}});
    VERIFY(takeWrites(peer, {replace, clear}, tofu::request(14)));
    VERIFY(click("取消绘制"));
    {
        const QList<QPointF> outline{{16, 54}, {22, 24}, {58, 14}, {108, 17}, {138, 42},
                                     {133, 77}, {104, 101}, {57, 107}, {24, 84}};
        QJsonArray lastEight;
        for (const auto &point : outline.mid(1)) {
            const auto pixel = view->mapToScene(view->mapFromScene(point));
            lastEight.append(QJsonObject{{"X", int(pixel.x())}, {"Y", int(pixel.y())}});
        }
        const QJsonObject zone{{"AreaItem", 1}, {"AreaPoint", lastEight}};
        const auto expected = tofu::request(15, {{"ControlType", "SetIgnoreArea"}, {"AreaCount", 1},
                                                 {"IgnoreArea", QJsonArray{zone}}});
        for (bool gesture : {false, true}) {
            VERIFY(click("开始绘制区域"));
            if (gesture) {
                twice({12, 12});
                VERIFY(!writeMask->isEnabled());
            }
            for (int i = 0; i < 8; ++i)
                single(outline.at(i));
            if (gesture) {
                twice(outline.last());
            } else {
                single(outline.last());
                // Undo after overflow removes the most recent point, not an older point.
                const auto pos = view->mapFromScene(outline.last());
                QMouseEvent undo(QEvent::MouseButtonPress, pos, view->viewport()->mapToGlobal(pos),
                                 Qt::RightButton, Qt::RightButton, Qt::NoModifier);
                QApplication::sendEvent(view->viewport(), &undo);
                single(outline.last());
                single({-10, -10});
                VERIFY(click("结束绘制区域"));
            }
            VERIFY(writeMask->isEnabled() && !delay->isActive() && !peer->bytesAvailable());
            const int before = dialogs;
            confirm(false);
            VERIFY(click("写入区域") && dialogs == before + 1 && !peer->bytesAvailable());
            confirm(true);
            VERIFY(click("写入区域") && dialogs == before + 2);
            VERIFY(takeWrites(peer, {expected}, tofu::request(14)) && click("取消绘制"));
        }
        qInfo() << "PASS last eight mask vertices, direct clicks and double-click gesture, undo and cancel";
    }
    auto secondCsv = dir.filePath("menu-all.csv");
    file(secondCsv);
    VERIFY(fileMenu("tofuFileCsv"));
    const auto liveCsv = read(secondCsv);
    VERIFY(liveCsv.count('\n') == 7 && liveCsv.count("\"73\",\"73.jpg\",") == 3 &&
           liveCsv.count("\"74\",\"74.jpg\",") == 3 && liveCsv.count(",1,7,10,11,30,32,1,0,") == 2 &&
           liveCsv.count(",2,8,50,41,90,69,1,0,") == 2 && liveCsv.count(",3,8,60,11,90,22,0,0,") == 2);
    VERIFY(click("断开") && !page.hasPreview() && !guide->rowCount() && !tabs->isTabVisible(3));
    const auto recording = dir.filePath("recording.bin");
    const auto streamBytes = tofu::request(5, info) + picture(jpg, 74);
    VERIFY(!jpg.isEmpty() && tofu::writeFile(recording, streamBytes) && read(recording) == streamBytes);
    file(recording);
    QTimer::singleShot(160, &page, [&] { file(dir.path()); });
    VERIFY(fileMenu("tofuFileImport") && until([&] { return origin() == "74 · 本地回放"; }));
    const auto folders = QDir(dir.path()).entryList({"Replay-*"}, QDir::Dirs);
    VERIFY(folders.size() == 1 && page.previewFrame().size() == source.size());
    const QDir replay(dir.filePath(folders.first()));
    VERIFY(read(replay.filePath("74.jpg")) == jpg);
    VERIFY(read(replay.filePath("74.txt")) ==
           "index=0  _left=10_top=11_right=30_bottom=32 class=7\n"
           "index=1  _left=50_top=41_right=90_bottom=69 class=8\n"
           "index=2  _left=60_top=11_right=90_bottom=22 class=8\n");
    const auto replayCsv = dir.filePath("replay.csv");
    file(replayCsv);
    VERIFY(fileMenu("tofuFileCsv"));
    const auto exported = read(replayCsv);
    VERIFY(exported.count('\n') == 4 && exported.count("\"74\",\"74.jpg\",") == 3 &&
           exported.contains(",1,7,10,11,30,32,") && exported.contains(",2,8,50,41,90,69,") &&
           exported.contains(",3,8,60,11,90,22,"));
    qInfo() << "PASS 48M file and upload menus, six live rows, 8089 JPEG and three replay targets";
    TofuPage restored;
    VERIFY(restored.currentHost() == "127.0.0.1");
    VERIFY(restored.findChild<QSpinBox *>("tofuSpeed")->value() == 21);
    VERIFY(restored.findChild<QTimeEdit *>("tofuIRStart")->time() == QTime(22, 0));
    VERIFY(restored.findChild<QTimeEdit *>("tofuIREnd")->time() == QTime(5, 30));
    VERIFY(restored.findChild<QPushButton *>("tofuBandToggle")->text() == "关闭");
    qInfo() << "PASS 48M controls, snapshots, CSV, history, timing, state and loopback";
    // The maintenance page uses the same signals as Workbench. Exercise both
    // protocols against independent TCP peers while keeping application settings isolated.
    TofuPage service;
    service.resize(1024, 710);
    auto *serviceTabs = service.findChild<QTabWidget *>("tofuPages");
    VERIFY(serviceTabs && serviceTabs->tabText(1) == "版本/升级");
    serviceTabs->setCurrentIndex(1);
    service.show();
    wait(40);
    auto *state = service.findChild<QLabel *>("tofuMaintenanceStatus");
    auto *transfer = service.findChild<QProgressBar *>("tofuTransfer");
    auto field = [&](int i) { return service.findChild<QLineEdit *>("tofuIdentity" + QString::number(i)); };
    auto press = [&](const QString &name) {
        auto *b = service.findChild<QPushButton *>("tofu" + name);
        if (!b || !b->isVisible() || !b->isEnabled())
            return false;
        qInfo() << "Maintenance button" << b->text();
        b->click();
        return true;
    };
    VERIFY(state && transfer && field(0) && !field(0)->isReadOnly() && field(3)->isReadOnly());
    VERIFY(press("UpdateIP") && state->text().contains("格式"));
    VERIFY(press("Restart") && state->text().contains("请登录"));
    VERIFY(press("Restore") && state->text().contains("请登录"));
    VERIFY(press("RevertIP") && field(0)->text().isEmpty());
    // Exercise the actual file chooser, confirmation, cancellation and block boundaries.
    QTimer::singleShot(60, &service, [] {
        if (auto *d = qobject_cast<QFileDialog *>(QApplication::activeModalWidget()))
            d->reject();
    });
    VERIFY(press("Upgrade") && !transfer->isVisible());
    const auto path = dir.filePath("sample.dev");
    auto simulate = [&](int bytes, bool accept) {
        QByteArray sample(bytes, 'r');
        for (int i = 0; i < bytes; ++i)
            sample[i] = char(i % 251);
        QFile data(path);
        if (!data.open(QIODevice::WriteOnly | QIODevice::Truncate) || data.write(sample) != bytes)
            return false;
        data.close();
        file(path);
        QTimer::singleShot(100, &service, [&, accept] { confirm(accept); });
        return press("Upgrade");
    };
    VERIFY(simulate(10, false) && !transfer->isVisible());
    VERIFY(tofu::writeFile(path, {}, false));
    file(path);
    VERIFY(press("Upgrade") && !transfer->isVisible() && state->text().contains("为空"));
    VERIFY(simulate(110000, true) && transfer->isVisible() && press("CancelTransfer"));
    VERIFY(state->text().contains("取消") && !transfer->isVisible());
    for (const auto bytes : {1, 1023, 1024, 1025, 2048, 4617}) {
        VERIFY(simulate(bytes, true) && until([&] { return !transfer->isVisible(); }));
        qInfo() << state->text();
        VERIFY(transfer->value() == 100 &&
               state->text().contains(QString("%1 字节，%2 个").arg(bytes).arg(bytes / 1024 + 1)));
        VERIFY(state->toolTip().toLatin1() ==
               QCryptographicHash::hash(read(path), QCryptographicHash::Sha256).toHex());
    }

    DevicePage controller;
    QObject::connect(&controller, &DevicePage::controlReading, &service, &TofuPage::controlReading);
    QObject::connect(&controller, &DevicePage::maintenanceResult, &service, &TofuPage::maintenanceResult);
    QObject::connect(&service, &TofuPage::maintenanceRequested, &controller, &DevicePage::requestMaintenance);
    QTcpServer control, data;
    control.setProxy(QNetworkProxy::NoProxy);
    data.setProxy(QNetworkProxy::NoProxy);
    VERIFY(control.listen(QHostAddress::LocalHost, 0) && data.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&controller, &DevicePage::readyForData, &service, [&](const QString &target) {
        service.connectDevice(target, data.serverPort());
        service.setBandSession(target, true);
    });
    QObject::connect(&controller, &DevicePage::sessionClosed, &service, [&] { service.stopAll(); });
    QTcpSocket *ctrl = nullptr, *stream = nullptr;
    {
        QTcpServer fixture;
        fixture.setProxy(QNetworkProxy::NoProxy);
        VERIFY(fixture.listen(QHostAddress::LocalHost, 0));
        QTcpSocket client;
        client.setProxy(QNetworkProxy::NoProxy);
        client.connectToHost(QHostAddress::LocalHost, fixture.serverPort());
        VERIFY(until([&] { return fixture.hasPendingConnections() &&
                                  client.state() == QAbstractSocket::ConnectedState; }));
        auto *peer = fixture.nextPendingConnection();
        const auto change = tofu::request(13, {{"Tofu6ExpectedSize", 30}});
        const auto query = tofu::request(12);
        const auto beat = tofu::request(17);
        client.write(change + beat.left(4));
        VERIFY(until([&] { return peer->bytesAvailable() == change.size() + 4; }));
        QTimer::singleShot(20, &client, [&] { client.write(beat.mid(4) + query); });
        VERIFY(takeData(peer, change + query) && !peer->bytesAvailable());
        const auto ack = tofu::request(18);
        VERIFY(until([&] { return client.bytesAvailable() >= ack.size(); }) && client.readAll() == ack);
        client.write(change + tofu::request(14));
        VERIFY(!takeData(peer, change + query));
        const auto other = tofu::request(13, {{"Tofu6ExpectedSize", 31}});
        client.write(change + query + beat + other + query);
        VERIFY(takeWrites(peer, {change, other}, query));
        VERIFY(until([&] { return client.bytesAvailable() >= ack.size(); }) && client.readAll() == ack);
        client.write(query);
        VERIFY(!takeWrites(peer, {change}, query) && peer->readAll() == query);
        client.write(change + query + query);
        VERIFY(!takeWrites(peer, {change, other}, query) && peer->readAll() == query);
        qInfo() << "PASS interleaved 48M readbacks, early and duplicate query rejection";
        qInfo() << "PASS delayed 48M readback with split heartbeat, coalesced query and wrong opcode";
    }
    auto take = [&](QTcpSocket *peer, const QByteArray &expected) {
        if (peer == stream)
            return takeData(peer, expected);
        if (!until([&] { return peer->bytesAvailable() >= expected.size(); }))
            return false;
        const auto match = peer->read(expected.size()) == expected;
        if (peer == ctrl)
            controlPulse(peer);
        return match;
    };
    const QString user = "fixture", secret = "demo";
    const auto thresholds = QByteArray::fromHex("000001001f00210022002300240025004e");
    QByteArray originalNetwork;
    for (QByteArray text :
         {QByteArray("192.168.000.009"), QByteArray("255.255.255.000"), QByteArray("192.168.000.001")})
        originalNetwork += char(text.size()) + text;
    auto login = [&] {
        using namespace CameraWire;
        service.setHost(ip);
        if (!controller.connectFromMonitor(ip, control.serverPort(), user, secret) ||
            !until([&] { return control.hasPendingConnections(); }))
            return false;
        ctrl = control.nextPendingConnection();
        QObject::connect(ctrl, &QTcpSocket::readyRead, ctrl, [controlPulse, ctrl] { controlPulse(ctrl); });
        if (!take(ctrl, encode(0x0A01, loginPayload(ip, user, secret))))
            return false;
        ctrl->write(encode(0x0A01, QByteArray(1, 0)));
        for (const int code : {0x0E05, 0x0B1E}) {
            if (!take(ctrl, encode(code)))
                return false;
            ctrl->write(example(code));
        }
        if (!until([&] { return data.hasPendingConnections(); }))
            return false;
        stream = data.nextPendingConnection();
        QObject::connect(stream, &QTcpSocket::readyRead, stream, [dataPulse, stream] { dataPulse(stream); });
        const QMap<int, QByteArray> replies{{0x0B09, QByteArray(2, 0)},
                                            {0x0B13, originalNetwork},
                                            {0x0B34, thresholds},
                                            {0x0B05, QByteArray::fromHex("000500")},
                                            {0x0B20, QByteArray::fromHex("0010")},
                                            {0x0D08, QByteArray::fromHex("00010000000700")},
                                            {0x0B44, QByteArray::fromHex("0001")}};
        // Allow optional monitor queries without skipping unrecognized requests.
        for (int i = 0; i < replies.size(); ++i) {
            if (!until([&] { return ctrl->bytesAvailable() >= 9; }))
                return false;
            const auto code = number(ctrl->peek(9), 5);
            if (!replies.contains(code) ||
                !take(ctrl, encode(code, code == 0x0D08 ? QByteArray(1, 1) : QByteArray{})))
                return false;
            const auto reply = encode(code, replies.value(code));
            if (i + 1 == replies.size()) {
                // The separate data socket can be ready before the final
                // control reply. Make this order deterministic in the fixture.
                QTimer::singleShot(75, ctrl, [ctrl, reply] { ctrl->write(reply); });
            } else {
                ctrl->write(reply);
            }
        }
        if (!take(stream, reads) || !until([&] {
                return ctrl->state() == QAbstractSocket::ConnectedState &&
                       stream->state() == QAbstractSocket::ConnectedState && controller.canDragVideo();
            }))
            return false;
        qInfo() << "Network readback" << field(0)->text() << field(1)->text() << field(2)->text();
        return !field(3)->text().isEmpty() && !field(4)->text().isEmpty() &&
               field(0)->text() == "192.168.0.9" && field(1)->text() == "255.255.255.0" &&
               field(2)->text() == "192.168.0.1";
    };
    auto *params48 = service.findChild<QTableWidget *>("tofuSettings");
    auto *selectField = service.findChild<QComboBox *>("tofuField");
    auto *baud = service.findChild<QComboBox *>("tofuBaudRate");
    auto *input = service.findChild<QLineEdit *>("tofuNewValue");
    VERIFY(params48 && selectField && baud && input);
    serviceTabs->setCurrentIndex(0);
    service.connectDevice(ip, data.serverPort());
    VERIFY(until([&] { return data.hasPendingConnections(); }));
    stream = data.nextPendingConnection();
    VERIFY(take(stream, reads));
    int thresholdOpens = 0;
    QObject::connect(&service, &TofuPage::thresholdDetailsRequested, &service, [&](const QString &target) {
        if (target == ip)
            ++thresholdOpens;
    });
    service.controlReading(ip, 0x0B34, thresholds);
    VERIFY(doubleClickValue(params48, 17) && !thresholdOpens && params48->item(17, 1)->text() == "—");
    QJsonObject deviceFields{{"ControlType", "48MTofu7Getting"}, {"ControlDoubleTofu6", 0},
                             {"ControlOneTofu6Dual", 0}, {"HavePtAngle", false}, {"PtBaudRate", 1},
                             {"Tofu6IpAddr_IR", "192.168.1.31"}};
    stream->write(tofu::request(12, deviceFields));
    VERIFY(until([&] { return params48->item(27, 1)->text() == "0"; }));
    for (int row : {9, 10, 11, 12, 13, 15, 16})
        VERIFY(params48->isRowHidden(row));
    deviceFields["ControlOneTofu6Dual"] = 1;
    stream->write(tofu::request(12, deviceFields));
    VERIFY(until([&] { return !params48->isRowHidden(9); }) && params48->isRowHidden(15));
    deviceFields["ControlDoubleTofu6"] = 1;
    deviceFields["HavePtAngle"] = true;
    stream->write(tofu::request(12, deviceFields));
    VERIFY(until([&] { return !params48->isRowHidden(16); }) &&
           params48->item(15, 1)->text() == "192.168.1.31" && params48->item(16, 1)->text() == "115200");
    VERIFY(doubleClickValue(params48, 16) && baud->isVisible() && !input->isVisible() &&
           baud->count() == 2 && baud->itemText(0) == "9600" && baud->itemText(1) == "115200");
    input->setText("9600");
    VERIFY(press("WriteField") && !stream->bytesAvailable());
    for (const int index : {0, 1}) {
        QKeyEvent keyPress(QEvent::KeyPress, index ? Qt::Key_End : Qt::Key_Home, Qt::NoModifier);
        QApplication::sendEvent(baud, &keyPress);
        VERIFY(baud->currentIndex() == index);
        confirm(false);
        VERIFY(press("WriteField") && !stream->bytesAvailable());
        confirm(true);
        VERIFY(press("WriteField"));
        VERIFY(take(stream, tofu::request(13, {{"ControlType", "48MTofu7Setting"}, {"PtBaudRate", index}}) +
                            tofu::request(12)));
        VERIFY(params48->item(16, 1)->text() == baud->itemText(1 - index));
        deviceFields["PtBaudRate"] = index;
        stream->write(tofu::request(12, deviceFields));
        VERIFY(until([&] { return params48->item(16, 1)->text() == baud->itemText(index); }));
        VERIFY(press("WriteField") && !stream->bytesAvailable());
    }
    deviceFields["HavePtAngle"] = false;
    stream->write(tofu::request(12, deviceFields));
    VERIFY(until([&] { return !baud->isVisible(); }) && selectField->currentIndex() == -1);
    deviceFields["HavePtAngle"] = true;
    stream->write(tofu::request(12, deviceFields));
    VERIFY(until([&] { return !params48->isRowHidden(13); }));
    const QStringList fields{"Tofu7PixSize", "Tofu7MinFocalLength", "Tofu6PixSize", "Tofu6MinFocalLength",
                             "Tofu6ExpectedSize", "MinZoomOffsetX", "MinZoomOffsetY", "MaxZoomOffsetX",
                             "MaxZoomOffsetY", "MinZoomOffsetX_IR", "MinZoomOffsetY_IR", "MaxZoomOffsetX_IR",
                             "MaxZoomOffsetY_IR", "PTZSerialportServerAddr", "Tofu6IPAddr", "Tofu6IPAddr_IR"};
    QList<QByteArray> expectedWrites;
    for (int i = 0; i < fields.size(); ++i) {
        serviceTabs->setCurrentIndex(0);
        VERIFY(doubleClickValue(params48, i) && selectField->currentData().toString() == fields[i] &&
               input->isVisible() && !baud->isVisible());
        const auto setting = i >= 13 ? QJsonValue("192.168.1.22") : QJsonValue(i == 4 ? 35 : i < 4 ? 2.7 : -1.2);
        input->setText(i >= 13 ? "192.168.001.022" : i == 4 ? "35" : i < 4 ? "2.73" : "-1.22");
        confirm(true);
        VERIFY(press("WriteField"));
        expectedWrites += tofu::request(13, {{"ControlType", "48MTofu7Setting"}, {fields[i], setting}});
    }
    VERIFY(takeWrites(stream, expectedWrites, reread));
    service.stopAll();
    VERIFY(until([&] { return stream->state() == QAbstractSocket::UnconnectedState; }));
    serviceTabs->setCurrentIndex(1);
    qInfo() << "PASS 48M 17 parameter rows, lens conditions and 9600/115200 mapped to 0/1";

    VERIFY(chooseMenu(service, "tofuFileMenu", "tofuFileHistory"));
    auto *historyWindow = service.findChild<QDialog *>("tofuHistory");
    auto *readHistory = service.findChild<QPushButton *>("tofuHistoryRead");
    auto *exportHistory = service.findChild<QPushButton *>("tofuHistoryExport");
    auto *rows = service.findChild<QTableWidget *>("tofuHistoryRows");
    auto *startDay = service.findChild<QDateEdit *>("tofuHistoryStart");
    auto *endDay = service.findChild<QDateEdit *>("tofuHistoryEnd");
    auto *feedback = service.findChild<QLabel *>("tofuHistoryStatus");
    VERIFY(historyWindow && historyWindow->isVisible() && readHistory && exportHistory && rows &&
           startDay && endDay && feedback && !readHistory->isEnabled() && !exportHistory->isEnabled());
    historyWindow->close();
    {
        Store locations(dir.filePath("positions.sqlite"));
        Profile place;
        place.name = "Loopback";
        place.kind = "IPC";
        place.ip = ip;
        place.control = control.serverPort();
        place.data = data.serverPort();
        VERIFY(locations.save(place));
        Atlas atlas(locations);
        QObject::connect(&service, &TofuPage::positionSession, &atlas, &Atlas::setPositionSession);
        QObject::connect(&atlas, &Atlas::positionRequested, &service, &TofuPage::requestPosition);
        QObject::connect(&service, &TofuPage::positionResult, &atlas, &Atlas::positionResult);
        atlas.resize(1280, 760);
        atlas.show();
        auto *write = atlas.findChild<QPushButton *>("mapWritePosition");
        auto *list = atlas.findChild<QComboBox *>("mapDevice");
        auto *lon = atlas.findChild<QDoubleSpinBox *>("mapLongitude");
        auto *lat = atlas.findChild<QDoubleSpinBox *>("mapLatitude");
        auto *note = atlas.findChild<QLabel *>("mapDeviceStatus");
        auto *timeout = service.findChild<QTimer *>("tofuPositionTimeout");
        VERIFY(write && list && lon && lat && note && timeout && !write->isEnabled());
        list->setCurrentIndex(0);
        VERIFY(!write->isEnabled() && login() && write->isVisible() && write->isEnabled());
        lon->setValue(-72.1234567);
        lat->setValue(-23.7654321);
        auto editor = [&](QDialog *dialog, bool remote) {
            if (!dialog || dialog->objectName() != "mapPositionEditor")
                return false;
            auto *north = dialog->findChild<QLineEdit *>("mapNorthOffset");
            auto *height = dialog->findChild<QLineEdit *>("mapInstallationHeight");
            auto *clock = dialog->findChild<QCheckBox *>("mapClock");
            auto *preview = dialog->findChild<QPlainTextEdit *>("mapPositionPacket");
            auto *next = dialog->findChild<QPushButton *>("mapOptionsNext");
            bool ok = north && height && clock && preview && (remote == (next != nullptr));
            if (ok) {
                north->setText("-181.99");
                ok &= !preview->toPlainText().contains("SetLatlng") && (!next || !next->isEnabled());
                north->setText("-12.34");
                height->setText("81.2");
                clock->click();
                const auto json = QJsonDocument::fromJson(preview->toPlainText().toUtf8()).object();
                ok &= json["NorthOffset"].toDouble() == -12.34 && json["Height"].toDouble() == 81.2 &&
                      QDateTime::fromString(json["CurrentTime"].toString(), Qt::ISODateWithMs).isValid();
                if (!remote) {
                    const auto dir = qEnvironmentVariable("TOFU6_FENCE_CAPTURE");
                    if (!dir.isEmpty())
                        ok &= dialog->grab().save(QDir(dir).filePath("position-2036.png"));
                } else
                    clock->click();
            }
            if (next && next->isEnabled())
                next->click();
            else
                dialog->reject();
            return ok;
        };
        auto *draft = atlas.findChild<QPushButton *>("mapPreviewPosition");
        VERIFY(draft);
        bool checkedPreview = false;
        QTimer::singleShot(30, &atlas, [&] {
            checkedPreview = editor(qobject_cast<QDialog *>(QApplication::activeModalWidget()), false);
        });
        draft->click();
        VERIFY(checkedPreview && !stream->bytesAvailable());
        auto act = [&](bool first, bool second, bool replaceSession = false, bool extended = false) {
            if (!write->isEnabled() || !write->isVisible())
                return false;
            int prompts = 0;
            bool valid = true;
            QTimer timer;
            QObject::connect(&timer, &QTimer::timeout, [&] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                if (!box) {
                    if (extended && QApplication::activeModalWidget())
                        valid &= editor(qobject_cast<QDialog *>(QApplication::activeModalWidget()), true);
                    return;
                }
                ++prompts;
                if (extended && prompts == 1 && box->checkBox())
                    box->checkBox()->click();
                if (extended && prompts == 2)
                    valid &= box->text().contains("-12.34") && box->text().contains("81.2");
                valid &= box->defaultButton() == box->button(QMessageBox::Cancel) &&
                         box->text().contains(ip) && box->text().contains(place.name) &&
                         box->text().contains("-72.1234567") && box->text().contains("-23.7654321") &&
                         box->text().contains(prompts == 1 ? "数据端口" : "永久保存");
                if (replaceSession && prompts == 1) {
                    service.setBandSession(ip, false);
                    service.setBandSession(ip, true);
                }
                box->button((prompts == 1 ? first : second) ? QMessageBox::Save : QMessageBox::Cancel)->click();
            });
            timer.start(5);
            write->click();
            return valid && prompts == (first && !replaceSession ? 2 : 1);
        };
        VERIFY(act(false, false) && act(true, false) && act(true, true, true));
        VERIFY(!service.send8089(0x20, {{"ControlType", "SetLatlng"}}));
        service.requestPosition(ip, place.data + 1, 12, 12);
        service.requestPosition("127.0.0.2", place.data, 12, 12);
        service.requestPosition(ip, place.data, 181, 12);
        const QByteArray body = R"({"ControlType":"SetLatlng","Latitude":"23.7654321S","Longitude":"72.1234567W"})";
        const auto packet = QByteArray::fromHex("ec9120000000") + char(body.size()) + body;
        auto zoom = [](QString lat, QString lon) {
            return tofu::request(5, {{"ControlType", "ZoomInfo"}, {"Latitude", lat}, {"Longitude", lon}});
        };
        const auto echo = zoom("23.7654321s", "72.1234567W");
        VERIFY(beginSplit(stream, echo.left(11)));
        wait(30);
        VERIFY(!stream->bytesAvailable() && act(true, true) && !write->isEnabled() &&
               note->text().contains("已发送") && take(stream, packet) && timeout->isActive());
        service.requestPosition(ip, place.data, -72.1234567, -23.7654321);
        stream->write(echo.mid(11) + zoom("23.7654321N", "72.1234567W") +
                      zoom("23.7654321W", "72.1234567W") + zoom("23.7654321S", "-72.1234567E") +
                      zoom("23.7654322S", "72.1234567W") + packet + echo.left(17));
        wait(40);
        VERIFY(!stream->bytesAvailable() && !write->isEnabled() && note->text().contains("等待同值"));
        VERIFY(endSplit(stream, echo.mid(17)));
        VERIFY(until([&] { return write->isEnabled(); }) && note->text().contains("上报坐标相同") &&
               !timeout->isActive() && !locations.profiles().first().located);
        auto withFields = QJsonDocument::fromJson(body).object();
        withFields["Height"] = 81.2;
        withFields["NorthOffset"] = -12.34;
        VERIFY(act(true, true, false, true) && take(stream, tofu::request(0x20, withFields)));
        stream->write(echo);
        VERIFY(until([&] { return write->isEnabled() && note->text().contains("附加字段"); }));
        qInfo() << "PASS map optional 0x20 fields and offline preview, time zone, range checks, unchanged "
                   "defaults";
        VERIFY(act(true, true) && take(stream, packet) && timeout->interval() == 8000);
        // Let the real timeout span both keepalives. Any replay of SetLatlng
        // would remain in the mock server's input queue.
        QElapsedTimer deadline;
        deadline.start();
        while (!write->isEnabled() && deadline.elapsed() < 10500)
            wait(25);
        VERIFY(write->isEnabled() && note->text().contains("未自动重试") && !stream->bytesAvailable());
        stream->write(echo);
        wait(25);
        VERIFY(!stream->bytesAvailable() && note->text().contains("未自动重试"));
        VERIFY(act(true, true) && take(stream, packet));
        service.setBandSession(ip, false);
        stream->write(echo);
        wait(30);
        VERIFY(!write->isEnabled() && !timeout->isActive() && note->text().contains("会话中断") &&
               locations.profiles().first().toJson() == place.toJson());
        service.setBandSession(ip, true);
        service.controlReading(ip, 0x0B34, thresholds);
        VERIFY(write->isEnabled() && !stream->bytesAvailable());
        qInfo() << "PASS paired map position, double consent, exact SetLatlng, fragmented ZoomInfo,"
                   " stale packets, timeout, lost session, local record unchanged";
    }
    serviceTabs->setCurrentIndex(0);
    VERIFY(params48->item(17, 1)->text() == "31" && params48->item(18, 1)->text() == "78");
    auto changed = thresholds + QByteArray(4, 0);
    changed[4] = 34;
    changed[16] = 70;
    service.controlReading("127.0.0.2", 0x0B34, changed);
    service.controlReading(ip, 0x0B34, changed.chopped(1));
    service.controlReading(ip, 0x0B34, QByteArray(1, 1) + changed.mid(1));
    VERIFY(params48->item(17, 1)->text() == "31" && params48->item(18, 1)->text() == "78");
    service.controlReading(ip, 0x0B34, changed);
    VERIFY(params48->item(17, 1)->text() == "34" && params48->item(18, 1)->text() == "70");
    VERIFY(doubleClickValue(params48, 17) && doubleClickValue(params48, 18) && thresholdOpens == 2 &&
           !stream->bytesAvailable() && !ctrl->bytesAvailable());
    serviceTabs->setCurrentIndex(1);
    VERIFY(chooseMenu(service, "tofuFileMenu", "tofuFileHistory"));
    VERIFY(readHistory->isEnabled() && readHistory->isVisible() && !stream->bytesAvailable());
    startDay->setDate(QDate(2026, 3, 2));
    endDay->setDate(QDate(2026, 3, 1));
    readHistory->click();
    VERIFY(feedback->text().contains("日期顺序") && !stream->bytesAvailable());
    startDay->setDate(QDate(2026, 2, 28));
    const QByteArray queryBody =
        R"({"ControlType":"TargetCount","EndDate":"20260301","StartDate":"20260228"})";
    auto queryPacket = QByteArray::fromHex("ec9110000000") + char(queryBody.size()) + queryBody;
    auto queryDays = [&] {
        if (!readHistory->isVisible() || !readHistory->isEnabled())
            return false;
        readHistory->click();
        return !readHistory->isEnabled() && !startDay->isEnabled() && !exportHistory->isEnabled() &&
               take(stream, queryPacket);
    };
    QJsonArray hours;
    for (int h = 0; h < 24; ++h)
        hours.append(QString("%1,2,3,4").arg(h));
    QJsonObject day{{"date", "20260228"}, {"count", hours}};
    auto nextDay = day;
    nextDay["date"] = "20260301";
    auto reply = [&](QJsonArray content) {
        return tofu::request(0x10, {{"ControlType", "TargetCount"}, {"Content", content}});
    };
    int forwarded = 0;
    QObject::connect(&service, &TofuPage::deviceMessage, &service, [&](const QJsonObject &message) {
        if (message.value("ControlType") == "TargetCount")
            ++forwarded;
    });
    VERIFY(queryDays());
    auto valid = reply({nextDay, day});
    VERIFY(beginSplit(stream, valid.left(11)));
    wait(25);
    VERIFY(!readHistory->isEnabled() && !rows->rowCount());
    VERIFY(endSplit(stream, valid.mid(11)));
    VERIFY(until([&] { return exportHistory->isEnabled(); }) && rows->rowCount() == 48 &&
           rows->item(0, 0)->text() == "2026-02-28" && rows->item(47, 0)->text() == "2026-03-01" &&
           rows->item(47, 2)->text() == "23" && exportHistory->isVisible());
    const auto hourly = dir.filePath("device-hourly.csv");
    file(hourly);
    exportHistory->click();
    VERIFY(read(hourly).count('\n') == 49 && read(hourly).endsWith("127.0.0.1,2026-03-01,23,23,2,3,4\r\n"));
    auto shortDay = day;
    hours.removeLast();
    shortDay["count"] = hours;
    auto invalid = day;
    invalid["date"] = "20260229";
    hours.append("1,-1,3,4");
    auto invalidNumber = day;
    invalidNumber["count"] = hours;
    for (auto bad : {reply({}), reply({day, day}), reply({day, shortDay}), reply({invalid}),
                     reply({invalidNumber}), tofu::request(0x10, {{"ControlType", "TargetCount"},
                                                                 {"Error", "denied"}})}) {
        VERIFY(queryDays());
        stream->write(bad);
        VERIFY(until([&] { return readHistory->isEnabled(); }) && !rows->rowCount() &&
               !exportHistory->isEnabled() && !feedback->text().contains("正在读取"));
    }
    VERIFY(queryDays());
    service.setBandSession("127.0.0.2", true);
    VERIFY(params48->item(17, 1)->text() == "—" && params48->item(18, 1)->text() == "—");
    stream->write(valid);
    wait(60);
    VERIFY(!readHistory->isEnabled() && !exportHistory->isEnabled() && !rows->rowCount() && !forwarded);
    historyWindow->close();
    service.setBandSession(ip, true);
    qInfo() << "PASS 48M explicit TargetCount, split reply, CSV, rejected/empty, malformed and stale data";
    field(0)->setText("192.168.0.222");
    field(0)->setModified(true);
    service.controlReading(ip, 0x0B13, originalNetwork);
    VERIFY(field(0)->text() == "192.168.0.222" && press("RevertIP") && field(0)->text() == "192.168.0.9");
    VERIFY(press("Restore") && state->text().contains("先读取"));
    stream->write(settings);
    VERIFY(params48 && until([&] { return params48->item(4, 1)->text() == "48"; }));
    for (const auto *id : {"UpdateIP", "Restore", "Restart"}) {
        confirm(false);
        VERIFY(press(id));
    }
    VERIFY(!ctrl->bytesAvailable() && !stream->bytesAvailable());
    field(1)->setText("255.0.255.0");
    confirm(true);
    VERIFY(press("UpdateIP") && state->text().contains("无效") && !ctrl->bytesAvailable());
    VERIFY(press("RevertIP"));
    auto checkReset = [&](bool infrared, bool mismatch) {
        confirm(true);
        if (!press("Restore"))
            return false;
        QJsonObject reply{{"ControlType", "48MTofu7Getting"}, {"Tofu6ExpectedSize", mismatch ? 44 : 30}};
        QByteArray packets =
            tofu::request(13, {{"ControlType", "48MTofu7Setting"}, {"Tofu6ExpectedSize", 30}});
        for (int group = 0; group <= (infrared ? 1 : 0); ++group) {
            QJsonObject write{{"ControlType", "48MTofu7Setting"}};
            for (QString key : {"MinZoomOffsetX", "MinZoomOffsetY", "MaxZoomOffsetX", "MaxZoomOffsetY"}) {
                if (group)
                    key += "_IR";
                write[key] = 0;
                reply[key] = 0;
            }
            packets += tofu::request(13, write);
        }
        if (!take(stream, packets + tofu::request(12))) {
            qWarning() << "Reset requests" << infrared << mismatch << state->text();
            return false;
        }
        const auto reading = tofu::request(12, reply);
        if (!beginSplit(stream, reading.left(6)))
            return false;
        // Force a pulse between the length bytes, even on a fast runner.
        if (!service.send8089(17) || !until([&] {
                return stream->property(pendingPongs).toByteArray().startsWith(tofu::request(18));
            }))
            return false;
        wait(10);
        if (!field(0)->isReadOnly() || !endSplit(stream, reading.mid(6)))
            return false;
        const bool done = until([&] { return !field(0)->isReadOnly(); });
        qInfo() << "Reset with heartbeat" << infrared << mismatch << state->text()
                << params48->item(4, 1)->text();
        return done && state->text().contains(mismatch ? "不符" : "回读一致");
    };
    VERIFY(checkReset(true, true) && params48->item(4, 1)->text() == "44");
    VERIFY(checkReset(true, false) && params48->item(4, 1)->text() == "30");
    for (int ir : {0, 1}) {
        stream->write(tofu::request(
            12,
            {{"ControlType", "48MTofu7Getting"}, {"ControlDoubleTofu6", 0}, {"ControlOneTofu6Dual", ir}}));
        VERIFY(until([&] { return params48->item(27, 1)->text() == QString::number(ir); }));
        VERIFY(checkReset(ir, false));
    }
    // Exercise the exact device delivery flow against a private authenticated
    // peer. Never attach real firmware or a non-loopback network endpoint here.
    auto sendFirmware = [&](int bytes, bool reviewOK, bool finalOK) {
        QByteArray content;
        for (int i = 0; i < bytes; ++i)
            content.append(char(i & 255));
        if (!tofu::writeFile(path, content, false))
            return false;
        QTimer modal;
        modal.setInterval(30);
        int stage = 0;
        bool valid = true;
        QObject::connect(&modal, &QTimer::timeout, &service, [&] {
            auto *active = QApplication::activeModalWidget();
            if (!active || !active->isVisible())
                return;
            if (auto *dialog = qobject_cast<QDialog *>(active);
                dialog && dialog->objectName() == "tofuReviewFirmware" && !stage) {
                auto *consent = dialog->findChild<QCheckBox *>();
                auto *network = dialog->findChild<QComboBox *>();
                auto *buttons = dialog->findChild<QDialogButtonBox *>();
                valid = consent && network && network->objectName() == "firmwareLocalInterface" &&
                        network->currentText() == ip && network->count() == 1 &&
                        buttons && !buttons->button(QDialogButtonBox::Ok)->isEnabled();
                if (!valid)
                    return dialog->reject();
                consent->click();
                valid = buttons->button(QDialogButtonBox::Ok)->isEnabled();
                ++stage;
                buttons->button(valid && reviewOK ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel)->click();
            } else if (auto *dialog = qobject_cast<QMessageBox *>(active); dialog && stage == 1) {
                valid = valid && dialog->text().contains(ip) && dialog->text().contains("sample.dev") &&
                        dialog->defaultButton() == dialog->button(QMessageBox::Cancel);
                ++stage;
                dialog->button(valid && finalOK ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        modal.start();
        file(path);
        const bool ok = press("UpgradeDevice");
        modal.stop();
        return ok && valid && stage == (reviewOK ? 2 : 1);
    };
    VERIFY(sendFirmware(1536, false, false) && !ctrl->bytesAvailable());
    VERIFY(sendFirmware(1536, true, false) && !ctrl->bytesAvailable());
    const auto offer = CameraWire::encode(0x0E02, QByteArray(1, 9) + "127.0.0.1" + QByteArray(1, 10) +
                                                      "sample.dev" + QByteArray::fromHex("15b3"));
    CallbackGuard callbackGuard;
    VERIFY(callbackGuard.acquire());
    QTcpServer occupied;
    occupied.setProxy(QNetworkProxy::NoProxy);
    VERIFY(occupied.listen(QHostAddress::LocalHost, 5555));
    VERIFY(sendFirmware(1536, true, true) && !ctrl->bytesAvailable() && state->text().contains("端口"));
    occupied.close();
    // On rejection and cancellation the sender closes first. An exclusive
    // bind may be unavailable until TIME_WAIT expires (e.g. WinSock on Wine).
    // Probe between scenarios only. Never retry the command or share the port.
    auto callbackReleased = [&] {
        QDeadlineTimer deadline(65000);
        while (!occupied.listen(QHostAddress::LocalHost, 5555)) {
            if (occupied.serverError() != QAbstractSocket::AddressInUseError || deadline.hasExpired()) {
                qWarning() << "Callback listener unavailable" << occupied.errorString();
                return false;
            }
            wait(200);
        }
        occupied.close();
        return true;
    };
    for (int size : {1536, 1024, -1, -2, -3, -4}) {
        VERIFY(sendFirmware(size > 0 ? size : 15, true, true));
        VERIFY(take(ctrl, offer));
        QTcpSocket pull;
        pull.setProxy(QNetworkProxy::NoProxy);
        pull.connectToHost(QHostAddress::LocalHost, 5555);
        VERIFY(until([&] { return pull.state() == QAbstractSocket::ConnectedState; }));
        pull.write("R", 1);
        wait(30);
        VERIFY(!pull.bytesAvailable());
        ctrl->write(CameraWire::encode(0x0E02, QByteArray(1, size == -1 ? 3 : 0)));
        if (size == -1) {
            VERIFY(until([&] { return !transfer->isVisible(); }) && state->text().contains("0x03"));
            VERIFY(!pull.bytesAvailable());
            pull.abort();
            VERIFY(callbackReleased());
            continue;
        }
        const auto content = read(path);
        for (int i = 0; i <= content.size() / 1024; ++i) {
            if (i)
                pull.write("R", 1);
            QByteArray header = QByteArray::fromHex("0000000300000000");
            qToBigEndian<quint32>(i + 1, header.data() + 4);
            VERIFY(take(&pull, header + content.mid(i * 1024, 1024)));
        }
        if (size == -2 || size == -3) {
            if (size == -2)
                VERIFY(press("CancelTransfer"));
            else
                pull.abort();
            VERIFY(until([&] { return !transfer->isVisible(); }) && !ctrl->bytesAvailable());
            VERIFY(state->text().contains(size == -2 ? "停止" : "中断"));
            if (size == -2) {
                pull.abort();
                VERIFY(callbackReleased());
            }
            continue;
        }
        VERIFY(pull.write("R", 1) == 1);
        // Close from the simulated receiver so TIME_WAIT does not block 5555.
        pull.disconnectFromHost();
        VERIFY(take(ctrl, CameraWire::encode(0x0E03)));
        VERIFY(!service.findChild<QPushButton *>("tofuCancelTransfer")->isVisible());
        ctrl->write(CameraWire::encode(0x0E03, QByteArray(1, size == -4 ? 3 : 0)));
        VERIFY(until([&] { return !transfer->isVisible(); }));
        qInfo() << "Device delivery fixture" << size << state->text() << state->toolTip();
        VERIFY(state->text().contains(size == -4 ? "0x03" : "核对固件版本"));
        VERIFY(state->toolTip().toLatin1() ==
               QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
    }
    callbackGuard.release();
    field(0)->setText("192.168.0.100");
    confirm(true);
    VERIFY(press("UpdateIP"));
    const QByteArray packed("192.168.000.100255.255.255.000192.168.000.0010.0.0.0");
    VERIFY(take(ctrl, CameraWire::encode(0x0B14, packed)));
    service.maintenanceResult("127.0.0.2", 0x0B14, {});
    service.maintenanceResult(ip, 0x0E04, {});
    VERIFY(field(0)->isReadOnly());
    ctrl->write(CameraWire::encode(0x0B14, QByteArray(1, 0)));
    VERIFY(until(
        [&] { return !field(0)->isReadOnly() && stream->state() == QAbstractSocket::UnconnectedState; }));
    VERIFY(field(0)->text().isEmpty() && state->text().contains("192.168.0.100"));
    auto *countdown = service.findChild<QTimer *>("tofuRestartCountdown");
    auto *cancelRestart = service.findChild<QPushButton *>("tofuCancelRestartReconnect");
    VERIFY(countdown && !countdown->isActive() && cancelRestart && !cancelRestart->isVisible());
    int scheduled = 0, cancelled = 0, due = 0, ticks = 0;
    QObject::connect(countdown, &QTimer::timeout, &service, [&] { ++ticks; });
    QObject::connect(&service, &TofuPage::restartScheduled, &service, [&](const QString &host, int port) {
        if (host == ip && port == data.serverPort() && countdown->interval() == 1000 &&
            countdown->isActive() && cancelRestart->isVisible())
            ++scheduled;
    });
    QObject::connect(&service, &TofuPage::restartCancelled, &service, [&] { ++cancelled; });
    QObject::connect(&service, &TofuPage::restartDue, &service, [&](const QString &host, int port) {
        if (host == ip && port == data.serverPort() && !countdown->isActive())
            ++due;
        service.restartReconnectResult(false);
    });
    for (int response : {3, 255}) {
        VERIFY(login());
        VERIFY(chooseMenu(service, "tofuFileMenu", "tofuFileHistory") && queryDays());
        if (response == 3) {
            auto *timer = historyWindow->findChild<QTimer *>("tofuHistoryTimeout");
            VERIFY(timer && timer->isActive() && timer->interval() == 10000);
            timer->start(30);
            VERIFY(until([&] { return feedback->text().contains("超时"); }));
            stream->write(valid);
            wait(50);
            VERIFY(!readHistory->isEnabled() && !exportHistory->isEnabled() && !rows->rowCount());
        } else {
            stream->write(valid);
            VERIFY(until([&] { return rows->rowCount() == 48; }));
        }
        historyWindow->close();
        confirm(true);
        VERIFY(press("Restart") && take(ctrl, CameraWire::encode(0x0E04)));
        ctrl->write(CameraWire::encode(0x0E04, QByteArray(1, char(response))));
        VERIFY(until([&] { return stream->state() == QAbstractSocket::UnconnectedState; }));
        VERIFY(!rows->rowCount() && !readHistory->isEnabled() && !exportHistory->isEnabled());
        qInfo() << "Restart result" << state->text();
        VERIFY(state->text().contains(response == 3 ? "0x03" : "重启应答"));
        if (response == 3)
            VERIFY(!scheduled && !countdown->isActive() && !cancelRestart->isVisible());
        else {
            VERIFY(scheduled == 1 && cancelRestart->isVisible() && state->text().contains("10 秒"));
            cancelRestart->click();
            VERIFY(!countdown->isActive() && !cancelRestart->isVisible() && cancelled == 1 && !due);
        }
    }
    for (int attempt = 0; attempt < 4; ++attempt) {
        VERIFY(login());
        bool confirmed = false;
        // On busy offscreen runners the first timer tick may happen while
        // the dialog is still being laid out. Bind the timer to this attempt.
        QTimer answerRestart;
        QElapsedTimer opening;
        opening.start();
        QObject::connect(&answerRestart, &QTimer::timeout, &service, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box || !box->isVisible())
                return;
            auto *option = box->findChild<QCheckBox *>("tofuRestartReconnect");
            if ((!option || !option->isVisible()) && opening.elapsed() < 2000)
                return;
            answerRestart.stop();
            if (!option || !option->isVisible() || !option->isChecked() ||
                !box->text().contains(ip) || !box->text().contains("10 秒") ||
                !box->button(QMessageBox::Yes))
                return box->reject();
            if (attempt == 0)
                option->click();
            confirmed = option->isChecked() == (attempt != 0);
            box->button(QMessageBox::Yes)->click();
        });
        answerRestart.start(20);
        if (attempt == 1)
            wait(50); // Exercise a tick before the confirmation window exists.
        VERIFY(press("Restart"));
        answerRestart.stop();
        VERIFY(confirmed);
        if (!take(ctrl, CameraWire::encode(0x0E04))) {
            qCritical() << "Missing restart request" << attempt << state->text() << ctrl->state()
                        << stream->state() << controller.canDragVideo();
            return 1;
        }
        ctrl->write(CameraWire::encode(0x0E04, QByteArray(1, 0)));
        VERIFY(until([&] { return stream->state() == QAbstractSocket::UnconnectedState; }));
        VERIFY(scheduled == attempt + 1 && countdown->isActive() == (attempt != 0));
        if (attempt == 1)
            service.setHost("127.0.0.2");
        if (attempt == 2)
            service.setPort(data.serverPort() == 8089 ? 8090 : 8089);
        if (attempt == 3) {
            ticks = 0;
            countdown->start(20);
            VERIFY(until([&] { return due == 1; }) && ticks == 10 && state->text().contains("未启动重连"));
            wait(75);
        }
        VERIFY(!countdown->isActive() && !cancelRestart->isVisible() && !control.hasPendingConnections() &&
               !data.hasPendingConnections() && !ctrl->bytesAvailable());
    }
    VERIFY(scheduled == 4 && cancelled == 3 && due == 1);
    qInfo() << "PASS restart 00/FF, denial, opt-out, countdown cancellation, target change and one attempt";
    VERIFY(login());
    // Original 48M interaction was checked with a native 8000x6000 solid frame,
    // PAN 5, TILT -1, peer PAN 6, TILT -2, 2.7 um pixel pitch, 6 mm minimum focal length.
    serviceTabs->setCurrentIndex(0);
    auto *nativeView = service.findChild<QGraphicsView *>();
    auto *arm = service.findChild<QCheckBox *>("tofuArm");
    VERIFY(arm && arm->isEnabled() && nativeView);
    arm->click();
    QByteArray nativeJpeg;
    {
        QImage card(8000, 6000, QImage::Format_Grayscale8);
        card.fill(0);
        QBuffer out(&nativeJpeg);
        VERIFY(out.open(QIODevice::WriteOnly) && card.save(&out, "JPEG"));
    }
    const auto optics = tofu::request(12, {{"ControlType", "48MTofu7Getting"},
                                           {"ControlDoubleTofu6", 1},
                                           {"Tofu7PixSize", 2.7},
                                           {"Tofu7MinFocalLength", 6}});
    const auto pose = tofu::request(5, {{"ControlType", "ZoomInfo"},
                                        {"PTZInfoH", 5},
                                        {"PTZInfoV", -1},
                                        {"PTZInfoHTofu6", 6},
                                        {"PTZInfoVTofu6", -2}});
    stream->write(optics + pose);
    auto sendNative = [&](int index) {
        const int count = (nativeJpeg.size() + 4095) / 4096;
        for (int n = 0; n < count; ++n) {
            const auto part = nativeJpeg.mid(n * 4096, 4096);
            QByteArray h(25, 0);
            h.replace(0, 3, QByteArray::fromHex("eb900d"));
            qToLittleEndian<quint64>(index, h.data() + 3);
            qToLittleEndian<quint32>(nativeJpeg.size(), h.data() + 11);
            qToLittleEndian<quint16>(count, h.data() + 15);
            qToLittleEndian<quint16>(part.size(), h.data() + 17);
            qToLittleEndian<quint16>(n, h.data() + 19);
            qToLittleEndian<quint32>(n * 4096, h.data() + 21);
            quint8 check = 0;
            for (int j = 3; j < 13; ++j)
                check += quint8(h[j]);
            stream->write(h + part + char(check) + QByteArray::fromHex("eb900a"));
        }
    };
    auto shows = [&](int id) {
        QString origin;
        service.previewFrame(&origin);
        return origin.startsWith(QString::number(id) + " ·");
    };
    // Supply independent current samples for each calibration pair and for
    // positioning. Keep the separate 5 s stale-frame rejection case below.
    auto freshSample = [&](int id) {
        stream->write(pose);
        sendNative(id);
        return until([&] { return service.hasPreview() && shows(id); });
    };
    VERIFY(freshSample(169));
    const auto center = nativeView->mapFromScene(QPointF(4000, 3000));
    auto align = [&](int index, bool accept) {
        bool seen = false;
        const auto previous = dialogs;
        QTimer::singleShot(25, &service, [&] {
            auto *popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!popup)
                return;
            const auto actions = popup->actions();
            const QString id = "tofuAlignment" + QString::number(index);
            if (actions.size() == 4 && actions[index]->objectName() == id && actions[index]->isEnabled()) {
                confirm(accept);
                seen = chooseItem(popup, id);
            }
            popup->close();
        });
        QContextMenuEvent ev(QContextMenuEvent::Mouse, center, nativeView->viewport()->mapToGlobal(center));
        QApplication::sendEvent(nativeView->viewport(), &ev);
        return seen && dialogs == previous + 1;
    };
    VERIFY(align(0, false) && !stream->bytesAvailable());
    for (int i = 0; i < 4; ++i) {
        if (i == 2)
            VERIFY(freshSample(170));
        VERIFY(align(i, true));
        const QString prefix = i % 2 ? "MaxZoomOffset" : "MinZoomOffset", suffix = i >= 2 ? "_IR" : "";
        auto update = QJsonObject{
            {"ControlType", "48MTofu7Setting"}, {prefix + "X" + suffix, 1}, {prefix + "Y" + suffix, -1}};
        VERIFY(take(stream, tofu::request(13, update) + tofu::request(12)));
        update["ControlType"] = "48MTofu7Getting";
        stream->write(tofu::request(12, update));
        VERIFY(until([&] {
            return params48->item(5 + i * 2, 1)->text() == "1" &&
                   params48->item(6 + i * 2, 1)->text() == "-1";
        }));
    }
    VERIFY(freshSample(171));
    auto *go = service.findChild<QPushButton *>("tofuPointPosition");
    VERIFY(go && go->isEnabled());
    auto centerMouseEvent = [&](QEvent::Type event) {
        QMouseEvent e(event, center, center, Qt::LeftButton,
                      event == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(nativeView->viewport(), &e);
    };
    auto selectCenter = [&] {
        centerMouseEvent(QEvent::MouseButtonPress);
        centerMouseEvent(QEvent::MouseButtonRelease);
    };
    selectCenter();
    const int beforePosition = dialogs;
    confirm(false);
    go->click();
    VERIFY(dialogs == beforePosition + 1 && !stream->bytesAvailable());
    auto *nativeCrop = service.findChild<QLabel *>("tofuPressImage");
    VERIFY(nativeCrop && until([&] { return cropAligned(nativeCrop, nativeView) &&
                                             nativeCrop->pixmap().size() == QSize(512, 512); }) &&
           !stream->bytesAvailable());
    confirm(true);
    go->click();
    auto motion = [](QString bytes) {
        return tofu::request(3, {{"ControlType", "SerialControl"},
                                 {"SerialType", "PELCO_D"},
                                 {"SerialData", QJsonObject{{"Data", bytes}, {"Lens", 7}}}});
    };
    VERIFY(take(stream, motion("FF01004B01F441") + motion("FF01004D0064B2")));
    auto rebind = [&] {
        service.setBandSession(ip, false);
        service.setBandSession(ip, true);
    };
    auto positionBlocked = [&] {
        const auto previous = dialogs;
        confirm(false); // Dismiss an unexpected modal without issuing a command.
        go->click();
        wait(50);
        return previous == dialogs && !stream->bytesAvailable() && arm->isChecked() && go->isEnabled();
    };
    selectCenter();
    rebind();
    VERIFY(positionBlocked()); // Same host, same image, different control session.
    selectCenter();
    VERIFY(positionBlocked()); // No new pose has arrived yet.
    stream->write(pose);
    wait(50);
    VERIFY(positionBlocked()); // New pose alone must not resurrect the old selection.
    centerMouseEvent(QEvent::MouseButtonPress);
    rebind();
    stream->write(pose);
    wait(50);
    centerMouseEvent(QEvent::MouseButtonRelease);
    VERIFY(!nativeCrop->isVisible() && positionBlocked());
    qInfo() << "PASS 48M old mouse press cannot select a point after rebind and fresh pose";
    selectCenter();
    confirm(true);
    go->click();
    rebind(); // Invalidate the second axis before its 100 ms delay elapses.
    VERIFY(take(stream, motion("FF01004B01F441")));
    stream->write(pose);
    wait(170);
    VERIFY(!stream->bytesAvailable());
    qInfo() << "PASS 48M same-host session replacement clears selected point, pose and delayed tilt";
    selectCenter();
    confirm(true);
    go->click();
    arm->click();
    VERIFY(take(stream, motion("FF01004B01F441")));
    wait(170);
    VERIFY(!stream->bytesAvailable());
    qInfo() << "PASS four native 48M calibration menu commands, manual position, cancel and disarm";

    // Filtering while following can re-decode a cached frame. It must remain viewable,
    // without becoming a fresh reference for either calibration or positioning.
    arm->click();
    auto *categories = serviceTabs->widget(2)->findChild<QComboBox *>();
    auto chooseCategory = [&](int index, int expected) {
        serviceTabs->setCurrentIndex(2);
        categories->setCurrentIndex(index);
        serviceTabs->setCurrentIndex(0);
        return until([&] { return shows(expected); });
    };
    auto blocked = [&] {
        bool opened = false;
        QTimer guard;
        QObject::connect(&guard, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                opened = true;
                menu->close();
            }
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                opened = true;
                box->reject();
            }
        });
        guard.start(15);
        QContextMenuEvent ev(QContextMenuEvent::Mouse, center, nativeView->viewport()->mapToGlobal(center));
        QApplication::sendEvent(nativeView->viewport(), &ev);
        selectCenter();
        go->click();
        wait(45);
        return !opened && !stream->bytesAvailable() && arm->isChecked() && go->isEnabled();
    };
    info["Index"] = 171;
    stream->write(tofu::request(5, info) + pose);
    sendNative(172);
    VERIFY(categories && until([&] { return shows(172); }) && categories->findData(7) > 0);
    QElapsedTimer received;
    received.start();
    VERIFY(chooseCategory(categories->findData(7), 171) && blocked());
    VERIFY(chooseCategory(0, 172) && align(0, false));
    VERIFY(chooseCategory(categories->findData(7), 171));
    while (received.elapsed() < 5050)
        wait(40);
    // A fresh pose and a late annotation cannot renew the last received JPEG either.
    info["Index"] = 172;
    stream->write(pose + tofu::request(5, info));
    VERIFY(until([&] { return shows(172); }) && blocked());
    sendNative(173);
    VERIFY(chooseCategory(0, 173) && align(0, false) && !stream->bytesAvailable());
    arm->click();
    serviceTabs->setCurrentIndex(1);
    qInfo() << "PASS 48M filtered history and expired late annotations block both actions until a new frame";
    QTimer::singleShot(10, &service, [&] { service.setBandSession(ip, false); });
    confirm(true);
    VERIFY(press("Restart") && !ctrl->bytesAvailable() && state->text().contains("未执行"));
    service.stopAll();
    controller.stopAll();
    VERIFY(checkEnglishFields() == 0);
    qInfo() << "PASS 48M real widgets, authenticated control and image peers, network change, restart, reset "
               "and firmware trial";
}
