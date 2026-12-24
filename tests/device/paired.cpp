// Exercise the real Workbench signal bindings against two loopback TCP peers.
#include "desk/Fleet.h"
#include "desk/Workbench.h"
#include "device/DeviceWire.h"
#include "tofu/Stream.h"
#include "tofu/TofuPage.h"
#include <QNetworkProxy>
#include <QTcpServer>
#include <QtEndian>

namespace {
template <typename Predicate> bool until(Predicate done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 3500) {
        QEventLoop loop;
        QTimer::singleShot(10, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return done();
}

QTcpSocket *acceptOne(QTcpServer &listener) {
    return until([&] { return listener.hasPendingConnections(); }) ? listener.nextPendingConnection()
                                                                   : nullptr;
}

bool expect(QTcpSocket *peer, const QByteArray &bytes) {
    return peer && until([&] { return peer->bytesAvailable() >= bytes.size(); }) &&
           peer->read(bytes.size()) == bytes;
}

bool finished(QTcpSocket *peer) {
    return peer && until([&] { return peer->state() == QAbstractSocket::UnconnectedState; }) &&
           !peer->bytesAvailable();
}

bool clickVisible(QAbstractButton *button) {
    if (!button || !button->isVisible() || !button->isEnabled())
        return false;
    button->click();
    return true;
}

bool cancelDialog(QAbstractButton *entry, const QString &expected) {
    bool cancelled = false;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        if (dialog->isVisible() && dialog->objectName() == expected && buttons) {
            if (expected == "discoveryDialog") {
                // The real dialog starts idle. Cancel before either search can send a probe.
                auto *stop = dialog->findChild<QPushButton *>("searchStop");
                auto *list = dialog->findChild<QTableWidget *>("searchResults");
                cancelled = stop && !stop->isEnabled() && list && list->rowCount() == 0;
            } else {
                auto *ip = dialog->findChild<QLineEdit *>("accessIp");
                cancelled = ip && ip->isVisible() && ip->text().isEmpty();
            }
            cancelled = cancelled && clickVisible(buttons->button(QDialogButtonBox::Cancel)) &&
                        !dialog->isVisible() && dialog->result() == QDialog::Rejected;
        }
        if (!cancelled)
            dialog->reject();
    });
    timer.start(20);
    return clickVisible(entry) && cancelled;
}

// A one-part 48M JPEG with the same index as the AIInfo payload.
QByteArray picture() {
    QImage img(96, 64, QImage::Format_RGB32);
    img.fill(QColor(80, 170, 110));
    QBuffer jpeg;
    if (!jpeg.open(QIODevice::WriteOnly) || !img.save(&jpeg, "JPEG") || jpeg.size() > 4096)
        return {};
    QByteArray packet(25, 0);
    packet.replace(0, 3, QByteArray::fromHex("eb900d"));
    auto *p = packet.data();
    qToLittleEndian<quint64>(73, p + 3);
    qToLittleEndian<quint32>(quint32(jpeg.size()), p + 11);
    qToLittleEndian<quint16>(1, p + 15);
    qToLittleEndian<quint16>(quint16(jpeg.size()), p + 17);
    quint8 sum = 0;
    for (int i = 3; i < 13; ++i)
        sum += quint8(p[i]);
    return packet + jpeg.data() + char(sum) + QByteArray::fromHex("eb900a");
}
} // namespace

int main(int argc, char **argv) {
    using namespace CameraWire;
    QApplication app(argc, argv);
    QTemporaryDir scratch;
    if (!scratch.isValid())
        return 1;
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, scratch.path());
    app.setOrganizationName("CameraWorkbenchTests");
    app.setApplicationName("PairedSession");
    QTcpServer control, data;
    for (auto *listener : {&control, &data}) {
        listener->setProxy(QNetworkProxy::NoProxy);
        if (!listener->listen(QHostAddress::LocalHost, 0))
            return 2;
    }
    Store store(scratch.filePath("test.sqlite"));
    Profile profile;
    profile.name = "Loopback";
    profile.ip = "127.0.0.1";
    profile.kind = "IPC";
    profile.control = control.serverPort();
    profile.data = data.serverPort();
    if (!store.error.isEmpty() || !store.save(profile) || store.profiles().size() != 1)
        return 3;

    Workbench window(store, 3, true);
    window.show();
    auto *fleet = window.findChild<Fleet *>();
    auto *tofuPage = window.findChild<TofuPage *>();
    auto *user = window.findChild<QLineEdit *>("deviceUser");
    auto *secret = window.findChild<QLineEdit *>("devicePassword");
    auto *query = window.findChild<QPushButton *>("deviceQuery");
    auto *open = window.findChild<QPushButton *>("deviceConnect");
    auto *link = window.findChild<QCheckBox *>("joinData");
    auto *halt = window.findChild<QPushButton *>("stopAll");
    auto *mainState = window.findChild<QLabel *>("controlState");
    auto *auxState = window.findChild<QLabel *>("dataState");
    if (!fleet || !tofuPage || !user || !secret || !query || !open || !link || !halt || !mainState ||
        !auxState)
        return 4;
    fleet->selected(store.profiles().first(), 0);
    const auto fail = [&](const char *label) {
        qWarning() << "Paired session failed" << label << mainState->toolTip() << auxState->toolTip();
        window.close();
        return 5;
    };
    const auto state = [&](QLabel *label, const QString &s) {
        const int port = label == mainState ? profile.control : profile.data;
        const auto full = label->toolTip();
        return full.contains(profile.ip + ":" + QString::number(port)) && full.contains(s);
    };
    const auto account = QUuid::createUuid().toString();
    const auto key = QUuid::createUuid().toString();
    const auto login = encode(0x0A01, loginPayload(profile.ip, account, key));
    const auto start = [&](QPushButton *button, bool deny = false) -> QTcpSocket * {
        user->setText(account);
        secret->setText(key);
        button->click();
        auto *peer = acceptOne(control);
        if (!expect(peer, login) || !secret->text().isEmpty() || data.hasPendingConnections())
            return nullptr;
        peer->write(encode(0x0A01, QByteArray(1, deny ? 3 : 0)));
        if (deny)
            return peer;
        for (int cmd : {0x0E05, 0x0B1E}) {
            if (!expect(peer, encode(cmd)))
                return nullptr;
            peer->write(example(cmd));
        }
        if (button == query) {
            if (!expect(peer, encode(0x0A02)))
                return nullptr;
            peer->write(encode(0x0A02, QByteArray(1, 0)));
            return peer;
        }
        for (int cmd : {0x0B09, 0x0B13, 0x0B34}) {
            if (!expect(peer, encode(cmd)))
                return nullptr;
            QByteArray payload(cmd == 0x0B09 ? 2 : 17, 0);
            if (cmd == 0x0B13)
                payload = QByteArray(1, 9) + profile.ip.toLatin1();
            peer->write(encode(cmd, payload));
        }
        return peer;
    };

    link->setChecked(true);
    if (!finished(start(query)) || !state(mainState, "查询成功") || data.hasPendingConnections())
        return fail("one-shot query initiated a join or unexpected command");
    if (!finished(start(open, true)) || !state(mainState, "会话失败") || data.hasPendingConnections())
        return fail("denied login");
    link->setChecked(false);
    auto *peer = start(open);
    if (!peer || !state(mainState, "已登录") || data.hasPendingConnections())
        return fail("login without automatic join");
    link->click();
    auto *aux = acceptOne(data);
    const auto reads = tofu::request(5) + tofu::request(12) + tofu::request(14);
    if (!expect(aux, reads) || !state(auxState, "TCP 已连接"))
        return fail("join after login");
    const auto info = QJsonDocument::fromJson(R"({"ControlType":"AIInfo","Index":73,"ObjectCount":1,
        "Object":{"01":{"Class":7,"Points":{"Left":10,"Top":11,"Right":30,"Bottom":32}}}})")
                          .object();
    aux->write(tofu::request(5, info));
    if (!until([&] { return state(auxState, "业务帧"); }))
        return fail("AIInfo");
    QSqlQuery check(store.db);
    if (!check.exec("SELECT source,frame FROM event WHERE kind='逐帧'") || !check.next() ||
        check.value(0).toString() != profile.ip || check.value(1).toString() != "73" || check.next())
        return fail("event persistence");
    check.finish();
    const auto frame = picture();
    if (frame.isEmpty() || aux->write(frame) != frame.size() ||
        !until([&] { return state(auxState, "已收到图像") && tofuPage->hasPreview(); }))
        return fail("JPEG display");
    link->click();
    if (!finished(aux) || !state(auxState, "未连接") || !state(mainState, "已登录") ||
        peer->state() != QAbstractSocket::ConnectedState || tofuPage->hasPreview())
        return fail("unbind data only");
    link->click();
    aux = acceptOne(data);
    if (!expect(aux, reads) || peer->bytesAvailable())
        return fail("rejoin or unexpected control command");
    peer->disconnectFromHost();
    if (!finished(aux) || !state(mainState, "连接中断") || !state(auxState, "未连接"))
        return fail("control loss");
    peer = start(open);
    aux = acceptOne(data);
    if (!peer || !expect(aux, reads) || !state(mainState, "已登录"))
        return fail("automatic join on new login");
    halt->click();
    if (!expect(peer, encode(0x0A02)) || !finished(peer) || !finished(aux) || !state(mainState, "已断开") ||
        !state(auxState, "未连接") || !open->isEnabled())
        return fail("stop all");
    link->click();
    link->click();
    QCoreApplication::processEvents();
    if (data.hasPendingConnections() || control.hasPendingConnections())
        return fail("stale login");

    // Drive the main window and its actual access dialog with the same loopback peers.
    auto *monitor = window.findChild<QToolButton *>("goto视频监控");
    auto *quick = window.findChild<QPushButton *>("quickAccess");
    auto *apply = window.findChild<QPushButton *>("monitorSetAI");
    auto *pip = window.findChild<QComboBox *>("monitorPip");
    auto *wiper = window.findChild<QSpinBox *>("monitorWiper");
    if (!monitor || !quick || !apply || !pip || !wiper)
        return fail("monitor controls missing");
    if (!clickVisible(monitor) || !quick->isVisible() || !quick->isEnabled() || apply->isEnabled())
        return fail("monitor entry state");
    if (!cancelDialog(window.findChild<QToolButton *>("newDevice"), "accessDialog") ||
        !cancelDialog(window.findChild<QPushButton *>("discover"), "discoveryDialog") ||
        store.profiles().size() != 1 || control.hasPendingConnections() || data.hasPendingConnections())
        return fail("add and discover should cancel without connecting or saving");
    auto *analyze = window.findChild<QPushButton *>("analyzeLive");
    auto *messages = window.findChild<QTableWidget *>("monitorMessages");
    if (!messages || !clickVisible(analyze) || analyze->isChecked() || !messages->item(0, 1) ||
        messages->item(0, 1)->text() != "请先在当前通道打开视频")
        return fail("local recognition without a video source");
    if (!clickVisible(window.findChild<QPushButton *>("openTofu")) || !tofuPage->isVisible() ||
        quick->isVisible() || !clickVisible(monitor) || !quick->isVisible() || tofuPage->isVisible())
        return fail("open 48M and return to monitor");
    bool accepted = false;
    QTimer::singleShot(20, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *ip = dialog->findChild<QLineEdit *>("accessIp");
        auto *name = dialog->findChild<QLineEdit *>("accessName");
        auto *id = dialog->findChild<QLineEdit *>("accessUser");
        auto *password = dialog->findChild<QLineEdit *>("accessPassword");
        auto *cp = dialog->findChild<QSpinBox *>("accessControlPort");
        auto *dp = dialog->findChild<QSpinBox *>("accessDataPort");
        auto *connect = dialog->findChild<QPushButton *>("accessConnect");
        if (dialog->objectName() != "accessDialog" || !ip || !name || !id || !password || !cp || !dp ||
            !connect || password->echoMode() != QLineEdit::Password)
            return dialog->reject();
        for (const auto *option :
             {"accessControl", "accessData", "accessRetry", "accessVideo", "accessSave"}) {
            auto *check = dialog->findChild<QCheckBox *>(option);
            const bool desired = QString(option) != "accessVideo" && QString(option) != "accessSave";
            if (!check || (check->isChecked() != desired && !clickVisible(check)) ||
                check->isChecked() != desired)
                return dialog->reject();
        }
        ip->setText(profile.ip);
        name->setText("Temporary connection");
        id->setText(account);
        password->setText(key);
        cp->setValue(profile.control);
        dp->setValue(profile.data);
        accepted = clickVisible(connect) && dialog->result() == QDialog::Accepted;
        if (!accepted)
            dialog->reject();
    });
    if (!clickVisible(quick) || !accepted || store.profiles().size() != 1 ||
        store.profiles().first().name != profile.name ||
        !QSettings().value("access/start").toString().isEmpty())
        return fail("temporary access dialog or unwanted persistence");

    QByteArray network;
    for (const auto &text : {profile.ip, QString("255.0.0.0"), QString("127.0.0.2")})
        network.append(char(text.size())).append(text.toLatin1());
    const QList<QPair<int, QByteArray>> monitorReads{{0x0B09, QByteArray(2, 0)},
                                                     {0x0B13, network},
                                                     {0x0B34, QByteArray(17, 0)},
                                                     {0x0B05, QByteArray::fromHex("000500")},
                                                     {0x0B20, QByteArray::fromHex("0010")},
                                                     {0x0D08, QByteArray::fromHex("00010000000700")},
                                                     {0x0B44, QByteArray::fromHex("0001")}};
    auto *preview = window.findChild<QToolButton *>("dataPreview");
    if (!preview || preview->isVisible())
        return fail("unexpected data thumbnail");
    const auto joinMonitor = [&] {
        peer = acceptOne(control);
        if (!expect(peer, login) || data.hasPendingConnections() || apply->isEnabled())
            return false;
        peer->write(encode(0x0A01, QByteArray(1, 0)));
        for (int code : {0x0E05, 0x0B1E}) {
            if (!expect(peer, encode(code)) || data.hasPendingConnections())
                return false;
            peer->write(example(code));
        }
        for (const auto &read : monitorReads) {
            if (!expect(peer, encode(read.first, read.first == 0x0D08 ? QByteArray(1, 1) : QByteArray())))
                return false;
            peer->write(encode(read.first, read.second));
        }
        aux = acceptOne(data);
        if (!expect(aux, reads) || !state(mainState, "已登录") || !state(auxState, "TCP 已连接") ||
            !until([&] {
                return apply->isEnabled() && pip->currentData().toInt() == 16 && wiper->value() == 1;
            }))
            return false;
        aux->write(frame);
        return until([&] {
                   return state(auxState, "已收到图像") && tofuPage->hasPreview() && preview->isVisible();
               }) &&
               !peer->bytesAvailable() && !aux->bytesAvailable() && !data.hasPendingConnections();
    };
    const auto loseControl = [&] {
        peer->abort();
        return finished(aux) && !apply->isEnabled() && !tofuPage->hasPreview() && !preview->isVisible() &&
               state(mainState, "连接中断");
    };
    if (!joinMonitor())
        return fail("monitor login, control readback or image");
    QString frameId;
    if (preview->icon().isNull() || !clickVisible(preview) || !tofuPage->isVisible() ||
        tofuPage->previewFrame(&frameId).size() != QSize(96, 64) || !frameId.startsWith("73 · 设备接收") ||
        !clickVisible(monitor) || !preview->isVisible() || !state(mainState, "已登录") ||
        !state(auxState, "已收到图像"))
        return fail("open 48M from live thumbnail and return with both connections intact");
    if (!loseControl())
        return fail("monitor loss");
    QElapsedTimer elapsed;
    elapsed.start();
    if (!joinMonitor() || elapsed.elapsed() < 1500)
        return fail("monitor automatic reconnect");
    if (!loseControl())
        return fail("monitor loss after reconnect");
    halt->click();
    QEventLoop cancellation;
    QTimer::singleShot(2550, &cancellation, &QEventLoop::quit);
    cancellation.exec();
    if (control.hasPendingConnections() || data.hasPendingConnections() || apply->isEnabled() ||
        tofuPage->hasPreview())
        return fail("stop all left a pending monitor retry");
    qInfo() << "PASS main-window access dialog, automatic control/data pairing, reconnect and cancellation";
    window.close();
    qInfo()
        << "PASS paired Workbench query, denial, authenticated join, AIInfo/SQLite, JPEG, unbind, loss, stop";
    return 0;
}
