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
// Use visible widget coordinates for the transfer workflow, including the
// nested open/save and confirmation dialogs. No QtTest dependency required.
bool mouse(QWidget *target) {
    qApp->processEvents();
    VERIFY(target && target->isEnabled() && target->isVisible());
    const auto point = target->rect().center();
    auto *window = target->window();
    VERIFY(window->childAt(target->mapTo(window, point)) == target);
    for (const auto event : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent click(event, point, target->mapToGlobal(point), Qt::LeftButton,
                          event == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(target, &click);
    }
    return true;
}

struct Form {
    QDialog &d;
    QComboBox *type = d.findChild<QComboBox *>("databaseType");
    QComboBox *route = d.findChild<QComboBox *>("databaseRoute");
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
    bool pick(bool save, const QString &file) {
        bool chosen = false;
        QTimer::singleShot(80, &d, [&] {
            auto *chooser = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!chooser)
                qFatal("Expected SQLite file chooser");
            auto *box = chooser->findChild<QDialogButtonBox *>();
            auto *edit = chooser->findChild<QLineEdit *>("fileNameEdit");
            if (box && edit) {
                chooser->setDirectory(QFileInfo(file).absolutePath());
                edit->setText(QFileInfo(file).fileName());
                chosen = mouse(box->button(save ? QDialogButtonBox::Save : QDialogButtonBox::Open));
            }
            if (chooser->isVisible())
                chooser->reject();
        });
        return mouse(button(save ? "MigrationBrowse" : "Browse")) && chosen &&
               QFileInfo(edit(save ? "MigrationPath" : "Path")->text()) == QFileInfo(file);
    }
    bool confirm(bool submit, const std::function<void()> &beforeAnswer = {}) {
        bool confirmed = false;
        QTimer::singleShot(10, &d, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("no initialization confirmation");
            confirmed = box->defaultButton() == box->button(QMessageBox::No) &&
                        box->informativeText().contains(type->currentText() == "Sqlite"
                                                            ? QDir::toNativeSeparators(edit("Path")->text())
                                                        : type->currentText() == "ODBC" ? edit("Name")->text()
                                                                                        : "127.0.0.1") &&
                        (edit("Password")->text().isEmpty() ||
                         !box->informativeText().contains(edit("Password")->text()));
            if (beforeAnswer)
                beforeAnswer();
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
                VERIFY(f.button("Initialize")->isVisible() == b.workspaceCapable());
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
            VERIFY(f.route);
            for (int i : {4, 5, 6}) {
                f.type->setCurrentIndex(i);
                VERIFY(f.route->isVisible() && f.route->count() == 2);
                f.edit("Password")->setText(QUuid::createUuid().toString());
                f.route->setCurrentIndex(1);
                VERIFY(f.edit("Password")->text().isEmpty() && f.edit("Host")->isVisible());
                const auto b = workspace::routes(workspace::backends().at(i)).at(1);
                VERIFY(f.button("Initialize")->isVisible() == (i == 6));
                VERIFY(f.port->value() == b.port);
                workspace::Connection sample{b,
                                             "fixture",
                                             "127.0.0.1",
                                             "tester",
                                             QUuid::createUuid().toString(QUuid::WithoutBraces),
                                             b.port};
                VERIFY(sample.validate().isEmpty() || sample.validate().contains("未安装"));
                VERIFY(!sample.target().contains(sample.password) && !sample.target().contains(sample.user));
                if (i == 4) {
                    VERIFY(sample.target().contains("SERVER=tcp:127.0.0.1,1433;DATABASE={fixture};"));
                    VERIFY(sample.target().endsWith("Encrypt=yes;TrustServerCertificate=no;"));
                    sample.password.append(";injected");
                    VERIFY(sample.validate().contains("不支持"));
                } else if (i == 5) {
                    VERIFY(sample.target() == "//127.0.0.1:1521/fixture");
                    sample.name = "service?option";
                    VERIFY(sample.validate().contains("服务名"));
                } else {
                    VERIFY(b.driver == "QPSQL" && sample.target() == "fixture");
                    VERIFY(workspace::matchesKingBase("KingbaseES V8 test"));
                    VERIFY(!workspace::matchesKingBase("PostgreSQL 18") &&
                           !workspace::matchesKingBase("KingbaseESother"));
                }
                f.edit("Name")->setText("test;options");
                VERIFY(f.click("Test") && f.status->text().contains("单个"));
                f.route->setCurrentIndex(0);
                VERIFY(f.edit("Name")->text().isEmpty() && !f.canUse());
            }
            f.type->setCurrentIndex(3);
            VERIFY(!f.route->isVisible());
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

// Optional local copy of a shipped database. Never print profile data or open a device.
bool legacyReference() {
    const auto path = qEnvironmentVariable("TOFU6_V4_REFERENCE");
    if (path.isEmpty())
        return true;
    const QString id = "v4-sample";
    auto cleanup = qScopeGuard([&] { QSqlDatabase::removeDatabase(id); });
    auto db = QSqlDatabase::addDatabase("QSQLITE", id);
    db.setConnectOptions("QSQLITE_OPEN_READONLY");
    db.setDatabaseName(path);
    VERIFY(db.open());
    QJsonArray profiles;
    VERIFY(workspace::legacyProfiles(db, profiles).contains("原版 v4 库"));
    QSqlQuery count(db);
    VERIFY(count.exec("SELECT (SELECT COUNT(*) FROM IpcInfo) + (SELECT COUNT(*) FROM NvrInfo) + "
                      "(SELECT COUNT(*) FROM SearchDeviceInfo)") && count.next());
    VERIFY(profiles.size() == count.value(0).toInt());
    for (const auto &row : profiles) {
        const auto profile = Profile::fromJson(row.toObject());
        VERIFY(!profile.enabled && profile.main.isEmpty() && profile.sub.isEmpty());
        VERIFY(profile.validate().isEmpty());
    }
    qInfo() << "PASS read-only v4 sample, 7 tables, 83 columns, disabled profiles" << profiles.size();
    return true;
}

bool legacyCopy(Store &s, const QDir &out) {
    QTemporaryDir temp;
    VERIFY(temp.isValid());
    const auto source = temp.filePath("video_system.db");
    const auto target = temp.filePath("new.sqlite");
    auto old = QSqlDatabase::addDatabase("QSQLITE", "legacy-fixture");
    old.setDatabaseName(source);
    VERIFY(old.open());
    QSqlQuery q(old);
    // Recreate only the public column names. All records are synthetic.
    const QStringList layout{
        "IpcInfo IpcID IpcName NvrName IpcType IpcCode IpcNetWork IpcAIPort IpcJsonPort "
        "OnvifAddr ProfileToken VideoSource RtspMain RtspSub IpcPosition IpcImage IpcX IpcY "
        "UserName UserPwd IpcEnable IpcMaxDis IpcMaxZoom IpcMinFocalLen IpcZero IpcPtz "
        "IpcPhotoStyle IpcPtzDir",
        "LogInfo LogID TriggerTime UserName LogCh LogType LogContent LogMark",
        "NvrInfo NvrID NvrName NvrType NvrIP UserName UserPwd NvrEnable NvrMark",
        "PollInfo PollID PollGroup RtspMain RtspSub",
        "SearchDeviceInfo IpcID IpcName IpcCode IpcNetWork IpcIpAddress IpcAIPort IpcJsonPort "
        "IpcPosition IpcImage IpcX IpcY UserName UserPwd IpcEnable IpcMaxDis IpcMaxZoom "
        "IpcMinFocalLen IpcZero IpcPtz IpcPtzDir",
        "TargetStatistics SaveTime VideoCh Class1 Class2 Class3 Class4",
        "UserInfo UserName UserPwd UserType Permission1 Permission2 Permission3 Permission4 "
        "Permission5 Permission6 Permission7 UserMark",
    };
    for (auto line : layout) {
        auto fields = line.split(' ');
        const auto table = fields.takeFirst();
        VERIFY(q.exec("CREATE TABLE " + table + "(" + fields.join(',') + ")"));
    }
    QJsonArray empty;
    VERIFY(q.exec("PRAGMA user_version=4") && workspace::legacyProfiles(old, empty).contains("0 条") &&
           empty.isEmpty() && q.exec("PRAGMA user_version=0"));
    VERIFY(q.exec("INSERT INTO NvrInfo(NvrID,NvrName,NvrType,NvrIP,UserPwd) "
                  "VALUES(1,'Recorder','NVR','127.0.0.3','excluded-value')"));
    VERIFY(q.exec("INSERT INTO IpcInfo(IpcID,IpcName,IpcCode,OnvifAddr,IpcAIPort,IpcJsonPort,NvrName,"
                  "RtspMain,UserName) VALUES(1,'Camera','IPC','http://127.0.0.1/onvif',9999,8889,"
                  "'Recorder','excluded-value','excluded-value')"));
    VERIFY(q.exec("INSERT INTO SearchDeviceInfo(IpcID,IpcName,IpcIpAddress,IpcAIPort,IpcJsonPort) "
                  "VALUES(1,'Wide','127.0.0.2',8888,8089)"));
    QSettings().setValue("workspace/ask", true);
    VERIFY(startup(s, [&](Form &f) {
        f.type->setCurrentIndex(1);
        f.d.findChild<QComboBox *>("databaseFileMode")->setCurrentIndex(1);
        VERIFY(f.pick(false, source));
        auto *dest = f.edit("MigrationPath");
        VERIFY(dest && f.click("Test") && !dest->isVisible() && !f.canUse());
        VERIFY(q.exec("PRAGMA user_version=4"));
        VERIFY(f.click("Test") && dest->isVisible() && !f.canUse() && f.status->text().contains("3 条"));
        VERIFY(!f.button("Backup")->isEnabled());
        dest->setText(source);
        VERIFY(f.click("Initialize") && f.status->text().contains("不会被覆盖"));
        dest->setText(target);
        VERIFY(f.confirm(false) && !QFileInfo::exists(target));
        VERIFY(f.confirm(true, [&] { dest->setText(target + ".changed"); }));
        VERIFY(!QFileInfo::exists(target) && !QFileInfo::exists(target + ".changed"));
        dest->setText(target);
        VERIFY(f.confirm(true, [&] { q.exec("UPDATE NvrInfo SET NvrName='Wide'"); }));
        VERIFY(!QFileInfo::exists(target) && !dest->isVisible() && !f.canUse());
        VERIFY(f.click("Test") && !dest->isVisible());
        VERIFY(q.exec("UPDATE NvrInfo SET NvrName='Recorder'"));
        VERIFY(mouse(f.button("Test")) && dest->isVisible());
        VERIFY(f.pick(true, target) && !QFileInfo::exists(target));
        VERIFY(f.d.grab().save(out.filePath("database-original.png")));
        auto contents = [](const QString &file) {
            QFile input(file);
            return input.open(QIODevice::ReadOnly) ? input.readAll() : QByteArray();
        };
        const auto before = contents(source);
        bool reviewed = false;
        QTimer::singleShot(60, &f.d, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("Expected target review");
            reviewed = box->defaultButton() == box->button(QMessageBox::No) &&
                       box->informativeText().contains(QDir::toNativeSeparators(target)) &&
                       mouse(box->button(QMessageBox::Yes));
            if (box->isVisible())
                box->reject();
        });
        VERIFY(!before.isEmpty() && mouse(f.button("Initialize")) && reviewed && f.canUse() &&
               QFileInfo(f.edit("Path")->text()) == QFileInfo(target));
        VERIFY(before == contents(source) && !contents(target).contains("excluded-value"));
        VERIFY(!s.remote() && s.profiles().isEmpty());
        Store copy(target);
        VERIFY(copy.error.isEmpty() && copy.profiles().size() == 3);
        const auto profiles = copy.profiles();
        for (const auto &p : profiles)
            VERIFY(!p.enabled && p.main.isEmpty() && p.sub.isEmpty());
        VERIFY(profiles.first().kind == "IPC" && profiles.first().recorderName == "Recorder" &&
               profiles.first().control == 9999 && profiles.first().data == 8889 &&
               profiles.first().onvifEndpoint == "http://127.0.0.1/onvif");
        VERIFY(profiles.last().kind == "GSS" && profiles.at(1).kind == "NVR");
        copy.db.close();
        return f.click("Local");
    }, true));
    old.close();
    qInfo() << "PASS v4 original schema, rejected duplicates, confirmation, unchanged source,"
               "disabled IPC/NVR/GSS copy and no secrets";
    return true;
}

bool fileWorkspace(Store &s, const QDir &out) {
    QTemporaryDir temp;
    VERIFY(temp.isValid());
    const auto file = temp.filePath("样本 # 100%.sqlite");
    const auto original = s.db.databaseName();
    QSettings().setValue("workspace/ask", true);
    VERIFY(startup(
        s,
        [&](Form &f) {
            f.type->setCurrentIndex(1);
            f.d.findChild<QComboBox *>("databaseFileMode")->setCurrentIndex(1);
            auto *path = f.edit("Path");
            path->setText(original);
            VERIFY(f.click("Test") && !f.canUse());
            path->setText(file);
            VERIFY(f.click("Test") && !f.canUse() && !QFileInfo::exists(file));
            VERIFY(f.confirm(false) && !QFileInfo::exists(file));
            VERIFY(f.confirm(true, [&] { path->setText(file + ".changed"); }));
            VERIFY(!f.canUse() && !QFileInfo::exists(file) && !QFileInfo::exists(file + ".changed"));
            path->setText(file);
            VERIFY(f.confirm(true) && f.canUse() && QFileInfo::exists(file));
            VERIFY(f.d.grab().save(out.filePath("database-file.png")));
            path->setText(file + ".other");
            VERIFY(!f.canUse());
            path->setText(file);
            VERIFY(f.click("Test") && f.canUse());
            VERIFY(QFile::rename(file, file + ".old") && f.click("Use") && !s.remote() &&
                   !QFileInfo::exists(file));
            VERIFY(QFile::rename(file + ".old", file));
            VERIFY(f.click("Test") && f.canUse());
            f.type->setCurrentIndex(0);
            VERIFY(!f.canUse());
            return f.click("Local");
        },
        true));
    s.permissions = 1;
    VERIFY(!workspace::attachFile(s, file).isEmpty() && !s.remote());
    s.permissions = 127;
    VERIFY(startup(
        s,
        [&](Form &f) {
            f.type->setCurrentIndex(1);
            f.d.findChild<QComboBox *>("databaseFileMode")->setCurrentIndex(1);
            f.edit("Path")->setText(file);
            return f.click("Test") && f.canUse() && f.click("Use");
        },
        true));
    VERIFY(QSettings().value("workspace/sqliteFile").toString() == file);
    VERIFY(s.remote() && !s.serverSchema() && s.accounts().databaseName() == original &&
           workspace::displayName(s).contains("样本 # 100%.sqlite"));
    Profile p;
    p.name = "File camera";
    p.kind = "IPC";
    p.ip = "127.0.0.1";
    VERIFY(s.save(p) && s.profiles().size() == 1 && s.alarm(p.ip, 2) > 0);
    QSqlQuery old(s.accounts());
    VERIFY(old.exec("SELECT count(*) FROM device") && old.next() && old.value(0).toInt() == 0);
    old.finish();
    {
        Workbench window(s, 10, true);
        window.show();
        qApp->processEvents();
        const auto copy = temp.filePath("work-copy.sqlite");
        bool confirmed = false;
        QTimer::singleShot(40, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                qFatal("Expected database options");
            Form f{*dialog};
            f.type->setCurrentIndex(1);
            if (QFileInfo(f.edit("Path")->text()) != QFileInfo(file))
                return dialog->reject();
            dialog->findChild<QComboBox *>("databaseFileMode")->setCurrentIndex(1);
            f.edit("Path")->setText(copy);
            QTimer::singleShot(40, dialog, [&] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                if (!box)
                    qFatal("Expected backup confirmation");
                confirmed = box->informativeText().contains(QFileInfo(file).fileName()) &&
                            box->informativeText().contains("work-copy.sqlite") &&
                            box->defaultButton() == box->button(QMessageBox::No);
                box->button(confirmed ? QMessageBox::Yes : QMessageBox::No)->click();
            });
            if (!f.click("Backup"))
                confirmed = false;
            dialog->reject();
        });
        window.findChild<QAbstractButton *>("databaseSettings")->click();
        VERIFY(confirmed && QFileInfo::exists(copy));
        Store backedUp(copy);
        VERIFY(backedUp.error.isEmpty() && backedUp.profiles().size() == 1 &&
               backedUp.profiles().first().name == "File camera");
        qInfo() << "PASS SQLite backup follows active second file and contains its own profile";
    }
    s.db.close();
    VERIFY(s.db.open() && s.profiles().size() == 1 && s.profiles().first().name == p.name);
    s.db.close();
    Store restarted(temp.filePath("next.sqlite"));
    VERIFY(startup(restarted, [&](Form &f) {
        VERIFY(f.type->currentText() == "Sqlite" && f.edit("Path")->text() == file && !f.canUse());
        return f.click("Local");
    }, true));
    VERIFY(!restarted.remote() && QSettings().value("workspace/sqliteFile").toString().isEmpty());
    qInfo() << "PASS SQLite workspace file: create, cancel, missing file, changed selection, permissions, "
               "reopen and isolation";
    return true;
}
bool external(Store &s, const QDir &out, QString kind) {
    const bool byDsn = kind.startsWith("ODBC");
    const bool sqlite = kind == "ODBC", pg = kind == "ODBCpg" || kind == "PostgreSQL";
    const auto secret = sqlite ? QString{} : qEnvironmentVariable("TOFU6_SQL_SECRET");
    const auto dbname = sqlite ? QString("tofu_qa_sqlite") : qEnvironmentVariable("TOFU6_SQL_DB");
    const int port = sqlite ? 0 : qEnvironmentVariableIntValue("TOFU6_SQL_PORT");
    VERIFY(sqlite || (!secret.isEmpty() && port > 1024 && port < 65536));
    VERIFY(sqlite || QRegularExpression("^tofu_qa_[a-f0-9]{12,24}$").match(dbname).hasMatch());
    VERIFY(pg || kind == "MySql" || sqlite);
    const auto name = byDsn ? QString("TofuLocalTest") : dbname;
    const auto backend = byDsn ? QString("ODBC") : kind;
    QTemporaryDir temp;
    VERIFY(temp.isValid());
    if (byDsn) {
        QFile ini(temp.filePath("odbc.ini"));
        VERIFY(ini.open(QIODevice::WriteOnly));
        const auto target = temp.filePath("work.sqlite");
        const QByteArray data =
            QByteArray("[OtherData]\nDriver=SQLite3\nDatabase=") + s.db.databaseName().toUtf8() +
            "\n[TofuLocalTest]\n" +
            (sqlite ? "Driver=SQLite3\nDatabase=" + target.toUtf8() + "\nFKSupport=1\n"
                    : "Driver=PostgreSQL Unicode\nServername=127.0.0.1\nPort=" + QByteArray::number(port) +
                          "\nDatabase=" + dbname.toUtf8() + "\nByteaAsLongVarBinary=1\nCommLog=0\n");
        VERIFY(ini.write(data) == data.size());
        ini.close();
        VERIFY(qputenv("ODBCINI", ini.fileName().toUtf8()));
    }
    QSettings().setValue("workspace/ask", true);
    if (kind == "PostgreSQL") {
        // Only on the disposable loopback instance initialized by test_postgres.py.
        workspace::Connection cfg{workspace::routes(workspace::backends().at(6)).at(1),
                                  name,
                                  "127.0.0.1",
                                  "tofu_fixture",
                                  secret,
                                  port};
        const auto mismatch = workspace::inspect(cfg, true);
        VERIFY(!mismatch.connected && !mismatch.ready && mismatch.message.contains("KingbaseES"));
        cfg.backend = workspace::backends().at(3);
        const auto connection = QUuid::createUuid().toString();
        {
            auto fixture = QSqlDatabase::addDatabase("QPSQL", connection);
            fixture.setHostName(cfg.host);
            fixture.setPort(cfg.port);
            fixture.setDatabaseName(name);
            VERIFY(fixture.open(cfg.user, secret));
            QSqlQuery q(fixture);
            VERIFY(q.exec("CREATE SEQUENCE public.tofu_sentinel"));
            const auto occupied = workspace::inspect(cfg, true);
            VERIFY(occupied.connected && !occupied.ready && occupied.message.contains("未执行初始化"));
            VERIFY(q.exec("DROP SEQUENCE public.tofu_sentinel"));
            // An existing type collides with the third table, after two successful CREATEs.
            VERIFY(q.exec("CREATE TYPE public.event AS ENUM ('temporary')"));
            const auto interrupted = workspace::inspect(cfg, true);
            VERIFY(interrupted.connected && !interrupted.ready && interrupted.message.contains("初始化失败"));
            VERIFY(q.exec("SELECT to_regclass('public.device') IS NULL") && q.next() && q.value(0).toBool());
            VERIFY(q.exec("DROP TYPE public.event"));
        }
        QSqlDatabase::removeDatabase(connection);
        qInfo() << "PASS wrong KingBase endpoint, existing sequence, transactional DDL rollback";
    }
    QString file = s.db.databaseName();
    const auto connections = QSqlDatabase::connectionNames().size();
    VERIFY(startup(
        s,
        [&](Form &f) {
            f.type->setCurrentText(backend);
            VERIFY(f.type->currentText() == backend);
            if (sqlite) {
                VERIFY(!f.edit("Host")->isVisible() && f.button("Initialize")->isVisible());
                f.edit("Name")->setText("OtherData");
                VERIFY(f.click("Test") && f.done() && f.status->text().contains("未执行初始化") &&
                       !f.canUse());
                VERIFY(f.confirm(true) && !f.canUse() && !s.db.tables().contains("tofu_workspace"));
            }
            f.edit("Host")->setText("127.0.0.1");
            f.edit("User")->setText("tofu_fixture");
            f.port->setValue(port);
            f.edit("Name")->setText(name);
            f.edit("Password")->setText(secret);
            VERIFY(f.click("Test") && f.done() && f.status->text().contains("数据库为空"));
            VERIFY(!f.canUse() && f.confirm(false));
            VERIFY(f.confirm(true, [&] { f.edit("Name")->setText(name + "_changed"); }));
            VERIFY(!f.canUse());
            f.edit("Name")->setText(name);
            VERIFY(f.click("Test") && f.done() && f.status->text().contains("数据库为空"));
            VERIFY(f.confirm(true) && f.status->text().contains("初始化完成") && f.canUse());
            VERIFY(f.click("Test"));
            f.edit("Name")->setText(name + "_changed");
            VERIFY(f.done() && !f.canUse() && f.status->text().isEmpty());
            f.edit("Name")->setText(name);
            VERIFY(f.click("Test") && f.done() && f.status->text().contains("结构完整"));
            VERIFY(f.d.grab().save(out.filePath("database-" + kind + ".png")));
            if (byDsn)
                f.edit("Name")->setText(name + "Other");
            else
                f.port->setValue(port + 1);
            VERIFY(!f.canUse());
            VERIFY(f.click("Local"));
            return true;
        },
        true));
    QSettings().sync();
    QFile pref(QSettings().fileName());
    VERIFY(pref.open(QIODevice::ReadOnly) && (secret.isEmpty() || !pref.readAll().contains(secret.toUtf8())));
    VERIFY(!s.remote() && QSqlDatabase::connectionNames().size() == connections);
    VERIFY(startup(
        s,
        [&](Form &f) {
            VERIFY(f.type->currentText() == backend && f.edit("Name")->text() == name &&
                   (byDsn || f.port->value() == port) && f.edit("Password")->text().isEmpty());
            f.edit("Password")->setText(secret);
            VERIFY(f.click("Test") && f.done() && f.click("Use"));
            return true;
        },
        true));
    VERIFY(s.remote() && s.db.databaseName() == name && s.accounts().databaseName() == file);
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
        else {
            auto *more = view.findChild<QToolButton *>("journalMore");
            VERIFY(more && more->isVisible());
            more->click();
            qApp->processEvents();
        }
        auto *filter = view.findChild<QLineEdit *>("journalFilter");
        VERIFY(filter && filter->isVisible());
        filter->setText("127.0.0");
        view.refresh();
        auto *rows = view.findChild<QTableWidget *>("journalTable");
        VERIFY(rows && rows->rowCount() > 0);
        VERIFY(view.saveCsv(out.filePath(kind + (logs ? "-journal.csv" : "-stats.csv"))));
        VERIFY(view.grab().save(out.filePath(kind + (logs ? "-journal.png" : "-stats.png"))));
    }
    QSqlQuery local(s.accounts());
    VERIFY(local.exec("SELECT count(*) FROM event") && local.next() && !local.value(0).toInt());
    workspace::Connection cfg{workspace::backends()[byDsn ? 0 : kind == "MySql" ? 2 : 3],
                              name,
                              "127.0.0.1",
                              "tofu_fixture",
                              secret,
                              port};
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
    if (pg) {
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
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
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
    if (argc == 3)
        return external(store, out, app.arguments()[2]) ? 0 : 1;
    return local(store, out) && legacyCopy(store, out) && legacyReference() && fileWorkspace(store, out)
               ? 0 : 1;
}
