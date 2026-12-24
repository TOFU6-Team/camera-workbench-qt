// Synthetic local server and offscreen GUI. No camera, account, settings file or port reservation needed.
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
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
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTcpServer listener;
    listener.setProxy(QNetworkProxy::NoProxy);
    if (!listener.listen(QHostAddress::LocalHost, 0))
        return 2;

    int connected = 0, closed = 0, writes = 0, reads = 0, logout = 0, alarms = 0, controls = 0, confirmed = 0;
    int protocol = 1;
    int bandWrites = 0, combination = 0x25;
    QList<int> bandResults;
    QByteArray pending;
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
                    if (p != pelco(0, controls ? 0 : 8, 13))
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
    press("↑");
    if (!waitFor([&] { return controls == 2; }))
        return 7;
    tabs->setCurrentIndex(3);
    press("0E05 示例");
    press("断开 / 取消");
    if (!waitFor([&] { return closed == 1; }))
        return 8;
    if (connected != 1 || writes != 1 || reads != 31 || logout != 1 || alarms != 4 || controls != 2)
        return 9;
    return 0;
}
