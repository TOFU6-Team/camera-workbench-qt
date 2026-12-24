// Synthetic local server and offscreen GUI. No camera, account, settings file or port reservation needed.
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include "desk/ConsoleStyle.h"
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
#include <QTemporaryDir>
#include <QPlainTextEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QRadioButton>
#include <QSlider>
#include <QSettings>
#include <QDoubleSpinBox>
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
template <typename Condition> bool waitFor(Condition condition, int limit = 5000) {
    QElapsedTimer clock;
    clock.start();
    while (!condition() && clock.elapsed() < limit) {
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
        {0x0B20, QByteArray::fromHex("0010")},      {0x0D08, QByteArray::fromHex("00010000003700")},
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
    auto *speed = panel->findChild<QSlider *>("monitorHandSpeed");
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
    if (fourth->isChecked() || peer->bytesAvailable())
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
                    answer = reject ? QByteArray(1, 9) : QByteArray::fromHex("00ab");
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
        CHECK_CAMERA(feedback->text() == "00 AB");
        button("cameraQueryClear")->click();
        CHECK_CAMERA(feedback->text().isEmpty());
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
    CHECK_CAMERA(table && table->rowCount() == 20 && table->item(0, 0)->text() == "100");
    table->item(2, 0)->setText("100");
    CHECK_CAMERA(table->item(2, 0)->text() == "2");
    table->item(2, 0)->setText("513");
    table->item(2, 1)->setText("West");
    CHECK_CAMERA(confirm(ready, false) && commands.isEmpty());
    for (int row = 0; row < 20; ++row) {
        const int value = row < 2 ? row + 100 : row == 2 ? 513 : row;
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
    button("monitorScan")->click();
    auto *scanner = panel->findChild<QDialog *>("cameraPanorama");
    auto *scan = button("scanStart");
    auto *current = button("scanCurrent");
    auto number = [&](const QString &id) { return scanner->findChild<QDoubleSpinBox *>("scan" + id); };
    auto *status = scanner->findChild<QLabel *>("scanStatus");
    CHECK_CAMERA(scanner->isVisible());
    scan->click();
    CHECK_CAMERA(status->text().contains("视场角"));
    number("Fov")->setValue(2);
    number("Arc")->setValue(1);
    number("Rate")->setValue(1);
    pose();
    CHECK_CAMERA(waitFor([&] { return current->isEnabled(); }));
    current->click();
    CHECK_CAMERA(number("Yaw")->value() == 0 && number("Pitch")->value() == -1);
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
    auto *reverse = scanner->findChild<QCheckBox *>("scanReversed");
    CHECK_CAMERA(reverse && reverse->isVisible() && reverse->isEnabled() && !reverse->isChecked());
    reverse->click();
    current->click();
    CHECK_CAMERA(reverse->isChecked() && number("Yaw")->value() == -1 && number("Pitch")->value() == -1);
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
    auto *mode = scanner->findChild<QComboBox *>("scanClickMode");
    CHECK_CAMERA(view && mode && view->isVisible());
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
    button("monitorScan")->click();
    CHECK_CAMERA(scanner->isVisible() && mode->currentIndex()==0);
    pan = 0;
    scanner->findChild<QComboBox *>("scanMode")->setCurrentIndex(1);
    CHECK_CAMERA(start());
    pan = 100;
    pose();
    CHECK_CAMERA(expect(0x0D0C, packet(0, 0)) && expect(0x0D0C, packet(0x4b, 0)) && expect(0x0D0C, packet(0x4d, 100)));
    pan = 0;
    pose();
    CHECK_CAMERA(expect(0x0D0C, packet(2, 8 << 8)));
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
    int checked = 0, guarded = 0;
    for (int i = 0; i < catalogList->count(); ++i) {
        catalogList->setCurrentRow(i);
        const int query = catalogList->item(i)->data(Qt::UserRole).toInt();
        auto it = std::find_if(cases.cbegin(), cases.cend(), [=](const auto &c) { return c.query == query; });
        if (it == cases.cend()) {
            if (apply->isEnabled())
                return false;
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
        if (!waitFor([&] { return step == 1 && saw("已读取") && apply->isEnabled(); }))
            return false;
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
        const auto before = field(false);
        if (before == -999 || before == c.value)
            return false;
        auto submit = [&](bool yes) {
            bool accepted = false;
            QTimer timer;
            QObject::connect(&timer, &QTimer::timeout, &observer, [&] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    accepted = box->text().contains(commandName(query));
                    box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
                }
            });
            timer.start(10);
            apply->click();
            return accepted;
        };
        if (field(true) != c.value || !submit(false) || step != 1 || !submit(true))
            return false;
        if (!waitFor([&] { return step == 3 && saw("读回与发送值不同") && apply->isEnabled(); }) ||
            saw("读回一致") || field(false) != before)
            return false;
        events.clear();
        if (field(true) != c.value || !submit(true) ||
            !waitFor([&] { return step == 5 && saw("读回一致") && apply->isEnabled(); }) ||
            saw("读回与发送值不同") || field(false) != (query == 0x0B10 ? 0 : c.value))
            return false;
        ++checked;
    }
    qInfo() << "Settings editor checks, cancelled, mismatched and matched:" << checked
            << "read-only:" << guarded;
    return checked == 17 && guarded == 6;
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
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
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
                if (respond) {
                    respond(code, p, peer);
                    continue;
                }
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
            motions << pelco(0, d, 13);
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
