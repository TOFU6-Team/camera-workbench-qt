#include <QTcpSocket>
// Exercise the application dialog with temporary settings. Optional integration is
// restricted to disposable databases created by the caller on 127.0.0.1.
#include "desk/ConsoleStyle.h"
#include "desk/Journal.h"
#include "desk/SqlWorkspace.h"
#include "desk/Workbench.h"
#include <QSqlQuery>
#include <QtWidgets>

namespace {
#define VERIFY(condition)                                                                                    \
    do {                                                                                                     \
        if (!(condition)) {                                                                                  \
            qCritical() << "SQL test failed" << __LINE__ << #condition;                                      \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)

bool settle(std::function<bool()> ready) {
    QElapsedTimer t;
    t.start();
    while (!ready() && t.elapsed() < 14000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}
struct Form {
    QDialog &d;
    QComboBox *type = d.findChild<QComboBox *>("databaseType");
    QSpinBox *port = d.findChild<QSpinBox *>("databasePort");
    QLabel *status = d.findChild<QLabel *>("databaseStatus");
    QLineEdit *edit(const char *key) {
        return d.findChild<QLineEdit *>("database" + QString::fromLatin1(key));
    }
    QAbstractButton *button(const char *key) {
        return d.findChild<QAbstractButton *>("database" + QString::fromLatin1(key));
    }
    bool canUse() { return button("Use") && button("Use")->isEnabled(); }
    bool click(const char *key) {
        auto *b = button(key);
        VERIFY(b && b->isEnabled() && b->isVisible());
        b->click();
        return true;
    }
    bool done() {
        VERIFY(settle([&] { return type->isEnabled(); }));
        if (!status->text().isEmpty())
            qInfo() << "database result" << status->text();
        return true;
    }
    bool confirm(bool submit) {
        bool confirmed = false;
        QTimer::singleShot(10, &d, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("no initialization confirmation");
            confirmed = box->defaultButton() == box->button(QMessageBox::No) &&
                        box->informativeText().contains("127.0.0.1") &&
                        !box->informativeText().contains(edit("Password")->text());
            box->button(submit ? QMessageBox::Yes : QMessageBox::No)->click();
        });
        VERIFY(click("Initialize") && confirmed && done());
        return true;
    }
};

bool startup(Store &store, const std::function<bool(Form &)> &script, bool accept) {
    bool passed = false;
    QTimer::singleShot(40, &store, [&] {
        auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!d || d->objectName() != "databaseStartupDialog")
            qFatal("startup dialog missing");
        Form form{*d};
        passed = script(form);
        if (d->isVisible())
            d->reject();
    });
    const bool ok = workspace::chooseOnStartup(store);
    VERIFY(passed && ok == accept);
    return true;
}

bool local(Store &s, const QDir &out) {
    QSettings().setValue("workspace/ask", true);
    VERIFY(startup(
        s,
        [&](Form &f) {
            VERIFY(f.type && f.type->count() == 7 && f.type->currentText() == "Sqlite");
            int index = 0;
            for (const char *name :
                 {"ODBC", "Sqlite", "MySql", "PostgreSQL", "SqlServer", "Oracle", "KingBase"}) {
                VERIFY(f.type->itemText(index) == name);
                f.type->setCurrentIndex(index++);
                qApp->processEvents();
                if (f.type->currentText() == "Sqlite")
                    continue;
                const auto b = workspace::backends()[f.type->currentIndex()];
                VERIFY(f.button("Initialize")->isVisible() == b.native());
                VERIFY(f.edit("Host")->isVisible() == !b.dsn());
                VERIFY(b.dsn() || f.port->value() == b.port);
                VERIFY(f.edit("Password")->echoMode() == QLineEdit::Password &&
                       f.edit("Password")->text().isEmpty());
                f.edit("Password")->setText(QUuid::createUuid().toString());
                f.edit("Name")->setText("bad;attributes");
                VERIFY(f.click("Test") && !f.status->text().isEmpty() && !f.canUse());
                if (b.native()) {
                    f.edit("Name")->setText("local_fixture");
                    f.edit("Host")->setText("127.0.0.1,127.0.0.2");
                    VERIFY(f.click("Test") && f.status->text().contains("端口"));
                }
            }
            f.type->setCurrentIndex(3);
            VERIFY(f.edit("Password")->text().isEmpty());
            VERIFY(f.d.grab().save(out.filePath("database-types.png")));
            f.edit("Name")->setText("tofu_qa");
            f.edit("Host")->setText("127.0.0.1");
            f.edit("User")->setText("fixture");
            f.edit("Password")->setText(QUuid::createUuid().toString());
            // Hold a loopback port without listening so no traffic reaches a database service.
            QTcpSocket closed;
            VERIFY(closed.bind(QHostAddress::LocalHost, 0));
            f.port->setValue(closed.localPort());
            VERIFY(
                f.click("Test") && f.done() &&
                f.status->text().contains(QSqlDatabase::isDriverAvailable("QPSQL") ? "连接失败" : "未安装"));
            VERIFY(f.click("Local"));
            return true;
        },
        true));
    VERIFY(!s.remote());
    VERIFY(startup(s, [](Form &f) { return f.click("AskOnStartup") && f.click("Close"); }, false));
    VERIFY(!QSettings().value("workspace/ask").toBool() && workspace::chooseOnStartup(s));
    VERIFY(!s.remote());
    qInfo() << "PASS seven database types, local choice, password reset, invalid endpoint, unavailable "
               "service, exit";
    return true;
}

bool odbc(Store &s, const QDir &out) {
    QTemporaryDir temp;
    VERIFY(temp.isValid());
    QFile dsn(temp.filePath("odbc.ini"));
    VERIFY(dsn.open(QIODevice::WriteOnly));
    const auto data =
        "[TofuLocalTest]\nDriver=SQLite3\nDatabase=" + s.db.databaseName().toUtf8() + "\nReadOnly=1\n";
    VERIFY(dsn.write(data) == data.size());
    dsn.close();
    VERIFY(qputenv("ODBCINI", dsn.fileName().toUtf8()));
    QSettings().setValue("workspace/ask", true);
    VERIFY(startup(
        s,
        [&](Form &f) {
            f.type->setCurrentIndex(0);
            f.edit("Name")->setText("TofuLocalTest");
            VERIFY(!f.edit("Host")->isVisible() && !f.button("Initialize")->isVisible());
            VERIFY(f.click("Test") && f.done() && f.status->text().contains("连接成功") && !f.canUse());
            VERIFY(f.d.grab().save(out.filePath("database-ODBC.png")));
            return f.click("Local");
        },
        true));
    VERIFY(!s.remote());
    qInfo() << "PASS unixODBC SQLite3 DSN probe, no schema initialization or workspace switching";
    return true;
}
bool external(Store &s, const QDir &out, QString kind) {
    const auto secret = qEnvironmentVariable("TOFU6_SQL_SECRET");
    const auto dbname = qEnvironmentVariable("TOFU6_SQL_DB");
    const int port = qEnvironmentVariableIntValue("TOFU6_SQL_PORT");
    VERIFY(!secret.isEmpty() && port > 1024 && port < 65536);
    VERIFY(QRegularExpression("^tofu_qa_[a-f0-9]{12,24}$").match(dbname).hasMatch());
    VERIFY(kind == "PostgreSQL" || kind == "MySql");
    QSettings().setValue("workspace/ask", true);
    QString file = s.db.databaseName();
    const auto connections = QSqlDatabase::connectionNames().size();
    VERIFY(startup(
        s,
        [&](Form &f) {
            f.type->setCurrentText(kind);
            VERIFY(f.type->currentText() == kind);
            f.edit("Host")->setText("127.0.0.1");
            f.edit("User")->setText("tofu_fixture");
            f.port->setValue(port);
            f.edit("Name")->setText(dbname);
            f.edit("Password")->setText(secret);
            VERIFY(f.click("Test") && f.done() && f.status->text().contains("数据库为空"));
            VERIFY(!f.canUse() && f.confirm(false));
            VERIFY(f.click("Test") && f.done() && f.status->text().contains("数据库为空"));
            VERIFY(f.confirm(true) && f.status->text().contains("初始化完成") && f.canUse());
            VERIFY(f.click("Test") && f.done() && f.status->text().contains("结构完整"));
            VERIFY(f.d.grab().save(out.filePath("database-" + kind + ".png")));
            f.port->setValue(port + 1);
            VERIFY(!f.canUse());
            VERIFY(f.click("Local"));
            return true;
        },
        true));
    QSettings().sync();
    QFile pref(QSettings().fileName());
    VERIFY(pref.open(QIODevice::ReadOnly) && !pref.readAll().contains(secret.toUtf8()));
    VERIFY(!s.remote() && QSqlDatabase::connectionNames().size() == connections);
    VERIFY(startup(
        s,
        [&](Form &f) {
            VERIFY(f.type->currentText() == kind && f.port->value() == port &&
                   f.edit("Password")->text().isEmpty());
            f.edit("Password")->setText(secret);
            VERIFY(f.click("Test") && f.done() && f.click("Use"));
            return true;
        },
        true));
    VERIFY(s.remote() && s.db.databaseName() == dbname && s.accounts().databaseName() == file);
    VERIFY(!s.db.tables().contains("local_operator") && s.accounts().tables().contains("local_operator"));
    Profile p;
    p.name = "回环设备 · A";
    p.kind = "IPC";
    p.ip = "127.0.0.1";
    p.main = "rtsp://127.0.0.1/live";
    VERIFY(s.save(p) && s.profiles().size() == 1 && s.profiles().first().name == p.name);
    const auto fromDb = s.profiles().first();
    VERIFY(fromDb.id > 0 && !s.save(p));
    const QJsonObject sample{{"ControlType", "AIInfo"},
                             {"WorkMode", 1},
                             {"ObjectCount", 1},
                             {"Object", QJsonObject{{"0", QJsonObject{{"Class", 161}, {"Count", 3}}}}}};
    qint64 id = 0;
    VERIFY(s.ingest(p.ip, sample, &id, 1) && id > 0 && s.ingest(p.ip, sample, nullptr, 1));
    VERIFY(s.alarm(p.ip, 1) > id);
    s.log("设备档案", "跨平台记录", p.ip, 1);
    QSqlQuery q(s.db);
    VERIFY(q.exec("SELECT SUM(amount) FROM hourly WHERE class_id=161 AND channel=1") && q.next() &&
           q.value(0).toInt() == 6);
    q.finish();
    for (bool logs : {true, false}) {
        Journal view(s, logs);
        view.resize(1000, 700);
        view.show();
        qApp->processEvents();
        if (!logs)
            view.showStatistics();
        view.findChild<QLineEdit *>("journalFilter")->setText("127.0.0");
        view.refresh();
        auto *rows = view.findChild<QTableWidget *>("journalTable");
        VERIFY(rows && rows->rowCount() > 0);
        VERIFY(view.saveCsv(out.filePath(kind + (logs ? "-journal.csv" : "-stats.csv"))));
        VERIFY(view.grab().save(out.filePath(kind + (logs ? "-journal.png" : "-stats.png"))));
    }
    QSqlQuery local(s.accounts());
    VERIFY(local.exec("SELECT count(*) FROM event") && local.next() && !local.value(0).toInt());
    workspace::Connection cfg{
        workspace::backends()[kind == "MySql" ? 2 : 3], dbname, "127.0.0.1", "tofu_fixture", secret, port};
    VERIFY(workspace::inspect(cfg, true).ready);
    VERIFY(q.exec("SELECT count(*) FROM event") && q.next() && q.value(0).toInt() == 3);
    const QByteArray bytes = QByteArray::fromHex("00ff0141fe00");
    VERIFY(q.prepare("INSERT INTO image_map(name,photo,thumb) VALUES(?,?,?)"));
    q.addBindValue("图层");
    q.addBindValue(bytes);
    q.addBindValue(bytes);
    VERIFY(q.exec() && q.exec("SELECT id,photo FROM image_map") && q.next() &&
           q.value(1).toByteArray() == bytes);
    const auto map = q.value(0).toLongLong();
    VERIFY(q.prepare("INSERT INTO image_pin(device,image,x,y) VALUES(?,?,12,13)"));
    q.addBindValue(fromDb.id);
    q.addBindValue(map);
    VERIFY(q.exec());
    VERIFY(s.removeBatch({fromDb}) && s.profiles().isEmpty());
    VERIFY(q.exec("SELECT COUNT(*) FROM image_pin") && q.next() && q.value(0).toInt() == 0);
    if (kind == "PostgreSQL") {
        VERIFY(q.exec("ALTER ROLE tofu_fixture IN DATABASE " + dbname +
                      " SET default_transaction_read_only=on"));
        const auto denied = workspace::inspect(cfg, false);
        VERIFY(
            q.exec("ALTER ROLE tofu_fixture IN DATABASE " + dbname + " RESET default_transaction_read_only"));
        VERIFY(denied.connected && !denied.ready && denied.message.contains("写入权限"));
        qInfo() << "PASS read-only PostgreSQL session denied";
    }
    // The caller guarantees a new, disposable schema. Simulate an interrupted initialization.
    VERIFY(q.exec("DELETE FROM image_map_state WHERE id=1"));
    VERIFY(!workspace::inspect(cfg, true).ready);
    VERIFY(q.exec("INSERT INTO image_map_state VALUES(1,0,1)"));
    VERIFY(workspace::inspect(cfg, false).ready);
    VERIFY(q.exec("DELETE FROM tofu_workspace WHERE revision=1"));
    const auto incomplete = workspace::inspect(cfg, true);
    VERIFY(incomplete.connected && !incomplete.ready && incomplete.message.contains("未执行初始化"));
    VERIFY(q.exec("SELECT count(*) FROM event") && q.next() && q.value(0).toInt() == 3);
    qInfo() << "PASS real database workspace" << kind
            << "cancel, initialize, reconnect, duplicate, records, hourly, account separation, CSV, binary "
               "map, cascading pins, incomplete schema";
    return true;
}
} // namespace
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc < 2 || argc > 3)
        return 2;
    QTemporaryDir dir;
    QDir out(app.arguments()[1]);
    if (!dir.isValid() || !out.mkpath("."))
        return 2;
    app.setApplicationName("WorkspaceTests");
    app.setOrganizationName("Fixtures");
    app.setQuitOnLastWindowClosed(false);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    console::theme();
    Store store(dir.filePath("local.sqlite"));
    if (!store.error.isEmpty())
        return 3;
    if (argc == 3 && app.arguments()[2] == "ODBC")
        return odbc(store, out) ? 0 : 1;
    if (argc == 3)
        return external(store, out, app.arguments()[2]) ? 0 : 1;
    return local(store, out) ? 0 : 1;
}
