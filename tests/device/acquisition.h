#pragma once
#include "return_key.h"
// Use a real DevicePage session and its Qt controls. The peer is exclusively loopback.
static bool setupChecks(DevicePage &page, QTcpSocket *peer, const QByteArray &reference) {
    const QString ip = "127.0.0.1";
    page.setMaintenanceAdmin(true);
    page.setMonitorDeviceType(ip, "AI-Camera", 1);
    const auto dest = qEnvironmentVariable("CAMERA_UI_OUTPUT");
    if (!dest.isEmpty() && !QDir().mkpath(dest))
        return false;
    const QList<int> codes{0x0B16, 0x0B33, 0x0D0C, 0x0B28, 0x0B0A, 0x0B17, 0x0B27, 0x0B09};
    enum Case { ReturnKey, EnterKey, Cancel, Denied, Stopped, Changed, BadReply, Mismatch, Complete };
    for (Case test : {ReturnKey, EnterKey, Cancel, Denied, Stopped, Changed, BadReply, Mismatch, Complete}) {
        int received = 0;
        bool clicked = false, failed = false, valid = true;
        QByteArray record;
        QTimer timer;
        QElapsedTimer elapsed;
        elapsed.start();
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            if (elapsed.elapsed() > 5500)
                qFatal("capture setup timed out");
            auto *go = d->findChild<QPushButton *>("captureSetupApply");
            auto *cancel = d->findChild<QPushButton *>("captureSetupCancel");
            auto *status = d->findChild<QLabel *>("captureSetupStatus");
            if (!go || !cancel || !status || !cancel->isDefault()) {
                failed = true;
                d->reject();
                return;
            }
            if (!clicked) {
                clicked = true;
                if (test == ReturnKey || test == EnterKey) {
                    failed = !returnCancels(d, go, go, cancel,
                                            test == ReturnKey ? Qt::Key_Return : Qt::Key_Enter);
                    return;
                }
                if (test == Cancel && !dest.isEmpty())
                    failed = !d->grab().save(dest + "/capture-setup.png");
                (test == Cancel ? cancel : go)->click();
                return;
            }
            if (status->text().contains("采集未启动")) {
                if (test == Mismatch && !dest.isEmpty())
                    failed |= !d->grab().save(dest + "/capture-mismatch.png");
                cancel->click();
                return;
            }
            if (peer->bytesAvailable() < 9)
                return;
            const int size = number(peer->peek(9), 7) + 12;
            if (peer->bytesAvailable() < size)
                return;
            const auto frame = peer->read(size);
            const int code = number(frame, 5);
            if (code == 0x0A03) {
                peer->write(encode(0x0A03, QByteArray(1, 0)));
                return;
            }
            if (received >= codes.size() || codes[received] != code)
                failed = true;
            ++received;
            record += frame;
            QByteArray response(code == 0x0B17 ? 229 : code == 0x0B27 || code == 0x0B09 ? 2 : 1, 0);
            if (test == Stopped && received == 2)
                cancel->click();
            if (test == Denied && received == 1)
                response[0] = 3;
            if (test == BadReply && received == 4)
                response.append(char(0));
            if (test == Changed && received == 3)
                valid = false;
            if (test == Mismatch && received == 7)
                response[1] = 1;
            const auto reply = encode(code, response);
            peer->write(reply.left(2));
            peer->write(reply.mid(2));
        });
        timer.start(7);
        const bool accepted = page.captureSetup(1, [&] { return valid; })();
        timer.stop();
        const int expected = QList<int>{0, 0, 0, 1, 2, 3, 4, 7, 8}.at(test);
        const auto packets = reference + encode(0x0B17) + encode(0x0B27) + encode(0x0B09);
        if (!clicked || failed || accepted != (test == Complete) || received != expected ||
            !packets.startsWith(record) || (test == Complete && record != packets)) {
            qCritical() << "Capture setup" << test << clicked << accepted << received << expected << failed;
            return false;
        }
    }
    page.setMaintenanceAdmin(false);
    page.setMonitorDeviceType({}, {}, -1);
    qInfo() << "PASS capture setup: cancel, reject, stop, stale video, malformed reply, mismatch, exact five "
               "commands and three readbacks";
    return true;
}
