// Synthetic local server and offscreen GUI. No camera, account, settings file or port reservation needed.
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QElapsedTimer>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QTemporaryDir>
#include <QPlainTextEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QRadioButton>
#include <QSlider>
#include <QtEndian>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTcpServer>
#include <QUuid>
#include <QThread>
#include <QNetworkProxy>

using namespace CameraWire;
namespace {
template <typename Condition> bool waitFor(Condition condition) {
    QElapsedTimer clock;
    clock.start();
    while (!condition() && clock.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return condition();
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

// Exercise the monitor widget on its own, before integrating the rest of the shell.
bool monitorChecks() {
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    if (!server.listen(QHostAddress::LocalHost, 0))
        return false;
    const QString ip = "127.0.0.1";
    const QString account = "fixture", secret = QUuid::createUuid().toString();
    QList<bool> ready, ended;
    QList<int> forwarded;
    DevicePage page;
    QWidget host;
    QWidget *panel = page.createMonitorPanel(&host);
    panel->resize(270, 620);
    host.resize(panel->size());
    host.show();
    auto button = [&](const QString &id) { return panel->findChild<QPushButton *>(id); };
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
    auto expect = [&](int code, const QByteArray &data = {}) {
        const auto frame = encode(code, data);
        return waitFor([&] { return peer->bytesAvailable() >= frame.size(); }) &&
               peer->read(frame.size()) == frame;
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
        {0x0B20, QByteArray::fromHex("0010")},      {0x0D08, QByteArray::fromHex("00010000000700")},
        {0x0B44, QByteArray::fromHex("0001")}};
    for (const auto &read : reads) {
        if (!expect(read.first, read.first == 0x0D08 ? QByteArray(1, 1) : QByteArray()) ||
            up->isEnabled() || manualUp->isEnabled())
            return false;
        peer->write(encode(read.first, read.second));
    }
    if (!waitFor([&] { return up->isEnabled() && apply->isEnabled(); }) || ready != QList<bool>{true} ||
        forwarded != QList<int>{0x0E05, 0x0B1E, 0x0B13} || mode->currentData().toInt() != 0 ||
        !type->isChecked() || type->text() != "无人机" || pip->currentData().toInt() != 16 ||
        rain->value() != 1 || table->item(0, 1)->text() != model(5) ||
        table->item(1, 1)->text() != "ALG0003" || table->item(2, 1)->text() != "SW_B002" ||
        !overview->isEnabled() || !manualUp->isEnabled() || id->value() != 7 || peer->bytesAvailable())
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
    auto *speed = panel->findChild<QSlider *>();
    speed->setValue(19);
    for (int d : {12, 8, 10, 4, 0, 2, 20, 16, 18, 64}) {
        button(!d ? "motionStop" : d == 64 ? "monitorZoomOut" : "motion" + QString::number(d))->click();
        if (!expect(0x0D0C, pelco(7, d, 19)) || (d && !expect(0x0D0C, pelco(7, 0, 0))))
            return false;
    }
    speed->setValue(13);
    zoom->click();
    if (!expect(0x0D0C, pelco(7, 32, 13)) || !expect(0x0D0C, pelco(7, 0, 0)))
        return false;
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
    if (!expect(0x0D0C, pelco(7, 32, 13)) || !expect(0x0D0C, pelco(7, 0, 0)) || elapsed.elapsed() >= 1500)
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
    if (mode->currentData().toInt() != 0 || peer->bytesAvailable())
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
    if (!write(apply, 0x0B0A, "020000000000000000", 0x0B09, "0002") || mode->currentData().toInt() != 2)
        return false;
    mode->setCurrentIndex(mode->findData(3));
    if (!write(apply, 0x0B0A, "030000000000000000", 0x0B09, "0003"))
        return false;
    type->click();
    if (!write(button("monitorSetClasses"), 0x0B06, "0400", 0x0B05, "000400") || type->isChecked())
        return false;
    pip->setCurrentIndex(pip->findData(1));
    if (!write(button("monitorSetPip"), 0x0B1B, "01", 0x0B20, "0001") || pip->currentData().toInt() != 1)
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
    if (!waitFor([&] { return fence->isEnabled(); }) || peer->bytesAvailable())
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
    peer->write(example(0x0B1E));
    for (const auto &read : reads) {
        if (read.first == 0x0B13 || read.first == 0x0B34)
            continue;
        if (!expect(read.first, read.first == 0x0D08 ? QByteArray(1, 1) : QByteArray()))
            return false;
        peer->write(encode(read.first, read.second));
    }
    if (!waitFor([&] { return !warning->isVisible() && type->isEnabled() && type->isChecked(); }))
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
        peer->bytesAvailable())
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
    if (!waitFor([&] { return warning->text().contains("多组围栏"); }) || peer->bytesAvailable())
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
            if (peer->bytesAvailable() || confirmed)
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
    QMetaObject::invokeMethod(up, "pressed", Qt::DirectConnection);
    if (!expect(0x0D0C, pelco(7, 8, 13)))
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
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (!connectionChecks())
        return 14;
    if (!monitorChecks())
        return 15;
    QTcpServer listener;
    listener.setProxy(QNetworkProxy::NoProxy);
    if (!listener.listen(QHostAddress::LocalHost, 0))
        return 2;

    int connected = 0, closed = 0, writes = 0, reads = 0, logout = 0, alarms = 0, controls = 0, confirmed = 0;
    int protocol = 1;
    int bandWrites = 0, combination = 0x25;
    QList<int> bandResults;
    QByteArray pending;
    QList<int> motions;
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
                QByteArray answer(1, 0);
                for (const auto &cmd : catalog())
                    if (cmd.code == code) {
                        ++reads;
                        answer = QByteArray(qMax(cmd.length, 1), 0);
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
                    if (motions.isEmpty() || p != pelco(0, motions.takeFirst(), 13))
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
    for (int d : {12, 8, 10, 4, 0, 2, 20, 16, 18, 32, 64}) {
        motions << d;
        if (d)
            motions << 0;
        page.findChild<QPushButton *>("deviceMotion" + QString::number(d))->click();
    }
    if (!waitFor([&] { return controls == 21; }))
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
    if (connected != 1 || writes != 1 || reads != 32 || logout != 1 || alarms != 4 || controls != 21)
        return 9;
    return 0;
}
