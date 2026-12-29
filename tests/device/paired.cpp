// Exercise the real Workbench signal bindings against two loopback TCP peers.
#include "../callback_guard.h"
#include "desk/ConsoleStyle.h"
#include "desk/AlarmDefaults.h"
#include "desk/Fleet.h"
#include "desk/Workbench.h"
#include "control_peer.h"
#include "device/DevicePage.h"
#include "video/VideoPage.h"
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
    const bool control = bytes.startsWith(QByteArray::fromHex("eb90"));
    return peer && until([&] { return (control ? controlBytes(peer) : peer->bytesAvailable()) >= bytes.size(); }) &&
           peer->read(bytes.size()) == bytes;
}

bool checkControlInterleaving() {
    using namespace CameraWire;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    if (!server.listen(QHostAddress::LocalHost, 0))
        return false;
    QTcpSocket client;
    client.setProxy(QNetworkProxy::NoProxy);
    client.connectToHost(QHostAddress::LocalHost, server.serverPort());
    auto *peer = acceptOne(server);
    if (!peer || !until([&] { return client.state() == QAbstractSocket::ConnectedState; }))
        return false;
    const auto beat = encode(0x0A03, QByteArray::fromHex("000f"));
    const auto command = encode(0x0B29);
    client.write(beat.left(6));
    if (!until([&] { return peer->bytesAvailable() == 6; }) || controlBytes(peer) != 0 ||
        peer->bytesAvailable() != 6)
        return false;
    client.write(beat.mid(6) + beat + command);
    const auto ack = encode(0x0A03, QByteArray(1, 0));
    if (!expect(peer, command) || !until([&] { return client.bytesAvailable() >= 2 * ack.size(); }) ||
        client.readAll() != ack + ack)
        return false;
    // A different payload must remain visible to the protocol assertions.
    const auto other = encode(0x0A03, QByteArray::fromHex("000e"));
    client.write(other);
    return expect(peer, other) && !peer->bytesAvailable();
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

// Workbench, Qt controls and TCP, including a head (7) different from its lens (3).
bool operatePod(Workbench &window, QTcpSocket *peer) {
    auto *pod = window.findChild<QDialog *>("podSettings");
    auto *entry = window.findChild<QPushButton *>("cameraPod");
    auto *state = pod ? pod->findChild<QLabel *>("podStatus") : nullptr;
    auto *reverse = pod ? pod->findChild<QCheckBox *>("podReversed") : nullptr;
    if (!state || !reverse || !clickVisible(entry) || !pod->isVisible())
        return false;
    auto set = [&](const QString &name, const QString &input, const char *expected, int ack = 0,
                   bool yes = true) {
        auto *apply = pod->findChild<QPushButton *>("podSet" + name);
        if (auto *combo = pod->findChild<QComboBox *>("pod" + name))
            combo->setCurrentIndex(input.toInt());
        else if (auto *field = pod->findChild<QLineEdit *>("pod" + name))
            field->setText(input);
        else
            return false;
        bool replied = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            if (!box->text().contains("云台 7") || !box->text().contains("镜头 3"))
                return box->reject();
            replied = clickVisible(box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel));
        });
        timer.start(25);
        if (!clickVisible(apply) || replied != bool(expected))
            return false;
        if (!yes || !expected)
            return apply->isEnabled() && !controlBytes(peer);
        if (apply->isEnabled() || !expect(peer, CameraWire::encode(0x0D0C, QByteArray::fromHex(expected)))) {
            qWarning() << "Unexpected camera frame" << name << input << state->text();
            return false;
        }
        peer->write(CameraWire::encode(0x0D0C, QByteArray(1, char(ack))));
        return until([&] { return apply->isEnabled(); }) && state->text().contains(ack ? "未确认" : "已应答");
    };
    if (!set("Mode", "-1", nullptr) || !set("Mode", "0", "", 0, false) ||
        !set("Mode", "0", "07ff07130000001a") || !set("Mode", "1", "07ff07130100001b") ||
        !set("Ratio", "0", nullptr) || !set("Ratio", "655.36", nullptr) ||
        !set("Ratio", "3.25", "07ff07005f0145ac") || !set("Ratio", "2", "07ff07005f00c82e", 9))
        return false;
    const char *colors[] = {"03ff031500000018", "03ff031500010019", "03ff03150002001a", "03ff03150003001b"};
    const char *steps[] = {"03ff03160104001e", "03ff03160100001a", "03ff03160101001b", "03ff03160102001c",
                           "03ff03160103001d"};
    for (int i = 0; i < 5; ++i) {
        if ((i < 4 && !set("Color", QString::number(i), colors[i])) ||
            !set("Zoom", QString::number(i), steps[i]))
            return false;
    }
    if (!set("Heading", "360", nullptr) || !set("Pitch", "-90.1", nullptr) ||
        !set("Heading", "-10", "07ff07004b88b892") || !set("Heading", "0", "07ff07004b000052") ||
        !clickVisible(reverse) || !set("Heading", "10", "07ff07004b88b791") ||
        !set("Heading", "-10", "07ff07004b03e83d") || !set("Pitch", "0", "07ff07004d8ca080") ||
        !set("Pitch", "10", "07ff07004d88b894") || !set("Pitch", "-10", "07ff07004d03e83f"))
        return false;
    if (auto path = qEnvironmentVariable("TOFU6_POD_TEST"); !path.isEmpty() && !pod->grab().save(path))
        return false;
    return clickVisible(pod->findChild<QPushButton *>("podClose")) && !pod->isVisible() &&
           !controlBytes(peer);
}

bool tableTrial(DevicePage *controller, QTcpSocket *peer, int block) {
    using namespace CameraWire;
    auto *list = controller->findChild<QTabWidget *>();
    if (!list)
        return false;
    for (int i = 0; i < list->count(); ++i)
        if (list->tabText(i) == "倍率表更新")
            list->setCurrentIndex(i);
    auto get = [&](const QString &name) { return controller->findChild<QPushButton *>("lensTable" + name); };
    auto *chooser = get("Choose"), *upgrade = get("Upgrade"), *trial = get("Test"), *cancel = get("Cancel");
    auto *status = controller->findChild<QLabel *>("lensTableStatus");
    auto *sample = controller->findChild<QTableWidget *>("lensTablePreview");
    auto *kind = controller->findChild<QComboBox *>("lensTableType");
    if (!chooser || !upgrade || !trial || !cancel || !status || !sample || !kind || !chooser->isVisible() ||
        kind->count() != 5)
        return false;
    QTemporaryDir temp;
    QFile input(temp.filePath("table.txt"));
    if (!temp.isValid() || !input.open(QIODevice::WriteOnly))
        return false;
    input.write("010=00 03\n020=00 0A\n");
    input.close();
    kind->setCurrentIndex(block == 512 ? 0 : 4);
    QTimer dialog;
    dialog.setInterval(35);
    bool approve = false;
    QObject::connect(&dialog, &QTimer::timeout, [&] {
        auto *modal = QApplication::activeModalWidget();
        if (auto *pick = qobject_cast<QFileDialog *>(modal)) {
            if (pick->objectName() != "lensTablePicker")
                return pick->reject();
            pick->setDirectory(temp.path());
            pick->selectFile(input.fileName());
            if (auto *edit = pick->findChild<QLineEdit *>("fileNameEdit"))
                edit->setText(input.fileName());
            QMetaObject::invokeMethod(pick, "accept", Qt::DirectConnection);
            if (pick->isVisible())
                pick->reject();
        } else if (auto *box = qobject_cast<QMessageBox *>(modal)) {
            if (!box->text().contains("127.0.0.1") || !box->text().contains(QString::number(block)))
                return box->reject();
            box->button(approve ? QMessageBox::Yes : QMessageBox::Cancel)->click();
        }
    });
    dialog.start();
    if (!clickVisible(chooser) || sample->rowCount() != 2 || !sample->item(0, 0) ||
        sample->item(0, 0)->text() != (block == 512 ? "100" : "010") || !clickVisible(trial) ||
        !until([&] { return status->text().contains("模拟收发一致"); }) || !clickVisible(upgrade) ||
        controlBytes(peer)) {
        qWarning() << "table preparation" << status->text() << sample->rowCount() << upgrade->isEnabled();
        return false;
    }
    approve = true;
    const QByteArray offer = QByteArray(1, 9) + "127.0.0.1" + char(8) + "table.db" +
                             QByteArray::fromHex("15b3") + char(block == 512 ? 1 : 5);
    auto request = [&] {
        if (!clickVisible(upgrade) || !expect(peer, encode(0x0D0F, offer)) || upgrade->isEnabled()) {
            qWarning() << "offer error" << status->text();
            return false;
        }
        return true;
    };
    CallbackGuard callbackGuard;
    if (!callbackGuard.acquire() || !request())
        return false;
    peer->write(encode(0x0D0F, QByteArray(1, 7)));
    if (!until([&] { return upgrade->isEnabled(); }) || !status->text().contains("07") || !request())
        return false;
    peer->write(encode(0x0D0F, QByteArray(1, 0)));
    if (!until([&] { return status->text().contains("请求已应答"); }) || !clickVisible(cancel) ||
        !status->text().contains("取消") || !request())
        return false;
    peer->write(encode(0x0D0F, QByteArray(1, 0)));
    QTcpSocket device;
    device.setProxy(QNetworkProxy::NoProxy);
    device.connectToHost(QHostAddress::LocalHost, 5555);
    if (!until([&] { return device.state() == QAbstractSocket::ConnectedState; }))
        return false;
    QByteArray received;
    int length = -1;
    for (int seq = 1; seq < 1024; ++seq) {
        device.write("R", 1);
        const int size = length < 0 ? block : qMin<int>(block, length - received.size());
        if (!until([&] { return device.bytesAvailable() >= 8 + size; }))
            return false;
        const auto frame = device.read(8 + size);
        if (!frame.startsWith(QByteArray::fromHex("00000003")) ||
            qFromBigEndian<quint32>(frame.constData() + 4) != quint32(seq))
            return false;
        received += frame.mid(8);
        if (seq == 1) {
            if (!received.startsWith("SQLite format 3"))
                return false;
            const int pages = int(qFromBigEndian<quint32>(received.constData() + 28));
            int pageSize = number(received, 16);
            if (pageSize == 1)
                pageSize = 65536;
            if (pages < 1 || pages > 128 || pageSize < 512)
                return false;
            length = pages * pageSize;
        }
        if (!size)
            break;
    }
    if (received.size() != length || !received.contains("lsp_focus") || controlBytes(peer))
        return false;
    QElapsedTimer done;
    done.start();
    if (device.write("R", 1) != 1)
        return false;
    // The simulated receiver closes first so the next table can still use port 5555.
    device.disconnectFromHost();
    if (!expect(peer, encode(0x0D10)) || done.elapsed() < 190 || cancel->isEnabled())
        return false;
    peer->write(encode(0x0D10, QByteArray(1, 0)));
    if (!until([&] { return status->text().contains("设备已应答") && upgrade->isEnabled(); }))
        return false;
    if (auto path = qEnvironmentVariable("TOFU6_TABLE_TEST"); !path.isEmpty())
        controller->grab().save(path + QString::number(block) + ".png");
    kind->setCurrentIndex(2);
    qInfo() << "PASS table conversion, cancellation, negative status, callback, empty final block and 0D10"
            << block;
    return !trial->isEnabled() && !upgrade->isEnabled() && !controlBytes(peer);
}

// A one-part 48M JPEG with the same index as the AIInfo payload.
QByteArray picture(const QColor &background = QColor(80, 170, 110)) {
    QImage img(96, 64, QImage::Format_RGB32);
    img.fill(background);
    QPainter painter(&img);
    painter.setPen(QPen(QColor("#f6f7ff"), 2));
    painter.drawRect(18, 14, 59, 35);
    painter.drawLine(41, 32, 54, 32);
    painter.drawLine(48, 25, 48, 39);
    painter.end();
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
    {
        QSettings previous(scratch.filePath("previous.ini"), QSettings::IniFormat);
        clientDefaults::initializeAlarmSource(previous, false);
        if (!previous.allKeys().isEmpty())
            return 1;
        previous.setValue("video/alarmPhoto", true);
        clientDefaults::initializeAlarmSource(previous, true);
        if (previous.contains("desktop/imageAlarmStyle"))
            return 1;
        previous.setValue("desktop/imageAlarmStyle", 0);
        clientDefaults::initializeAlarmSource(previous, true);
        if (previous.value("desktop/imageAlarmStyle").toInt() != 0)
            return 1;
        QSettings fresh;
        clientDefaults::initializeAlarmSource(fresh, true);
    }
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    if (!checkControlInterleaving()) {
        qCritical() << "Fragmented heartbeat, two replies or control payload mismatch";
        return 1;
    }
    qInfo() << "PASS fragmented and coalesced heartbeats preserve control payloads";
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
    if (!check.exec("SELECT source,frame,channel FROM event WHERE kind='逐帧'") || !check.next() ||
        check.value(0).toString() != profile.ip || check.value(1).toString() != "73" ||
        check.value(2).toInt() != 0 || check.next())
        return fail("event persistence");
    check.finish();
    const auto frame = picture();
    if (frame.isEmpty() || aux->write(frame) != frame.size() ||
        !until([&] { return state(auxState, "已收到图像") && tofuPage->hasPreview(); }))
        return fail("JPEG display");
    {
        auto *display = window.findChild<QComboBox *>("desktop/alarmDisplay");
        if (!display || display->currentData().toInt() != 0 || display->findData(-1) < 0)
            return fail("original current-channel alarm display default");
        auto *style = window.findChild<QComboBox *>("desktop/imageAlarmStyle");
        auto *save = window.findChild<QCheckBox *>("desktop/videoAlarmPhoto");
        auto *alerts = window.findChild<QTableWidget *>("monitorAlarms");
        const QString folder = scratch.filePath("alarms");
        QSettings().setValue("media/alarmPhoto", folder);
        auto *photoGap = window.findChild<QSpinBox *>("desktop/alarmPhotoGap");
        auto *movie = window.findChild<QCheckBox *>("videoAlarmMovie");
#ifdef Q_OS_WIN
        constexpr int expectedStyle = 1;
#else
        constexpr int expectedStyle = 0;
#endif
        if (!style || !save || !movie || !alerts || !photoGap || style->currentIndex() != expectedStyle ||
            save->isChecked() || movie->isChecked())
            return fail("alarm defaults");
        style->setCurrentIndex(0);
        qInfo() << "PASS alarm source defaults, existing settings preserved and capture disabled";
        photoGap->setValue(5);
        int count = alerts->rowCount();
        auto *controller = window.findChild<DevicePage *>();
        controller->alarm(profile.ip);
        if (alerts->rowCount() != count ||
            !check.exec("SELECT channel FROM event WHERE kind='告警' ORDER BY id DESC LIMIT 1") ||
            !check.next() || check.value(0).toInt() != 0)
            return fail("unbound alarm stored but hidden in current channel view");
        check.finish();
        display->setCurrentIndex(display->findData(-1));
        controller->alarm(profile.ip);
        if (alerts->rowCount() != ++count)
            return fail("private alarm notification");
        style->setCurrentIndex(1);
        controller->alarm(profile.ip);
        if (alerts->rowCount() != count)
            return fail("JSON mode duplicated legacy alarm");
        save->click();
        if (!expect(aux, tofu::request(9, {{"ControlType", "ImageUpload"}, {"Upload", 1}})))
            return fail("JSON alarm subscription");
        const QByteArray jpg = frame.mid(25, frame.size() - 29);
        const auto packet = [](const QByteArray &image) {
            QByteArray bytes(15, 0);
            bytes.replace(0, 3, QByteArray::fromHex("eb9204"));
            qToBigEndian<quint32>(image.size(), bytes.data() + 3);
            bytes[7] = 33;
            quint8 sum = 0;
            for (int i = 0; i < 7; ++i)
                sum += quint8(bytes[i]);
            return bytes + image + char(sum) + QByteArray::fromHex("fb92");
        };
        const QByteArray alarm = packet(jpg);
        aux->write(alarm.chopped(1));
        aux->flush();
        QEventLoop pause;
        QTimer::singleShot(25, &pause, &QEventLoop::quit);
        pause.exec();
        if (QDir(folder).exists() || alerts->rowCount() != count)
            return fail("incomplete alarm image was used");
        aux->write(alarm.right(1) + alarm);
        if (!until([&] { return alerts->rowCount() == count + 2; }))
            return fail("alarm event routing");
        const auto files = QDir(folder).entryList({"*.jpg"}, QDir::Files);
        if (files.size() != 1 || alerts->item(0, 1)->icon().isNull())
            return fail("alarm image interval and thumbnail");
        QFile original(QDir(folder).filePath(files.first()));
        if (!original.open(QIODevice::ReadOnly) || original.readAll() != jpg)
            return fail("uploaded JPEG was altered");
        if (!check.exec("SELECT data FROM event WHERE kind='告警' ORDER BY id DESC LIMIT 1") ||
            !check.next() || !check.value(0).toByteArray().contains("Alarm8089"))
            return fail("wrong alarm protocol recorded");
        check.finish();
        auto button = [&](const QString &id) { return window.findChild<QAbstractButton *>(id); };
        auto *viewer = window.findChild<QDialog *>("alarmImageWindow");
        auto *canvas = window.findChild<QWidget *>("alarmImageCanvas");
        if (!viewer || !canvas || !clickVisible(button("goto视频监控")))
            return fail("alarm viewer and monitor entry");
        if (!clickVisible(button("showAlerts")) || !alerts->isVisible())
            return fail("alarm list tab");
        if (!clickVisible(button("alarmFollowLatest")) || !viewer->isVisible())
            return fail("open newest alarm image");
        auto id = [&](int row) { return alerts->item(row, 0)->data(Qt::UserRole).toLongLong(); };
        auto shown = [&] { return viewer->property("eventId").toLongLong(); };
        const auto first = id(0);
        if (!first || !viewer->property("following").toBool() || shown() != first)
            return fail("wrong initial alarm image");
        const auto red = picture(QColor(196, 72, 53));
        aux->write(packet(red.mid(25, red.size() - 29)));
        if (!until([&] { return shown() > first; }) || shown() != id(0))
            return fail("follow incoming image");
        const auto fixed = shown();
        const auto snapshot = canvas->grab().toImage();
        alerts->scrollToTop();
        QApplication::processEvents();
        auto *viewport = alerts->viewport();
        const QPoint local =
            alerts->visualItemRect(alerts->item(0, 1)).intersected(viewport->rect()).center();
        if (alerts->itemAt(local) != alerts->item(0, 1))
            return fail("alarm thumbnail not visible");
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick,
                          QEvent::MouseButtonRelease}) {
            QMouseEvent mouse(type, local, viewport->mapToGlobal(local), Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                              Qt::NoModifier);
            QApplication::sendEvent(viewport, &mouse);
        }
        if (!viewer->isVisible() || viewer->property("following").toBool() || shown() != fixed)
            return fail("double-click locks the selected alarm image");
        aux->write(alarm);
        if (!until([&] { return id(0) > fixed; }) || shown() != fixed || snapshot != canvas->grab().toImage())
            return fail("incoming image replaced a pinned image");
        if (auto path = qEnvironmentVariable("TOFU6_ALARM_TEST"); !path.isEmpty()) {
            if (!QDir().mkpath(path) || !window.grab().save(path + "/alarm-list.png") ||
                !viewer->grab().save(path + "/alarm-view.png"))
                return fail("save alarm viewer evidence");
        }
        if (!clickVisible(button("alarmFollowLatest")) || shown() != id(0) ||
            snapshot == canvas->grab().toImage())
            return fail("return to newest alarm image");
        if (!clickVisible(button("alarmOpenEvent")) || viewer->isVisible())
            return fail("open selected alarm event");
        auto *journal = window.findChild<QWidget *>("journalEvents");
        auto *table = journal ? journal->findChild<QTableWidget *>("journalTable") : nullptr;
        if (!table || !table->isVisible() || table->currentRow() < 0 ||
            table->item(table->currentRow(), 0)->data(Qt::UserRole).toLongLong() != fixed)
            return fail("wrong selected event after live updates");
        if (!clickVisible(button("goto视频监控")) || !clickVisible(button("showMessages")))
            return fail("return from alert to monitor messages");
        qInfo()
            << "PASS visible alarm list, image follow, thumbnail double-click, pinned pixels and event id";
        auto stored = [&]() -> qint64 {
            QSqlQuery query(store.db);
            return query.exec("SELECT COUNT(*) FROM event WHERE kind='告警'") && query.next()
                       ? query.value(0).toLongLong()
                       : -1;
        };
        const auto before = stored(), newest = id(0);
        // Simulate a single decoder callback burst so the six-entry queue is
        // tested independently of the TCP stack's choice of packet splits.
        tofuPage->alarmImage("127.0.0.2", profile.data, jpg);
        tofuPage->alarmImage(profile.ip, profile.control, jpg);
        tofuPage->alarmImage(profile.ip, profile.data, QByteArray("bad"));
        if (before < 0 || stored() != before)
            return fail("stale or malformed upload");
        for (int i = 0; i < 8; ++i)
            tofuPage->alarmImage(profile.ip, profile.data, jpg);
        if (stored() != before + 8 || id(0) != newest || !until([&] { return id(0) == newest + 8; }) ||
            id(5) != newest + 3 || id(6) != newest || viewer->isVisible())
            return fail("display queue overflow affected alarm storage or ordering");
        display->setCurrentIndex(display->findData(5));
        tofuPage->alarmImage(profile.ip, profile.data, jpg);
        tofuPage->alarmImage(profile.ip, profile.data, jpg);
        if (!until([&] { return id(0) == newest + 9; }) || stored() != before + 10)
            return fail("display interval blocked stored event");
        display->setCurrentIndex(display->findData(0));
        tofuPage->alarmImage(profile.ip, profile.data, jpg);
        if (stored() != before + 11 || id(0) != newest + 9)
            return fail("unbound upload at current channel only");
        qInfo() << "PASS alarm source guard, queue overflow, independent storage and display throttling";
        // One TCP write with two complete uploads. Neither the current-channel display filter nor
        // the 200 ms preview threshold should suppress an incoming image when the save gap is zero.
        const auto previousFiles = QDir(folder).entryList({"*.jpg"}, QDir::Files);
        const auto redJpeg = red.mid(25, red.size() - 29);
        photoGap->setValue(0);
        const auto burst = packet(redJpeg) + alarm;
        if (QSettings().value("desktop/alarmPhotoGap").toInt() != 0 || redJpeg == jpg ||
            aux->write(burst) != burst.size() || !until([&] { return stored() == before + 13; }))
            return fail("two zero-gap alarm uploads");
        auto newFiles = QDir(folder).entryList({"*.jpg"}, QDir::Files);
        for (const auto &name : previousFiles)
            if (!newFiles.removeOne(name))
                return fail("an earlier alarm image disappeared");
        if (newFiles.size() != 2 || id(0) != newest + 9)
            return fail("zero gap lost an upload or bypassed the display filter");
        QList<QByteArray> expectedImages{redJpeg, jpg};
        for (const auto &name : newFiles) {
            QFile saved(QDir(folder).filePath(name));
            if (!saved.open(QIODevice::ReadOnly) || !expectedImages.removeOne(saved.readAll()))
                return fail("zero-gap alarm JPEG mismatch");
        }
        photoGap->setValue(5);
        tofuPage->alarmImage(profile.ip, profile.data, jpg);
        if (stored() != before + 14 ||
            QDir(folder).entryList({"*.jpg"}, QDir::Files).size() != previousFiles.size() + 2)
            return fail("restored alarm interval should only suppress file writes");
        qInfo() << "PASS zero-gap EB9204 saved both original JPEGs, restored five seconds, retained events";
        style->setCurrentIndex(0);
        save->click();
        display->setCurrentIndex(display->findData(0));
        QSettings().remove("media/alarmPhoto");
        QSettings().remove("desktop/alarmPhotoGap");
        if (aux->bytesAvailable())
            return fail("unexpected device command on disabling alarm subscription");
        qInfo() << "PASS 8888 / 8089 alarm separation, subscription, split, JPEG identity, throttle and "
                   "event source";
    }
    link->click();
    if (!finished(aux) || !state(auxState, "未连接") || !state(mainState, "已登录") ||
        peer->state() != QAbstractSocket::ConnectedState || tofuPage->hasPreview())
        return fail("unbind data only");
    link->click();
    aux = acceptOne(data);
    if (!expect(aux, reads) || controlBytes(peer))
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
    auto *video = window.findChild<VideoPage *>();
    auto *controller = window.findChild<DevicePage *>();
    if (!video || !controller)
        return fail("monitor pages");
#ifdef Q_OS_WIN
    auto *settings = window.findChild<QAbstractButton *>("monitorParameters");
    auto settingsWindow = [&] { return window.findChild<QDialog *>("monitorSettingsWindow"); };
    // Supply a selected preview address without creating a control session.
    controller->setMonitorTarget(profile.ip);
    if (!clickVisible(settings) || !settingsWindow() || settingsWindow()->isAncestorOf(controller) ||
        !settingsWindow()->findChild<QScrollArea *>("monitorSettingsCatalog") ||
        settingsWindow()->findChild<QPushButton *>("deviceWriteItem") || !settingsWindow()->close() ||
        settingsWindow() || control.hasPendingConnections() || data.hasPendingConnections())
        return fail("preview-only settings must not connect or expose a previous session");
    controller->setMonitorTarget({});
    qInfo() << "PASS Windows preview-only monitor settings show catalog without borrowing controls";
#endif
    const auto channel = video->selectedChannel();
    bool dropChecked = false;
    QTimer::singleShot(20, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *ip = dialog->findChild<QLineEdit *>("accessIp");
        auto *stream = dialog->findChild<QCheckBox *>("accessVideo");
        auto *credential = dialog->findChild<QLineEdit *>("accessPassword");
        dropChecked = dialog->objectName() == "accessDialog" && ip && ip->text() == profile.ip && stream &&
                      stream->isChecked() && credential && credential->text().isEmpty();
        dialog->reject();
    });
    video->deviceDropped(2, store.profiles().first().id);
    if (!dropChecked || video->selectedChannel() != channel || control.hasPendingConnections() ||
        data.hasPendingConnections())
        return fail("device tree drop cancelled");
#ifdef Q_OS_WIN
    for (int expected : {0, 1}) {
        bool matches = false;
        QTimer::singleShot(30, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *box = dialog->findChild<QComboBox *>("accessStream");
            matches = dialog->objectName() == "accessDialog" && box && box->currentIndex() == expected;
            dialog->reject();
        });
        video->deviceDropped(2, store.profiles().first().id, expected);
        if (!matches || video->selectedChannel() != channel || control.hasPendingConnections() ||
            data.hasPendingConnections())
            return fail("explicit tree stream drop must preselect without connecting on cancel");
    }
    qInfo() << "PASS Windows stream drop dialog honors both choices without connecting on cancel";
#endif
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
                                                     {0x0D08, QByteArray::fromHex("00010000003700")},
                                                     {0x0B44, QByteArray::fromHex("0001")}};
    auto *preview = window.findChild<QToolButton *>("dataPreview");
    if (!preview || preview->isVisible())
        return fail("unexpected data thumbnail");
    int joins = 0;
    const auto joinMonitor = [&](bool fromTofu = false) {
        ++joins;
        peer = acceptOne(control);
        if (!expect(peer, login) || data.hasPendingConnections() || apply->isEnabled())
            return false;
        peer->write(encode(0x0A01, QByteArray(1, 0)));
        for (int code : {0x0E05, 0x0B1E}) {
            if (!expect(peer, encode(code)) || data.hasPendingConnections())
                return false;
            if (code == 0x0E05 && joins > 1) {
                auto version = example(code).mid(9, 51);
                version.replace(1, 7, "2.0.2.4");
                peer->write(encode(code, version));
            } else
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
                if (fromTofu)
                    return !apply->isEnabled() && tofuPage->isVisible();
                return apply->isEnabled() && pip->currentData().toInt() == 16 && wiper->value() == 1;
            }))
            return false;
        aux->write(frame);
        return until([&] {
                   return state(auxState, "已收到图像") && tofuPage->hasPreview() &&
                          (fromTofu ? tofuPage->isVisible() : preview->isVisible());
               }) &&
               !controlBytes(peer) && !aux->bytesAvailable() && !data.hasPendingConnections();
    };
    const auto loseControl = [&] {
        peer->abort();
        return finished(aux) && !apply->isEnabled() && !tofuPage->hasPreview() && !preview->isVisible() &&
               state(mainState, "连接中断");
    };
    if (!joinMonitor())
        return fail("monitor login, control readback or image");
#ifdef Q_OS_WIN
    {
        auto *home = controller->parentWidget();
        if (!clickVisible(settings) || !settingsWindow())
            return fail("monitor settings dialog did not open");
        auto *dialog = settingsWindow();
        auto *catalog = controller->findChild<QListWidget *>("deviceCatalog");
        auto *views = dialog->findChild<QTabWidget *>("monitorSettingsViews");
        auto *summary = dialog->findChild<QScrollArea *>("monitorSettingsCatalog");
        if (!dialog->isVisible() || dialog->isModal() || !quick->isVisible() || !preview->isVisible() ||
            !dialog->isAncestorOf(controller) || !catalog || !views || !summary || !summary->isVisible() ||
            views->currentIndex() != 0 || open->isVisible() ||
            !clickVisible(settings) || settingsWindow() != dialog || control.hasPendingConnections() ||
            data.hasPendingConnections() || controlBytes(peer))
            return fail("monitor settings must reuse the active session and stay modeless");
        dialog->resize(1190, 740);
        QCoreApplication::processEvents();
        if (summary->findChildren<QGroupBox *>().size() != 4 || summary->horizontalScrollBar()->maximum())
            return fail("monitor settings columns");
        for (const auto &item : CameraWire::catalog()) {
            const auto id = CameraWire::hex(item.code, 4);
            auto *link = summary->findChild<QPushButton *>("monitorParameter" + id);
            auto *reading = summary->findChild<QLabel *>("monitorValue" + id);
            if (!link || !reading || reading->text().isEmpty() ||
                (item.code == 0x0B13 && !reading->text().contains(profile.ip)) ||
                (item.code == 0x0B09 && reading->text().contains("中心")) ||
                (item.code == 0x0B0D && reading->text() != "未读取"))
                return fail("monitor configuration must display only actual replies");
        }
        if (auto path = qEnvironmentVariable("TOFU6_SETTINGS_TEST"); !path.isEmpty() && !dialog->grab().save(path))
            return fail("save monitor settings capture");
        for (const auto &item : CameraWire::catalog()) {
            auto *link = summary->findChild<QPushButton *>("monitorParameter" + CameraWire::hex(item.code, 4));
            if (!clickVisible(link) || views->currentIndex() != 1 || !catalog->isVisible() || open->isVisible() ||
                catalog->currentItem()->data(Qt::UserRole).toInt() != item.code || controlBytes(peer))
                return fail("monitor configuration links must select without sending");
            views->setCurrentIndex(0);
        }
        dialog->resize(610, 460);
        QCoreApplication::processEvents();
        if (summary->horizontalScrollBar()->maximum() || !summary->verticalScrollBar()->maximum())
            return fail("monitor settings compact reflow");
        qInfo() << "PASS Windows monitor configuration four columns, 23 reply groups and no implicit queries";
        if (!dialog->close() || settingsWindow() || controller->parentWidget() != home ||
            controller->isVisible() || !apply->isEnabled() || !tofuPage->hasPreview() || controlBytes(peer))
            return fail("closing monitor settings must restore the page without stopping preview");
        if (!clickVisible(settings) || !settingsWindow())
            return fail("reopen monitor settings");
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(settingsWindow(), &escape);
        if (settingsWindow() || controller->parentWidget() != home || controlBytes(peer))
            return fail("escape monitor settings");
        qInfo() << "PASS Windows modeless monitor settings reuse login, close, reopen and Escape";
    }
#endif
    Profile denied = store.profiles().first();
    denied.ip = "127.0.0.2";
    const int oldMask = store.permissions;
    store.permissions = 1;
#ifdef Q_OS_WIN
    if (!clickVisible(settings) || settingsWindow() || !quick->isVisible())
        return fail("monitor settings permission");
#endif
    for (int destination : {0, 1, 4, 5})
        fleet->selected(denied, destination);
    store.permissions = oldMask;
    QCoreApplication::processEvents();
    if (!apply->isEnabled() || !preview->isVisible() || !tofuPage->hasPreview() ||
        peer->state() != QTcpSocket::ConnectedState || aux->state() != QTcpSocket::ConnectedState)
        return fail("denied page changed the live pairing");
    qInfo() << "PASS denied page leaves control, preview and data connection intact";
    aux->write(tofu::request(5, info));
    if (!until([&] {
            QSqlQuery query(store.db);
            return query.exec("SELECT channel FROM event WHERE kind='逐帧' ORDER BY id DESC LIMIT 1") &&
                   query.next() && query.value(0).toInt() == channel;
        }))
        return fail("joined AIInfo channel");
    controller->alarm(profile.ip);
    if (!check.exec("SELECT channel FROM event WHERE kind='告警' ORDER BY id DESC LIMIT 1") ||
        !check.next() || check.value(0).toInt() != channel)
        return fail("joined 8888 alarm channel");
    check.finish();
    qInfo() << "PASS event channel follows joined control and AIInfo session, standalone remains unknown";
    {
        auto *alerts = window.findChild<QTableWidget *>("monitorAlarms");
        auto *style = window.findChild<QComboBox *>("desktop/imageAlarmStyle");
        const auto jpeg = frame.mid(25, frame.size() - 29);
        style->setCurrentIndex(1);
        const auto last = alerts->item(0, 0)->data(Qt::UserRole);
#ifdef Q_OS_WIN
        if (!clickVisible(settings) || !settingsWindow())
            return fail("settings before channel switch");
#endif
        tofuPage->alarmImage(profile.ip, profile.data, jpeg);
        video->selectChannel(channel == 1 ? 2 : 1);
#ifdef Q_OS_WIN
        if (settingsWindow() || controller->isVisible() || controlBytes(peer))
            return fail("changing monitor channel must dismiss settings");
        qInfo() << "PASS Windows monitor settings respect permissions and close on channel switch";
#endif
        tofuPage->alarmImage(profile.ip, profile.data, jpeg);
        QEventLoop loop;
        QTimer::singleShot(35, &loop, &QEventLoop::quit);
        loop.exec();
        if (alerts->item(0, 0)->data(Qt::UserRole) != last)
            return fail("current-channel change did not discard stale display");
        video->selectChannel(channel);
        tofuPage->alarmImage(profile.ip, profile.data, jpeg);
        if (!until([&] { return alerts->item(0, 0)->data(Qt::UserRole) != last; }) ||
            alerts->item(0, 1)->icon().isNull())
            return fail("current-channel image missing after reselection");
        style->setCurrentIndex(0);
        qInfo() << "PASS current channel rejects stale images and resumes on reselection";
    }
    video->showStatistics();
    if (!clickVisible(window.findChild<QPushButton *>("statisticsReadDevice")))
        return fail("statistics device action");
    auto *history = tofuPage->findChild<QDialog *>("tofuHistory");
    auto *fetch = history ? history->findChild<QPushButton *>("tofuHistoryRead") : nullptr;
    if (!fetch || !fetch->isEnabled() || !fetch->isVisible())
        return fail("joined device history dialog");
    history->close();
    if (!clickVisible(monitor) || !apply->isEnabled() || !preview->isVisible() || aux->bytesAvailable() ||
        controlBytes(peer))
        return fail("device history entered without issuing commands");
    qInfo() << "PASS joined history dialog uses the current paired session and waits for explicit read";
    // The decoder drops identical retransmissions. Require a new frame instead
    // of accepting an old status label or depending on the speed of the GUI.
    const auto freshPreview = [&](const QColor &color) {
        const auto bytes = picture(color);
        bool received = false;
        QObject observer;
        QObject::connect(tofuPage, &TofuPage::framesReceived, &observer, [&](quint64) { received = true; });
        return !bytes.isEmpty() && aux->write(bytes) == bytes.size() &&
               until([&] { return received && state(auxState, "已收到图像") && state(mainState, "已登录"); });
    };
    if (!freshPreview(QColor(45, 96, 205)))
        return fail("resume preview after event");
    QString frameId;
    if (preview->icon().isNull() || !clickVisible(preview) || !tofuPage->isVisible() ||
        tofuPage->previewFrame(&frameId).size() != QSize(96, 64) || !frameId.startsWith("73 · 设备接收") ||
        !clickVisible(monitor) || !preview->isVisible() || !state(mainState, "已登录") ||
        !state(auxState, "已收到图像"))
        return fail("open 48M from live thumbnail and return with both connections intact");
    if (!clickVisible(preview))
        return fail("48M parameter shortcut");
    tofuPage->thresholdDetailsRequested("127.0.0.2");
    if (!tofuPage->isVisible())
        return fail("48M stale parameter shortcut");
    tofuPage->thresholdDetailsRequested(profile.ip);
    bool selectedThreshold = false;
    for (auto *list : controller->findChildren<QListWidget *>())
        if (list->isVisible() && list->currentItem() &&
            list->currentItem()->data(Qt::UserRole).toInt() == 0x0B34)
            selectedThreshold = true;
    if (!selectedThreshold)
        return fail("48M address-matched 0B34 shortcut");
    if (!tableTrial(controller, peer, 512))
        return fail("512 byte table transfer");
    if (!clickVisible(monitor) || controlBytes(peer))
        return fail("return to monitor after table transfer");
    if (!operatePod(window, peer))
        return fail("pod choices or device reply");
    qInfo() << "PASS pod work modes, four palettes, five digital zooms, ratio, pitch, heading, rejection and "
               "cancel";
    // Table and pod checks can outlast the preview's freshness window. Establish
    // a live pair again before testing the effect of a different device's update.
    if (!freshPreview(QColor(200, 30, 40)))
        return fail("refresh paired preview before other device update");
    controller->networkRestartRequested("127.0.0.2");
    if (!state(mainState, "已登录") || !state(auxState, "已收到图像"))
        return fail("other device network update interrupted this pair");
    auto *tabs = tofuPage->findChild<QTabWidget *>("tofuPages");
    auto *restart = tofuPage->findChild<QPushButton *>("tofuRestart");
    auto *countdown = tofuPage->findChild<QTimer *>("tofuRestartCountdown");
    QElapsedTimer rebootClock;
    auto reboot = [&] {
        if (!tabs || !countdown || !clickVisible(preview))
            return false;
        tabs->setCurrentIndex(1);
        if (!restart || !restart->isVisible() || !restart->isEnabled())
            return false;
        bool approved = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box || !box->isVisible())
                return;
            auto *option = box->findChild<QCheckBox *>("tofuRestartReconnect");
            if (!option || !option->isChecked() || !box->text().contains(profile.ip))
                return box->reject();
            if (box->button(QMessageBox::Yes)->isVisible()) {
                timer.stop();
                approved = clickVisible(box->button(QMessageBox::Yes));
            }
        });
        timer.start(20);
        restart->click();
        timer.stop();
        if (!approved || !expect(peer, encode(0x0E04)))
            return false;
        rebootClock.start();
        peer->write(encode(0x0E04, QByteArray(1, 0)));
        // The pair may have sent a final heartbeat before the restart ACK.
        // Once both ends close, require an empty queue apart from those exact frames.
        if (!until([&] { return peer->state() == QAbstractSocket::UnconnectedState &&
                                aux->state() == QAbstractSocket::UnconnectedState; }))
            return false;
        const auto controlBeat = encode(0x0A03, QByteArray::fromHex("000f"));
        const auto dataBeat = tofu::request(17);
        while (peer->peek(controlBeat.size()) == controlBeat)
            peer->read(controlBeat.size());
        while (aux->peek(dataBeat.size()) == dataBeat)
            aux->read(dataBeat.size());
        return !peer->bytesAvailable() && !aux->bytesAvailable() && countdown->isActive() &&
               clickVisible(monitor) && !preview->isVisible() && !control.hasPendingConnections() &&
               !data.hasPendingConnections();
    };
    if (!reboot())
        return fail("reboot submitted from paired 48M window");
    // Teardown and switching the view already consumed part of the 10 s countdown.
    QEventLoop waiting;
    const int remaining = int(qMax<qint64>(0, 9100 - rebootClock.elapsed()));
    QTimer::singleShot(remaining, Qt::PreciseTimer, &waiting, &QEventLoop::quit);
    waiting.exec();
    if (control.hasPendingConnections() || data.hasPendingConnections() || !countdown->isActive())
        return fail("premature reboot retry");
    if (!until([&] { return control.hasPendingConnections(); }) || rebootClock.elapsed() < 9700 ||
        !joinMonitor() || countdown->isActive())
        return fail("one authenticated rejoin after reboot");
    qInfo() << "PASS tree drop cancel, reboot, ten-second delay, fresh login and paired query only";
    if (!clickVisible(preview))
        return fail("second firmware entry");
    tofuPage->thresholdDetailsRequested(profile.ip);
    if (!tableTrial(controller, peer, 1024) || !clickVisible(monitor))
        return fail("1024 byte table transfer");
    QElapsedTimer elapsed;
    elapsed.start();
    if (!loseControl())
        return fail("monitor loss");
    if (!until([&] { return control.hasPendingConnections(); }) || elapsed.elapsed() < 1500 ||
        !joinMonitor())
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
    fleet->selected(store.profiles().first(), 0);
    link->setChecked(true);
    peer = start(open);
    aux = acceptOne(data);
    if (!peer || !expect(aux, reads) || !clickVisible(monitor))
        return fail("manual login for reboot cancellation");
    aux->write(frame);
    if (!until([&] { return preview->isVisible(); }) || !reboot())
        return fail("manual restart");
    bool prompted = false;
    QTimer prompt;
    prompt.setInterval(20);
    QObject::connect(&prompt, &QTimer::timeout, [&] {
        auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        prompted = dialog->objectName() == "restartPassword" &&
                   dialog->textEchoMode() == QLineEdit::Password && dialog->textValue().isEmpty();
        dialog->reject();
    });
    prompt.start();
    for (int i = 0; i < 10 && countdown->isActive(); ++i)
        QMetaObject::invokeMethod(countdown, "timeout", Qt::DirectConnection);
    prompt.stop();
    QCoreApplication::processEvents();
    if (!prompted || countdown->isActive() || control.hasPendingConnections() || data.hasPendingConnections())
        return fail("manual reboot reused secret or ignored cancellation");
    qInfo() << "PASS manual restart asks for a new password, cancelling initiates no connection";
    qInfo() << "PASS main-window access dialog, automatic control/data pairing, reconnect and cancellation";
    fleet->selected(store.profiles().first(), 0);
    link->setChecked(true);
    peer = start(open);
    aux = acceptOne(data);
    if (!peer || !expect(aux, reads))
        return fail("profile invalidation setup");
    Profile changed = store.profiles().first();
    changed.note = "free text";
    if (!store.save(changed) || peer->state() != QTcpSocket::ConnectedState ||
        aux->state() != QTcpSocket::ConnectedState)
        return fail("note edit closed live pairing");
    changed.ipcType = "AI-Camera";
    if (!store.save(changed) || !expect(peer, encode(0x0A02)) || !finished(peer) || !finished(aux) ||
        control.hasPendingConnections() || data.hasPendingConnections())
        return fail("device type edit kept old connection");
    qInfo() << "PASS profile edits disconnect stale sessions, metadata alone preserves pairing";
    // Start from the 48M tab with both ports set to this temporary fixture.
    // Neither dialog may connect until the credential step has been accepted.
    fleet->selected(store.profiles().first(), 1);
    QApplication::processEvents();
    auto *pairAction = tofuPage->findChild<QAbstractButton *>("tofuPair");
    auto *pairInfo = tofuPage->findChild<QLabel *>("tofuConnectionNote");
    if (!pairAction || !pairInfo || !pairAction->isVisible() || !pairAction->isEnabled())
        return fail("48M pair action unavailable");
    auto connectPair = [&](int action) {
        const int permissions = store.permissions;
        int stage = 0;
        bool good = true;
        QTimer answer;
        QObject::connect(&answer, &QTimer::timeout, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            good &= !control.hasPendingConnections() && !data.hasPendingConnections();
            if (stage == 0 && dialog->objectName() == "tofuPairDialog") {
                auto *h = dialog->findChild<QLineEdit *>("tofuPairHost");
                auto *cp = dialog->findChild<QSpinBox *>("tofuPairControl");
                auto *dp = dialog->findChild<QSpinBox *>("tofuPairData");
                good &= h && h->text() == profile.ip && cp && cp->value() == profile.control && dp &&
                        dp->value() == profile.data;
                ++stage;
                if (good && clickVisible(dialog->findChild<QAbstractButton *>("tofuPairApply")))
                    return;
            } else if (stage == 1 && dialog->objectName() == "tofuLoginDialog") {
                auto *u = dialog->findChild<QLineEdit *>("tofuLoginUser");
                auto *p = dialog->findChild<QLineEdit *>("tofuLoginPassword");
                auto *connect = dialog->findChild<QPushButton *>("tofuLoginConnect");
                auto *cancel = dialog->findChild<QPushButton *>("tofuLoginCancel");
                good &= u && u->text().isEmpty() && p && p->text().isEmpty() &&
                        p->echoMode() == QLineEdit::Password && connect && cancel && cancel->isDefault();
                ++stage;
                if (good) {
                    const auto output = qEnvironmentVariable("CAMERA_UI_OUTPUT");
                    if (!action && !output.isEmpty())
                        good &= dialog->grab().save(QDir(output).filePath("tofu-login.png"));
                    u->setText(account);
                    good &= clickVisible(connect) && dialog->isVisible() && !control.hasPendingConnections();
                    p->setText(key);
                    if (action == 1)
                        store.permissions = 1;
                    if (clickVisible(action ? connect : cancel))
                        return;
                }
            }
            good = false;
            dialog->reject();
        });
        answer.start(15);
        const bool clicked = clickVisible(pairAction);
        answer.stop();
        store.permissions = permissions;
        QApplication::processEvents();
        return clicked && good && stage == 2;
    };
    if (!connectPair(0) || !pairInfo->text().contains("取消") || control.hasPendingConnections() ||
        data.hasPendingConnections())
        return fail("48M cancel left traffic");
    if (!connectPair(1) || !pairInfo->text().contains("权限") || control.hasPendingConnections() ||
        data.hasPendingConnections())
        return fail("48M permission changed while confirming");
    if (!connectPair(2) || !expect(peer = acceptOne(control), login) || data.hasPendingConnections())
        return fail("48M denial setup");
    peer->write(encode(0x0A01, QByteArray(1, 3)));
    if (!finished(peer) || !state(mainState, "会话失败") || !pairInfo->text().contains("失败") ||
        data.hasPendingConnections())
        return fail("48M denial did not reach page or sent traffic");
    qInfo() << "PASS 48M refused control session shown on page without data traffic";
    if (!connectPair(2) || !tofuPage->isVisible() || !joinMonitor(true) || store.profiles().size() != 1 ||
        !QSettings().value("access/start").toString().isEmpty())
        return fail("48M login and joined data");
    auto *pairedMode = tofuPage->findChild<QComboBox *>("tofuMode");
    if (!pairedMode || pairedMode->currentIndex() != 0 || !pairedMode->toolTip().contains("控制通道"))
        return fail("48M control-only AI mode missing before WorkMode");
    if (const auto output = qEnvironmentVariable("CAMERA_UI_OUTPUT");
        !output.isEmpty() && !tofuPage->grab().save(QDir(output).filePath("tofu-pair-live.png")))
        return fail("48M pair capture");
    halt->click();
    if (!expect(peer, encode(0x0A02)) || !finished(peer) || !finished(aux))
        return fail("48M pair shutdown");
    qInfo() << "PASS 48M dual port front end, cancel and revoked permission without traffic, control login "
               "first, JSON subscription and disconnect";

    window.close();
    qInfo()
        << "PASS paired Workbench query, denial, authenticated join, AIInfo/SQLite, JPEG, unbind, loss, stop";
    return 0;
}
