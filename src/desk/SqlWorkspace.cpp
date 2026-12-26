#include "simulation/Isolation.h"
#include "SqlWorkspace.h"
#include "Store.h"
#include "Language.h"
#include <QHostAddress>
#include <QRegularExpression>
#include <QUuid>

namespace workspace {
const QList<Backend> &backends() {
    // Same order as the original configuration dialog. ODBC names denote configured data sources.
    static const QList<Backend> list{{"ODBC", "QODBC", 0},
                                     {"Sqlite", "QSQLITE", 0},
                                     {"MySql", "QMYSQL", 3306},
                                     {"PostgreSQL", "QPSQL", 5432},
                                     {"SqlServer", "QODBC", 1433},
                                     {"Oracle", "QODBC", 1521},
                                     {"KingBase", "QKINGBASE", 54321}};
    return list;
}

QList<Backend> routes(const Backend &base) {
    QList<Backend> choices{base};
    if (base.label == "SqlServer")
        choices.append({base.label, "QODBC", 1433, Route::SqlServer18});
    if (base.label == "Oracle")
        choices.append({base.label, "QOCI", 1521, Route::OracleService});
    if (base.label == "KingBase")
        choices.append({base.label, "QPSQL", 54321, Route::KingBasePg});
    return choices;
}
bool matchesKingBase(const QString &version) {
    return version.trimmed().startsWith("KingbaseES ", Qt::CaseInsensitive);
}

bool Connection::sameAs(const Connection &other) const {
    return backend.label == other.backend.label && backend.driver == other.backend.driver &&
           backend.route == other.backend.route && name == other.name && host == other.host &&
           port == other.port && user == other.user && password == other.password;
}
QString Connection::target() const {
    const auto address = host.contains(':') ? "[" + host + "]" : host;
    if (backend.route == Route::SqlServer18)
        return "DRIVER={ODBC Driver 18 for SQL Server};SERVER=tcp:" + address + "," + QString::number(port) +
               ";DATABASE={" + name + "};Encrypt=yes;TrustServerCertificate=no;";
    if (backend.route == Route::OracleService)
        return "//" + address + ":" + QString::number(port) + "/" + name;
    return name;
}
QString Connection::validate() const {
    const auto bad = [](const QString &v) { return v.contains(QRegularExpression("[\\x00-\\x1f\\x7f]")); };
    if (name.isEmpty() || name.size() > 128 || name != name.trimmed() || bad(name) ||
        name.contains(QRegularExpression("[;={}\\\\/]")) || name.endsWith(".dsn", Qt::CaseInsensitive))
        return ui::text("请填写单个数据库名或已配置的数据源名。");
    if (backend.route == Route::OracleService &&
        !QRegularExpression("^[A-Za-z0-9_][A-Za-z0-9_.-]*$").match(name).hasMatch())
        return ui::text("请输入单个 Oracle 服务名。");
    if (!backend.dsn()) {
        QHostAddress ip(host);
        const bool dns = QRegularExpression("^[A-Za-z0-9][A-Za-z0-9.-]{0,252}$").match(host).hasMatch();
        if ((ip.isNull() && !dns) || ip.isMulticast() || ip == QHostAddress::Any ||
            ip == QHostAddress::Broadcast || ip == QHostAddress::AnyIPv4 || ip == QHostAddress::AnyIPv6 ||
            !ip.scopeId().isEmpty() || port < 1 || port > 65535)
            return ui::text("请核对数据库主机和端口。");
        if (user.trimmed().isEmpty() || password.isEmpty())
            return ui::text("请输入数据库账号和密码。");
    }
    if (bad(user) || bad(password) ||
        (backend.driver == "QODBC" &&
         (user.contains(';') || password.contains(';') || user.contains('{') || password.contains('{') ||
          user.contains('}') || password.contains('}'))))
        return ui::text("账号或密码包含此驱动不支持的字符。");
    if (!QSqlDatabase::isDriverAvailable(backend.driver))
        return ui::text("未安装数据库驱动 %1。").arg(backend.driver);
    return {};
}
namespace {
bool isPg(const QSqlDatabase &db) {
    return db.driverName() == "QPSQL" || db.driver()->property("workspacePostgreSQL").toBool();
}
bool isSqliteDsn(const QSqlDatabase &db) {
    return db.driverName() == "QODBC" && db.driver()->property("workspaceSQLite").toBool();
}
QString connectTo(QSqlDatabase &db, const Connection &server) {
    if (isolation::simulated())
        return isolation::notice();
    db.setDatabaseName(server.target());
    if (!server.backend.dsn() && server.backend.route != Route::SqlServer18 &&
        server.backend.route != Route::OracleService) {
        db.setHostName(server.host);
        db.setPort(server.port);
    }
    if (server.backend.driver == "QMYSQL")
        db.setConnectOptions("MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=10;MYSQL_OPT_WRITE_TIMEOUT="
                             "10;CLIENT_FOUND_ROWS");
    else if (server.backend.driver == "QPSQL")
        db.setConnectOptions("connect_timeout=5");
    else if (server.backend.driver == "QODBC")
        db.setConnectOptions("SQL_ATTR_LOGIN_TIMEOUT=5;SQL_ATTR_CONNECTION_TIMEOUT=10");
    if (!db.open(server.user, server.password))
        return ui::text("连接失败，请核对驱动、地址、数据库名和登录信息。");
    QSqlQuery q(db);
    if (server.backend.driver == "QPSQL") {
        // Do not treat any server accepting the wire protocol as the selected product.
        const bool king = server.backend.route == Route::KingBasePg;
        if (!q.exec("SELECT pg_catalog.version(),pg_catalog.current_database()") || !q.next() ||
            q.value(1).toString() != server.name ||
            !(king ? matchesKingBase(q.value(0).toString())
                   : q.value(0).toString().startsWith("PostgreSQL ")))
            return ui::text(king ? "无法确认 KingbaseES 服务及库名，已停止连接。"
                                 : "无法确认 PostgreSQL 服务及库名，已停止连接。");
        q.finish();
    }
    if (server.backend.label == "ODBC") {
        if (q.exec("SELECT sqlite_version()") && q.next() && !q.value(0).toString().isEmpty()) {
            q.finish();
            if (!q.exec("PRAGMA foreign_keys=ON") || !q.exec("PRAGMA foreign_keys") || !q.next() ||
                q.value(0).toInt() != 1)
                return ui::text("无法启用 SQLite 外键约束，未使用该数据源。");
            db.driver()->setProperty("workspaceSQLite", true);
        } else if (q.exec("SELECT version()") && q.next() &&
                   q.value(0).toString().startsWith("PostgreSQL ")) {
            db.driver()->setProperty("workspacePostgreSQL", true);
        }
        q.finish();
    }
    if (isPg(db) && (!q.exec("SET search_path TO public") || !q.exec("SET statement_timeout TO 12000")))
        return ui::text("数据库会话设置失败。");
    if (server.backend.driver == "QMYSQL" && !q.exec("SET NAMES utf8mb4"))
        return ui::text("数据库会话设置失败。");
    return {};
}

QStringList schema(bool pg, bool sqlite) {
    const QString id = sqlite ? "INTEGER PRIMARY KEY"
                       : pg   ? "BIGSERIAL PRIMARY KEY"
                              : "BIGINT PRIMARY KEY AUTO_INCREMENT";
    const QString blob = sqlite ? "BLOB" : pg ? "BYTEA" : "LONGBLOB";
    const QString text = pg || sqlite ? "TEXT" : "LONGTEXT";
    QStringList tables{
        "CREATE TABLE device(id " + id + ",name VARCHAR(255) NOT NULL UNIQUE,profile " + text + " NOT NULL)",
        "CREATE TABLE diary(id " + id + ",stamp VARCHAR(32),module VARCHAR(160),source VARCHAR(255),note " +
            text + ",channel INTEGER NOT NULL DEFAULT 0,operator_name VARCHAR(255))",
        "CREATE TABLE event(id " + id +
            ",stamp VARCHAR(32),source VARCHAR(255),kind VARCHAR(80),frame TEXT,data " + blob +
            ",ack INTEGER DEFAULT 0,channel INTEGER NOT NULL DEFAULT 0)",
        "CREATE TABLE hourly(hour VARCHAR(32),source VARCHAR(255),kind VARCHAR(80),class_id INTEGER,"
        "amount BIGINT NOT NULL, channel INTEGER NOT NULL DEFAULT 0,PRIMARY "
        "KEY(hour,source,kind,class_id,channel))",
        "CREATE TABLE device_hourly(source VARCHAR(255),port INTEGER,channel INTEGER,day VARCHAR(10),hour "
        "INTEGER,"
        "c1 BIGINT NOT NULL,c2 BIGINT NOT NULL,c3 BIGINT NOT NULL,c4 BIGINT NOT NULL,PRIMARY "
        "KEY(source,port,channel,day,hour))",
        "CREATE TABLE image_map(id " + id + ",name VARCHAR(255) NOT NULL UNIQUE,photo " + blob +
            " NOT NULL,thumb " + blob + " NOT NULL)",
        "CREATE TABLE image_pin(device BIGINT PRIMARY KEY,image BIGINT NOT NULL,x INTEGER,y INTEGER,"
        "diameter REAL DEFAULT 0,heading REAL DEFAULT 0,angle REAL DEFAULT 0,"
        "FOREIGN KEY(device) REFERENCES device(id) ON DELETE CASCADE,"
        "FOREIGN KEY(image) REFERENCES image_map(id) ON DELETE CASCADE)",
        "CREATE TABLE image_map_state(id INTEGER PRIMARY KEY,chosen BIGINT,meters REAL)",
        "CREATE TABLE tofu_workspace(revision INTEGER NOT NULL PRIMARY KEY)"};
    if (!pg && !sqlite)
        for (QString &s : tables)
            s += " ENGINE=InnoDB DEFAULT CHARACTER SET utf8mb4 COLLATE utf8mb4_bin";
    tables << "CREATE INDEX event_idx ON event(stamp,source)"
           << "CREATE INDEX event_kind_stamp ON event(kind,stamp)"
           << "CREATE INDEX diary_idx ON diary(stamp)"
           << "CREATE INDEX event_channel_idx ON event(kind,channel,stamp)"
           << "CREATE INDEX diary_channel_idx ON diary(channel,stamp)"
           << "INSERT INTO image_map_state VALUES(1,0,1)"
           << "INSERT INTO tofu_workspace VALUES(1)";
    return tables;
}

bool compatible(QSqlDatabase &db) {
    QSqlQuery q(db);
    if (!q.exec("SELECT revision FROM tofu_workspace") || !q.next() || q.value(0).toInt() != 1 || q.next())
        return false;
    for (const auto &sql : {"SELECT id,name,profile FROM device",
                            "SELECT id,stamp,module,source,note,channel,operator_name FROM diary",
                            "SELECT id,stamp,source,kind,frame,data,ack,channel FROM event",
                            "SELECT hour,source,kind,class_id,channel,amount FROM hourly",
                            "SELECT source,port,channel,day,hour,c1,c2,c3,c4 FROM device_hourly",
                            "SELECT id,name,photo,thumb FROM image_map",
                            "SELECT device,image,x,y,diameter,heading,angle FROM image_pin",
                            "SELECT id,chosen,meters FROM image_map_state"})
        if (!q.exec(QString::fromLatin1(sql) + " WHERE 1=0"))
            return false;
    return q.exec("SELECT id FROM image_map_state WHERE id=1") && q.next() && !q.next();
}
QString accessProblem(QSqlDatabase &db, bool initializing = false) {
    const auto message = ui::text("无法确认工作库写入权限，请检查账号、表和序列权限或只读设置。");
    const bool pg = isPg(db);
    QSqlQuery q(db);
    if (isSqliteDsn(db)) {
        if (!initializing && !db.transaction())
            return message;
        const bool writable = q.exec("UPDATE tofu_workspace SET revision=revision WHERE 1=0");
        q.finish();
        if ((!initializing && !db.rollback()) || !writable)
            return message;
        return {};
    }
    if (!q.exec(pg ? "SELECT current_setting('transaction_read_only')='off'"
                   : "SELECT @@global.read_only=0") ||
        !q.next() || !q.value(0).toBool())
        return message;
    // Probe privileges without writing dummy rows or advancing a server sequence.
    if (pg) {
        QStringList checks;
        for (const auto &table : QStringList{"device", "event", "diary", "image_map"})
            checks << "has_sequence_privilege(pg_get_serial_sequence('public." + table + "','id'),'USAGE')";
        for (const auto &table : QStringList{"device", "diary", "event", "hourly", "device_hourly",
                                             "image_map", "image_pin", "image_map_state"}) {
            if (table != "image_map_state")
                checks << "has_table_privilege('public." + table + "','INSERT')";
            if (table != "diary" && table != "image_map")
                checks << "has_table_privilege('public." + table + "','UPDATE')";
            if (table != "device_hourly" && table != "image_map_state")
                checks << "has_table_privilege('public." + table + "','DELETE')";
        }
        if (!q.exec("SELECT " + checks.join(" AND ")) || !q.next() || !q.value(0).toBool())
            return message;
    } else {
        for (const auto &pair : QList<QPair<QString, QString>>{{"device", "name"},
                                                               {"diary", ""},
                                                               {"event", "ack"},
                                                               {"hourly", "amount"},
                                                               {"device_hourly", "c1"},
                                                               {"image_map", ""},
                                                               {"image_pin", "x"},
                                                               {"image_map_state", "chosen"}}) {
            const auto &table = pair.first;
            if (table != "image_map_state" &&
                !q.exec("EXPLAIN INSERT INTO " + table + " SELECT * FROM " + table + " WHERE 1=0"))
                return message;
            if (!pair.second.isEmpty() &&
                !q.exec("EXPLAIN UPDATE " + table + " SET " + pair.second + "=" + pair.second + " WHERE 1=0"))
                return message;
            if (table != "device_hourly" && table != "image_map_state" &&
                !q.exec("EXPLAIN DELETE FROM " + table + " WHERE 1=0"))
                return message;
        }
    }
    return {};
}
Result check(QSqlDatabase &db, const Connection &s, bool create) {
    const auto issue = connectTo(db, s);
    if (!issue.isEmpty())
        return {issue};
    const bool pg = isPg(db), sqlite = isSqliteDsn(db);
    if (!s.backend.native() && !pg && !sqlite) {
        QSqlQuery q(db);
        if (s.backend.label == "Oracle" || s.backend.label == "SqlServer") {
            const auto sql = s.backend.label == "Oracle"
                                 ? "SELECT SYS_CONTEXT('USERENV','SERVICE_NAME') FROM dual"
                                 : "SELECT DB_NAME()";
            if (!q.exec(sql) || !q.next() || q.value(0).toString().trimmed().isEmpty())
                return {ui::text("已连接，但测试查询失败。")};
            return {
                ui::text("连接成功，服务器返回的库名或服务名为 %1。仅测试连接。").arg(q.value(0).toString()),
                true};
        }
        if (!q.exec("SELECT 1") || !q.next() || q.value(0).toInt() != 1)
            return {ui::text("已连接，但测试查询失败。")};
        return {ui::text("连接成功。此驱动只支持连接测试。"), true};
    }
    QSqlQuery query(db);
    if (!query.exec(
            sqlite
                ? "SELECT name FROM sqlite_master WHERE type IN ('table','view') AND name NOT LIKE 'sqlite_%'"
            // information_schema.tables hides relations on which the user has no privileges.
            : pg ? "SELECT c.relname FROM pg_catalog.pg_class c JOIN pg_catalog.pg_namespace n "
                   "ON n.oid=c.relnamespace WHERE n.nspname='public' AND c.relkind IN "
                   "('r','p','f','v','m','S')"
                 : "SELECT table_name FROM information_schema.tables WHERE table_schema=DATABASE()"))
        return {ui::text("已连接，但测试查询失败。")};
    QStringList tables;
    while (query.next())
        tables << query.value(0).toString();
    if (query.lastError().isValid())
        return {ui::text("已连接，但测试查询失败。")};
    query.finish();
    if (tables.contains("tofu_workspace") && compatible(db)) {
        const auto denied = accessProblem(db);
        if (!denied.isEmpty())
            return {denied, true};
        return {ui::text("连接成功，工作库结构完整，已有数据保持不变。"), true, true};
    }
    if (!tables.isEmpty())
        return {ui::text(pg ? "连接成功，已有 %1 个数据表、视图或序列。非空或结构不兼容，未执行初始化。"
                            : "连接成功，已有 %1 张表。非空或结构不兼容，未执行初始化。")
                    .arg(tables.size()),
                true};
    if (!create)
        return {ui::text("连接成功，数据库为空。请确认后初始化。"), true};
    // PostgreSQL supports transactional DDL. A MySQL DDL failure may leave a partial, unusable schema.
    if ((pg || sqlite) && !db.transaction())
        return {ui::text("无法开始初始化事务。"), true};
    for (const auto &statement : schema(pg, sqlite)) {
        if (!query.exec(statement)) {
            if (pg || sqlite)
                db.rollback();
            return {ui::text("初始化失败，请检查建表权限和剩余表。未删除已有数据。"), true};
        }
    }
    // Verify in the same transaction. On transactional backends no failed probe should leave tables.
    query.finish();
    const auto denied =
        compatible(db) ? accessProblem(db, true) : ui::text("初始化结果未确认，请重新测试连接。");
    if (!denied.isEmpty()) {
        if (pg || sqlite)
            db.rollback();
        return {denied, true};
    }
    if ((pg || sqlite) && !db.commit()) {
        db.rollback();
        return {ui::text("初始化结果未确认，请重新测试连接。"), true};
    }
    return {ui::text("初始化完成。已核对工作库表和字段。"), true, true};
}
} // namespace

Result inspect(const Connection &server, bool create) {
    const QString problem = server.validate();
    if (!problem.isEmpty())
        return {problem};
    const auto id = QUuid::createUuid().toString();
    Result result;
    {
        auto db = QSqlDatabase::addDatabase(server.backend.driver, id);
        result = check(db, server, create);
        db.close();
    }
    QSqlDatabase::removeDatabase(id);
    return result;
}

QString attach(Store &store, const Connection &server) {
    if (!server.backend.workspaceCapable() || store.permissions != 127 || store.remote())
        return ui::text("当前会话不能切换工作库。");
    auto error = server.validate();
    if (!error.isEmpty())
        return error;
    const auto id = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase(server.backend.driver, id);
        error = connectTo(db, server);
        if (error.isEmpty() &&
            ((!server.backend.native() && !isPg(db) && !isSqliteDsn(db)) || !compatible(db)))
            error = ui::text("工作库结构不兼容，请先测试连接并检查表结构。");
        if (error.isEmpty())
            error = accessProblem(db);
        if (error.isEmpty()) {
            store.useWorkspace(db);
            return {};
        }
    }
    QSqlDatabase::removeDatabase(id);
    return error;
}
} // namespace workspace
