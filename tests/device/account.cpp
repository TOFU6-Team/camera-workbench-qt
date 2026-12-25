// Exercise the actual maintenance dialog against a process-local mock device.
// Neither test values nor the outgoing packet are included in diagnostic output.
#include "return_key.h"
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include "desk/ConsoleStyle.h"
#include <QtWidgets>
#include <QTcpServer>

using namespace CameraWire;
namespace {
#define REQUIRE(expr)                                                                                        \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Account check failed at line" << __LINE__;                                       \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
bool waitFor(const std::function<bool()> &test, int ms = 3500) {
    QElapsedTimer elapsed;
    elapsed.start();
    do {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (test())
            return true;
        QThread::msleep(3);
    } while (elapsed.elapsed() < ms);
    return false;
}

bool run(const QString &folder) {
    QTcpServer server;
    REQUIRE(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    const QString account = "fixture";
    const auto before = QUuid::createUuid().toString(QUuid::Id128);
    const auto after = QUuid::createUuid().toString(QUuid::Id128);
    DevicePage page;
    int sent = 0;
    QStringList log;
    QObject::connect(&page, &DevicePage::activity, [&](const QString &s) { log << s; });
    QObject::connect(&page, &DevicePage::changingPassword, [&](const QString &address, int port) {
        sent += address == ip && port == server.serverPort() ? 1 : 100;
    });
    page.resize(1050, 710);
    page.show();
    auto *tabs = page.findChild<QTabWidget *>();
    auto *action = page.findChild<QPushButton *>("btnModifyPw");
    auto *start = page.findChild<QPushButton *>("deviceConnect");
    auto *user = page.findChild<QLineEdit *>("deviceUser");
    auto *password = page.findChild<QLineEdit *>("devicePassword");
    REQUIRE(tabs && action && start && user && password);
    tabs->setCurrentIndex(tabs->count() - 1);
    page.setHost(ip);
    page.setPort(server.serverPort());
    page.setMaintenanceAdmin(true);
    REQUIRE(action->isVisible() && !action->isEnabled());
    QByteArray ok(1, 0);
    QTcpSocket *peer = nullptr;
    auto expect = [&](int code, const QByteArray &value = QByteArray()) {
        const auto wanted = encode(code, value);
        return waitFor([&] { return peer->bytesAvailable() >= wanted.size(); }) &&
               peer->read(wanted.size()) == wanted;
    };
    auto login = [&](bool auth) {
        user->setText(auth ? account : QString());
        password->setText(auth ? before : QString());
        start->click();
        REQUIRE(password->text().isEmpty() && !action->isEnabled());
        REQUIRE(waitFor([&] { return server.hasPendingConnections(); }));
        peer = server.nextPendingConnection();
        if (auth) {
            REQUIRE(expect(0x0A01, loginPayload(ip, account, before)));
            peer->write(encode(0x0A01, ok));
        }
        for (int code : {0x0E05, 0x0B1E, 0x0B09, 0x0B13, 0x0B34}) {
            REQUIRE(expect(code));
            if (code == 0x0E05 || code == 0x0B1E)
                peer->write(example(code));
            else
                peer->write(encode(code, code == 0x0B13 ? QByteArray::fromHex("0009") + ip.toLatin1()
                                                        : QByteArray(code == 0x0B09 ? 2 : 17, 0)));
        }
        REQUIRE(waitFor([&] { return auth ? action->isEnabled() : !user->isEnabled(); }));
        REQUIRE(!peer->bytesAvailable());
        return true;
    };
    REQUIRE(login(false));
    action->click();
    REQUIRE(!action->isEnabled() && !sent);
    page.stopAll();
    REQUIRE(waitFor([&] { return peer->state() == QTcpSocket::UnconnectedState; }));
    REQUIRE(login(true));
    page.setMaintenanceAdmin(false);
    REQUIRE(!action->isEnabled());
    page.setMaintenanceAdmin(true);
    REQUIRE(action->isEnabled());
    const auto digest = [](const QString &text) {
        return QCryptographicHash::hash(text.toLatin1(), QCryptographicHash::Md5).toHex();
    };
    const auto replacement = QByteArray(1, char(account.size())) + account.toLatin1() + digest(before) +
                             digest(after) + char(after.size()) + after.toLatin1();
    enum Step { ReturnKey, EnterKey, Invalid, Decline, Revoked, Success, Rejected, Malformed, Lost, Timeout };
    auto exercise = [&](Step step) {
        bool inside = false, confirmed = false, checked = false;
        QTimer tick, escape;
        tick.setSingleShot(true);
        escape.setInterval(1700);
        QObject::connect(&escape, &QTimer::timeout, [&] {
            if (auto *b = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                b->reject();
        });
        QObject::connect(&tick, &QTimer::timeout, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->objectName() != "devicePasswordChange")
                return;
            auto *old = dialog->findChild<QLineEdit *>("deviceOldPassword");
            auto *fresh = dialog->findChild<QLineEdit *>("deviceNewPassword");
            auto *repeat = dialog->findChild<QLineEdit *>("deviceRepeatPassword");
            auto *apply = dialog->findChild<QPushButton *>("devicePasswordApply");
            auto *cancel = dialog->findChild<QPushButton *>("devicePasswordCancel");
            auto *error = dialog->findChild<QLabel *>("devicePasswordIssue");
            if (!old || !fresh || !repeat || !apply || !cancel || !error)
                return dialog->reject();
            for (auto *e : {old, fresh, repeat})
                if (e->echoMode() != QLineEdit::Password)
                    return dialog->reject();
            inside = true;
            if (step == Invalid) {
                checked = dialog->grab().save(folder + "/password-change.png");
                old->setText(after);
                apply->click();
                checked &= old->text().isEmpty() && !error->text().isEmpty();
                old->setText(before);
                for (const QString &s :
                     QStringList{{}, before, after, QString(256, 'X'), "非协议字符", after + " "}) {
                    fresh->setText(s);
                    repeat->setText(s == after ? before : s);
                    error->clear();
                    apply->click();
                    checked &= dialog->isVisible() && !error->text().isEmpty() && !peer->bytesAvailable();
                }
                cancel->click();
                return;
            }
            old->setText(before);
            fresh->setText(after);
            repeat->setText(after);
            if (step == ReturnKey || step == EnterKey) {
                checked = returnCancels(dialog, repeat, apply, cancel,
                                        step == ReturnKey ? Qt::Key_Return : Qt::Key_Enter);
                return;
            }
            QTimer::singleShot(35, dialog, [&] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                if (!box || box->objectName() != "devicePasswordConsent")
                    return;
                confirmed = box->defaultButton() == box->button(QMessageBox::No) &&
                            box->text().contains(ip) && box->text().contains(account) &&
                            !box->text().contains(after);
                if (step == Revoked)
                    page.setMaintenanceAdmin(false);
                box->button(step == Decline ? QMessageBox::No : QMessageBox::Yes)->click();
            });
            apply->click();
            if (step == Decline && dialog->isVisible())
                cancel->click();
        });
        escape.start();
        tick.start(20);
        action->click();
        return inside && (step <= Invalid ? checked : confirmed);
    };
    for (Step step : {ReturnKey, EnterKey, Invalid, Decline, Revoked}) {
        REQUIRE(exercise(step));
        REQUIRE(!sent && !peer->bytesAvailable());
        page.setMaintenanceAdmin(true);
    }
    for (Step step : {Success, Rejected, Malformed, Lost, Timeout}) {
        if (step != Success)
            REQUIRE(login(true));
        const auto previous = sent;
        REQUIRE(exercise(step) && sent == previous + 1);
        REQUIRE(!action->isEnabled() && expect(0x0A04, replacement));
        if (step == Lost)
            peer->abort();
        else if (step != Timeout) {
            const auto frame = encode(0x0A04, step == Success    ? ok
                                              : step == Rejected ? QByteArray(1, 5)
                                                                 : QByteArray(2, 0));
            peer->write(frame.left(8));
            peer->flush();
            QCoreApplication::processEvents();
            peer->write(frame.mid(8));
        }
        REQUIRE(waitFor([&] { return peer->state() == QTcpSocket::UnconnectedState && user->isEnabled(); }));
        REQUIRE(log.last().contains(step == Success    ? "应答改密成功"
                                    : step == Rejected ? "拒绝改密"
                                                       : "未获得改密结果"));
        REQUIRE(!peer->bytesAvailable() && !server.hasPendingConnections() && !action->isEnabled());
    }
    for (auto s : log)
        REQUIRE(!s.contains(before) && !s.contains(after) && !s.contains(digest(after)));
    for (auto *field : page.findChildren<QPlainTextEdit *>())
        REQUIRE(!field->toPlainText().contains(before) && !field->toPlainText().contains(after));
    qInfo()
        << "PASS change current account: anonymous/role guards, field validation, cancellation, revocation,"
        << "exact single write, split success, denial, malformed reply, loss, timeout, no replay or log "
           "disclosure";
    return true;
}
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir temp;
    QCoreApplication::setOrganizationName("test");
    QCoreApplication::setApplicationName("account");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    app.setStyle("Fusion");
    console::theme();
    const QString dir = app.arguments().value(1);
    return temp.isValid() && !dir.isEmpty() && QDir().mkpath(dir) && run(dir) ? 0 : 1;
}
