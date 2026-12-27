#include "Store.h"
#include "video/VideoPage.h"
#include <QHostAddress>
#include <cmath>
#include <limits>
#include <utility>

namespace {
int boundChannel(int channel) {
    return channel > 0 && channel <= VideoPage::ChannelCount ? channel : 0;
}

// SQLite cannot extend a primary key with ALTER COLUMN. Rebuild the v0.10 hourly
// table in the caller's schema transaction. Never repartition old totals by IP.
QString migrateChannelColumns(QSqlDatabase db) {
    QSqlQuery q(db);
    for (const auto &name : {QStringLiteral("diary"), QStringLiteral("event")}) {
        if (!db.record(name).contains("channel") &&
            !q.exec("ALTER TABLE " + name + " ADD COLUMN channel INTEGER NOT NULL DEFAULT 0"))
            return q.lastError().text();
    }
    // Do not infer an identity from a bracketed prefix in historical free text.
    if (!db.record("diary").contains("operator_name") &&
        !q.exec("ALTER TABLE diary ADD COLUMN operator_name TEXT"))
        return q.lastError().text();
    const auto fields = db.record("hourly");
    if (fields.contains("channel"))
        return {};
    if (fields.count() != 5)
        return "小时统计表结构无法识别，已撤回升级。";
    QStringList restore;
    if (!q.exec("SELECT sql FROM sqlite_master WHERE tbl_name='hourly' "
                "AND type IN ('index','trigger') AND sql IS NOT NULL"))
        return q.lastError().text();
    while (q.next())
        restore.append(q.value(0).toString());
    q.finish();
    const QStringList steps = {
        "CREATE TABLE hourly_channel_upgrade(hour TEXT,source TEXT,kind TEXT,class_id INTEGER,"
        "amount INTEGER NOT NULL,channel INTEGER NOT NULL DEFAULT 0,"
        "PRIMARY KEY(hour,source,kind,class_id,channel))",
        "INSERT INTO hourly_channel_upgrade(hour,source,kind,class_id,amount) "
        "SELECT hour,source,kind,class_id,amount FROM hourly",
        "DROP TABLE hourly", "ALTER TABLE hourly_channel_upgrade RENAME TO hourly"};
    for (const auto &step : steps + restore)
        if (!q.exec(step))
            return q.lastError().text();
    return {};
}
} // namespace

bool Profile::validOnvif(const QString &ip, const QString &endpoint) {
    const QHostAddress address(ip);
    const QUrl url(endpoint, QUrl::StrictMode);
    const auto path = url.path();
    return address.protocol() == QAbstractSocket::IPv4Protocol && address.toString() == ip &&
           (address.toIPv4Address() >> 24) > 0 && address.toIPv4Address() < 0xe0000000u &&
           endpoint.size() <= 2048 && url.isValid() && url.host() == ip && url.port(80) > 0 &&
           (url.scheme() == "http" || url.scheme() == "https") && url.userInfo().isEmpty() &&
           !url.authority().contains('@') && !url.hasQuery() && !url.hasFragment() &&
           !path.startsWith("//") && !path.contains('?') && !path.contains('#') &&
           !path.contains(QRegularExpression("[\\x00-\\x1f\\x7f]"));
}

QString Profile::validate() const {
    if (!onvifEndpoint.isEmpty() && !validOnvif(ip, onvifEndpoint))
        return "ONVIF 服务须为本设备的 HTTP 或 HTTPS 地址，不能包含账号、密码、查询参数或片段。";
    if (scanDirection < -1 || scanDirection > 1 || (kind == "NVR" && scanDirection != -1))
        return "请核对档案的云台安装方向。";
    if (!recorderName.isEmpty() &&
        (kind != "IPC" || recorderName.size() > 80 || recorderName != recorderName.trimmed() ||
         recorderName.contains(QRegularExpression(R"([\x00-\x1f\x7f])"))))
        return "请核对摄像机的录像机名称。";
    if (!ipcType.isEmpty() && ipcType != "AI-Camera" && ipcType != "Littro-IPC")
        return "请选择有效的摄像机类型。";
    if (name.trimmed().isEmpty() || name.size() > 80 || group.size() > 80 || vendor.size() > 100 ||
        model.size() > 100 || note.size() > 512 || !QStringList{"IPC", "NVR", "GSS"}.contains(kind))
        return "请检查设备名称、分组和类型。";
    QHostAddress addr(ip);
    if (ip.split('.').size() != 4 || addr.protocol() != QAbstractSocket::IPv4Protocol ||
        addr.toString() != ip || !(addr.toIPv4Address() >> 24) || addr.toIPv4Address() >= 0xe0000000u)
        return "请输入单台设备的 IPv4 地址。";
    if (control < 1 || control > 65535 || data < 1 || data > 65535)
        return "端口范围为 1 至 65535。";
    for (const QString &url : {main, sub}) {
        if (url.isEmpty())
            continue;
        QUrl u(url, QUrl::StrictMode);
        if (!u.isValid() || u.host().isEmpty() ||
            !QStringList{"rtsp", "rtsps", "http", "https"}.contains(u.scheme()) || !u.userInfo().isEmpty() ||
            u.hasQuery() || u.hasFragment() || url.size() > 2048)
            return "档案只保存无账号、密码、查询参数的 RTSP 或 HTTP 地址。私密地址请在视频页临时输入。";
    }
    if (located &&
        (!std::isfinite(lat) || !std::isfinite(lon) || std::abs(lat) > 85.05112878 || std::abs(lon) > 180))
        return "地图经纬度超出范围。";
    return {};
}
QJsonObject Profile::toJson() const {
    QJsonObject profile{{"name", name},       {"ip", ip},       {"type", kind},       {"group", group},
                        {"main", main},       {"sub", sub},     {"control", control}, {"data", data},
                        {"vendor", vendor},   {"model", model}, {"note", note},       {"enabled", enabled},
                        {"located", located}, {"lat", lat},     {"lon", lon}};
    if (!recorderName.isEmpty())
        profile.insert("recorderName", recorderName);
    if (!ipcType.isEmpty())
        profile.insert("ipcType", ipcType);
    if (scanDirection >= 0)
        profile.insert("scanReversed", scanDirection == 1);
    if (!onvifEndpoint.isEmpty())
        profile.insert("onvifEndpoint", onvifEndpoint);
    return profile;
}
Profile Profile::fromJson(const QJsonObject &o) {
    Profile p;
    p.name = o["name"].toString().trimmed();
    p.ip = o["ip"].toString().trimmed();
    p.kind = o["type"].toString("IPC");
    p.ipcType = o["ipcType"].toString();
    p.recorderName = o["recorderName"].toString();
    if (o["scanReversed"].isBool())
        p.scanDirection = o["scanReversed"].toBool() ? 1 : 0;
    p.onvifEndpoint = o["onvifEndpoint"].toString().trimmed();
    p.group = o["group"].toString();
    p.main = o["main"].toString().trimmed();
    p.sub = o["sub"].toString().trimmed();
    p.control = o["control"].toInt(8888);
    p.data = o["data"].toInt(8089);
    p.located = o["located"].toBool();
    p.vendor = o["vendor"].toString().trimmed();
    p.model = o["model"].toString().trimmed();
    p.note = o["note"].toString().trimmed();
    p.enabled = o["enabled"].toBool(true);
    p.lat = o["lat"].toDouble();
    p.lon = o["lon"].toDouble();
    return p;
}
Store::Store(const QString &path) {
    db = QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString());
    db.setDatabaseName(path);
    db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=3000");
    if (!db.open()) {
        error = db.lastError().text();
        return;
    }
    QSqlQuery q(db);
    if (!q.exec("PRAGMA journal_mode=WAL")) {
        error = q.lastError().text();
        return;
    }
    q.finish();
    error = initializeSchema(db);
}

Store::~Store() {
    // Qt's registry holds its own reference. Release both the active workspace
    // and any local account store before Windows removes the session directory.
    auto release = [](QSqlDatabase &connection) {
        const auto id = connection.connectionName();
        if (id.isEmpty())
            return;
        connection.close();
        connection = QSqlDatabase();
        QSqlDatabase::removeDatabase(id);
    };
    release(db);
    release(local);
}
QString Store::initializeSchema(QSqlDatabase db) {
    if (!db.transaction())
        return db.lastError().text();
    QSqlQuery q(db);
    const QStringList ddl = {
        "CREATE TABLE IF NOT EXISTS local_operator(id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE "
        "NOCASE, salt BLOB, verifier BLOB,rights INTEGER NOT NULL, note TEXT, active INTEGER NOT NULL)",
        "CREATE TABLE IF NOT EXISTS device (id INTEGER PRIMARY KEY, name TEXT NOT NULL "
        "UNIQUE, profile TEXT NOT NULL)",
        "CREATE TABLE IF NOT EXISTS diary (id INTEGER PRIMARY KEY, stamp TEXT, module "
        "TEXT, source TEXT, note TEXT, channel INTEGER NOT NULL DEFAULT 0, operator_name TEXT)",
        "CREATE TABLE IF NOT EXISTS event (id INTEGER PRIMARY KEY, stamp TEXT, source "
        "TEXT, kind TEXT, frame TEXT, data BLOB, ack INTEGER DEFAULT 0, channel INTEGER NOT NULL DEFAULT 0)",
        "CREATE TABLE IF NOT EXISTS hourly (hour TEXT,source TEXT,kind TEXT,class_id "
        "INTEGER,amount INTEGER NOT NULL,channel INTEGER NOT NULL DEFAULT 0,"
        "PRIMARY KEY(hour,source,kind,class_id,channel))",
        "CREATE INDEX IF NOT EXISTS event_idx ON event(stamp, source)",
        "CREATE INDEX IF NOT EXISTS event_kind_stamp ON event(kind, stamp)",
        "CREATE INDEX IF NOT EXISTS diary_idx ON diary(stamp)"};
    for (const QString &s : ddl) {
        if (!q.exec(s)) {
            const auto message = q.lastError().text();
            db.rollback();
            return message;
        }
    }
    const auto migration = migrateChannelColumns(db);
    if (!migration.isEmpty() ||
        !q.exec("CREATE INDEX IF NOT EXISTS event_channel_idx ON event(kind,channel,stamp)") ||
        !q.exec("CREATE INDEX IF NOT EXISTS diary_channel_idx ON diary(channel,stamp)")) {
        const auto message = migration.isEmpty() ? q.lastError().text() : migration;
        db.rollback();
        return message;
    }
    if (db.commit())
        return {};
    const auto message = db.lastError().text();
    db.rollback();
    return message;
}
QList<Profile> Store::profiles() const {
    QList<Profile> list;
    QSqlQuery q(db);
    q.exec("SELECT id,profile FROM device ORDER BY lower(name),id");
    while (q.next()) {
        auto p = Profile::fromJson(QJsonDocument::fromJson(q.value(1).toByteArray()).object());
        p.id = q.value(0).toInt();
        list.append(p);
    }
    return list;
}
bool Store::fail(const QString &message) {
    error = message;
    emit errorOccurred(error);
    return false;
}
bool Store::write(const Profile &p) {
    const QString issue = p.validate();
    if (!issue.isEmpty())
        return fail(issue);
    QSqlQuery q(db);
    q.prepare(p.id ? "UPDATE device SET name=?,profile=? WHERE id=?"
                   : "INSERT INTO device(name,profile) VALUES(?,?)");
    q.addBindValue(p.name);
    q.addBindValue(QString::fromUtf8(QJsonDocument(p.toJson()).toJson(QJsonDocument::Compact)));
    if (p.id)
        q.addBindValue(p.id);
    if (!q.exec() || q.numRowsAffected() != 1)
        return fail("设备名称不可重复，请检查档案。 " + q.lastError().text());
    return true;
}
bool Store::save(Profile p) {
    if (!write(p))
        return false;
    log("设备档案", p.id ? "修改档案" : "新增档案", p.ip);
    emit devicesChanged();
    return true;
}
static QString readProfile(const QJsonValue &v, int row, Profile &profile) {
    const auto o = v.toObject();
    auto reject = [&](const QString &column) {
        return QString("第 %1 条档案的 %2 无效，已取消整批导入。").arg(row).arg(column);
    };
    if (!v.isObject())
        return reject("JSON 对象");
    for (auto key : {"name", "ip", "group", "type", "main", "sub", "vendor", "model", "note", "ipcType",
                     "onvifEndpoint", "recorderName"})
        if (o.contains(key) && !o.value(key).isString())
            return reject(key);
    for (auto key : {"control", "data"})
        if (o.contains(key) && (o.value(key).toInt() < 1 || o.value(key).toInt() > 65535))
            return reject(key);
    if (o.contains("scanReversed") && !o["scanReversed"].isBool())
        return reject("scanReversed");
    if (o.contains("enabled") && !o["enabled"].isBool())
        return reject("enabled");
    if (o.contains("located") && !o.value("located").isBool())
        return reject("located");
    for (auto key : {"lat", "lon"})
        if ((o.contains(key) || o.value("located").toBool()) && !o.value(key).isDouble())
            return reject(key);
    profile = Profile::fromJson(o);
    const QString issue = profile.validate();
    if (!issue.isEmpty())
        return QString("第 %1 条档案导入失败。%2").arg(row).arg(issue);
    return {};
}

bool Store::importProfiles(const QJsonArray &list) {
    if (list.isEmpty() || list.size() > 2000)
        return fail("请导入 1 至 2000 条设备档案。");
    if (!db.transaction())
        return fail(db.lastError().text());
    int row = 0;
    for (const auto &v : list) {
        ++row;
        Profile profile;
        const auto issue = readProfile(v, row, profile);
        if (!issue.isEmpty()) {
            db.rollback();
            return fail(issue);
        }
        if (!write(profile)) {
            db.rollback();
            return false;
        }
    }
    if (!db.commit()) {
        db.rollback();
        return fail(db.lastError().text());
    }
    log("设备档案", QString("导入 %1 条档案").arg(list.size()));
    emit devicesChanged();
    return true;
}
bool Store::replaceProfiles(const QString &kind, const QList<Profile> &expected, const QJsonArray &batch) {
    const QString invalid = "替换需要系统设置权限、单一设备类型和 1 至 2000 条有效档案。";
    const QString changed = "该类别的档案已变化，未执行替换。请重新核对。";
    const QString failed = "无法替换档案，请检查工作库及设备名称是否重复。";
    if (!(permissions & 16) || !QStringList{"IPC", "NVR", "GSS"}.contains(kind) || batch.isEmpty() ||
        batch.size() > 2000)
        return fail(invalid);
    QHash<int, QJsonObject> pending;
    for (const auto &p : expected) {
        if (p.kind != kind || p.id <= 0 || pending.contains(p.id))
            return fail(changed);
        pending.insert(p.id, p.toJson());
    }
    QList<Profile> incoming;
    for (const auto &item : batch) {
        Profile p;
        if (item.toObject().value("type").toString() != kind ||
            !readProfile(item, incoming.size() + 1, p).isEmpty())
            return fail(invalid);
        incoming.append(p);
    }

    // Serialize the snapshot and writes, including inserts which would change category membership.
    const bool sqlite = db.driverName() == "QSQLITE" ||
                        (db.driverName() == "QODBC" && db.driver()->property("workspaceSQLite").toBool());
    if (!db.isOpen() || (!sqlite && !mysql() && !postgres()))
        return fail(failed);
    if (mysql() && !QSqlQuery(db).exec("SET TRANSACTION ISOLATION LEVEL SERIALIZABLE"))
        return fail(failed);
    if (!db.transaction())
        return fail(failed);
    QSqlQuery q(db);
    auto cancel = [&](const QString &message) {
        q.finish();
        db.rollback();
        return fail(message);
    };
    if ((sqlite && !q.exec("UPDATE device SET name=name WHERE 1=0")) ||
        (postgres() && !q.exec("LOCK TABLE device IN SHARE ROW EXCLUSIVE MODE")))
        return cancel(failed);
    if (!q.exec(mysql() ? "SELECT id,name,profile FROM device FOR UPDATE"
                        : "SELECT id,name,profile FROM device"))
        return cancel(failed);
    while (q.next()) {
        const auto obj = QJsonDocument::fromJson(q.value(2).toByteArray()).object();
        if (!QStringList{"IPC", "NVR", "GSS"}.contains(obj.value("type").toString()))
            return cancel(changed);
        if (obj.value("type").toString() != kind)
            continue;
        const auto id = q.value(0).toLongLong();
        if (id < 1 || id > std::numeric_limits<int>::max())
            return cancel(changed);
        Profile p;
        if (!readProfile(obj, 1, p).isEmpty() || q.value(1).toString() != p.name ||
            pending.take(int(id)) != p.toJson())
            return cancel(changed);
    }
    if (q.lastError().isValid())
        return cancel(failed);
    q.finish();
    if (!pending.isEmpty())
        return cancel(changed);

    // Keep the old IDs occupied until all inserts have succeeded. SQLite may otherwise
    // reuse the largest removed ID and inadvertently transfer bindings to a new device.
    if (!q.prepare("UPDATE device SET name=? WHERE id=? AND name=?"))
        return cancel(failed);
    const auto prefix = QUuid::createUuid().toString(QUuid::WithoutBraces) + "-";
    for (const auto &old : expected) {
        q.bindValue(0, prefix + QString::number(old.id));
        q.bindValue(1, old.id);
        q.bindValue(2, old.name);
        if (!q.exec() || q.numRowsAffected() != 1)
            return cancel(changed);
    }
    if (!q.prepare("INSERT INTO device(name,profile) VALUES(?,?)"))
        return cancel(failed);
    for (const auto &p : std::as_const(incoming)) {
        q.bindValue(0, p.name);
        q.bindValue(1, QString::fromUtf8(QJsonDocument(p.toJson()).toJson(QJsonDocument::Compact)));
        if (!q.exec() || q.numRowsAffected() != 1)
            return cancel(failed);
    }
    if (!q.prepare("DELETE FROM device WHERE id=? AND name=?"))
        return cancel(failed);
    for (const auto &old : expected) {
        q.bindValue(0, old.id);
        q.bindValue(1, prefix + QString::number(old.id));
        if (!q.exec() || q.numRowsAffected() != 1)
            return cancel(changed);
    }
    q.finish();
    if (!db.commit())
        return cancel(failed);
    for (const auto &old : expected)
        emit deviceRemoved(old);
    log("设备档案",
        QString("替换 %1 档案，移除 %2 条，导入 %3 条").arg(kind).arg(expected.size()).arg(batch.size()));
    emit devicesChanged();
    return true;
}

bool Store::remove(int id) {
    for (const auto &p : profiles())
        if (p.id == id)
            return removeBatch({p});
    return fail("未删除档案，请重新选择。");
}
bool Store::removeBatch(const QList<Profile> &expected) {
    if (expected.isEmpty() || !db.transaction())
        return fail("未选中档案或无法开启事务。");
    QSqlQuery q(db);
    q.prepare("DELETE FROM device WHERE id=? AND profile=?");
    QHash<int, Profile> current;
    for (const auto &p : profiles())
        current.insert(p.id, p);
    for (const auto &p : expected) {
        if (!p.id || !current.contains(p.id) || current.value(p.id).toJson() != p.toJson()) {
            db.rollback();
            return fail("档案在确认期间发生了变化，已撤回整批删除。");
        }
        // Re-read the exact JSON stored by older clients, including their omitted fields.
        QSqlQuery check(db);
        check.prepare("SELECT profile FROM device WHERE id=?");
        check.addBindValue(p.id);
        if (!check.exec() || !check.next()) {
            db.rollback();
            return fail("档案已移除");
        }
        q.bindValue(0, p.id);
        q.bindValue(1, check.value(0));
        check.finish();
        if (!q.exec() || q.numRowsAffected() != 1) {
            db.rollback();
            return fail("移除失败，已撤回整批删除。");
        }
    }
    if (!db.commit()) {
        db.rollback();
        return fail(db.lastError().text());
    }
    for (const auto &p : expected)
        emit deviceRemoved(p);
    log("设备档案", QString("移除 %1 条本机档案").arg(expected.size()),
        expected.size() == 1 ? expected.first().ip : QString{});
    emit devicesChanged();
    return true;
}
static QString stamp() {
    return QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz");
}
void Store::log(const QString &area, const QString &text, const QString &device, int channel) {
    QSqlQuery q(db);
    q.prepare("INSERT INTO diary(stamp,module,source,note,channel,operator_name) VALUES(?,?,?,?,?,?)");
    q.addBindValue(stamp());
    q.addBindValue(area);
    q.addBindValue(device.isNull() ? QStringLiteral("") : device);
    q.addBindValue(text.left(1024));
    q.addBindValue(boundChannel(channel));
    q.addBindValue(operatorName);
    if (!q.exec()) {
        fail(q.lastError().text());
        return;
    }
    emit appended();
}
QMap<int, qint64> Store::counts(const QJsonObject &info, bool stats) {
    QMap<int, qint64> result;
    const auto objects = info["Object"].toObject();
    for (auto it = objects.begin(); it != objects.end(); ++it) {
        auto o = it.value().toObject();
        int id = o["Class"].toInt(-1);
        if (stats) {
            const int count = o["Count"].toInt(-1);
            if (count >= 0 && info["WorkMode"].toInt(-1) == 1 && id >= 161 && id <= 164)
                result[id] = count;
        } else if (o["Points"].isObject())
            ++result[id];
    }
    return result;
}

qint64 Store::insertId(QSqlQuery &query) const {
    if (postgres())
        return query.next() ? query.value(0).toLongLong() : 0;
    if (db.driverName() != "QODBC")
        return query.lastInsertId().toLongLong();
    // The SQLite ODBC driver has no QSqlQuery::lastInsertId implementation.
    query.finish();
    QSqlQuery id(db);
    return id.exec("SELECT last_insert_rowid()") && id.next() ? id.value(0).toLongLong() : 0;
}

bool Store::ingest(const QString &source, const QJsonObject &info, qint64 *eventId, int channel) {
    if (eventId)
        *eventId = 0;
    const QString type = info["ControlType"].toString();
    QString kind;
    if (type == "AIInfo") {
        const QJsonObject objects = info["Object"].toObject();
        const int n = info["ObjectCount"].toInt(-1);
        if (n < 0 || n != objects.size() || n > 128)
            return false;
        bool counts = false, frames = false;
        for (auto it = objects.begin(); it != objects.end(); ++it) {
            auto o = it.value().toObject();
            counts |= o.contains("Count");
            frames |= o.contains("Points");
        }
        if (counts && !frames) {
            if (info["WorkMode"].toInt(-1) != 1)
                return false;
            kind = "统计";
        } else if (frames || info.contains("Index"))
            kind = "逐帧";
        else
            return false;
    } else if (type == "Alarm8888" || type == "Alarm8089")
        kind = "告警";
    else
        return false;
    const auto bytes = QJsonDocument(info).toJson(QJsonDocument::Compact);
    if (bytes.size() > 1024 * 1024)
        return false;
    if (!db.transaction())
        return fail(db.lastError().text());
    auto rollback = [this](const QSqlQuery &query) {
        auto reason = query.lastError().text();
        db.rollback();
        return fail(reason);
    };
    const auto now = stamp();
    QSqlQuery q(db);
    channel = boundChannel(channel);
    q.prepare(QStringLiteral("INSERT INTO event(stamp,source,kind,frame,data,channel) VALUES(?,?,?,?,?,?)") +
              (postgres() ? " RETURNING id" : ""));
    for (const auto &v : {now, source, kind, info["Index"].toVariant().toString()})
        q.addBindValue(v);
    q.addBindValue(bytes);
    q.addBindValue(channel);
    if (!q.exec())
        return rollback(q);
    const auto insertedId = insertId(q);
    if (insertedId <= 0)
        return rollback(q);
    q.finish();
    const auto metrics = counts(info, kind == "统计");
    QSqlQuery sum(db);
    sum.prepare(
        QStringLiteral("INSERT INTO hourly(hour,source,kind,class_id,amount,channel) VALUES(?,?,?,?,?,?) ") +
        (mysql() ? "ON DUPLICATE KEY UPDATE amount=amount+VALUES(amount)"
                 : "ON CONFLICT(hour,source,kind,class_id,channel) DO UPDATE SET "
                   "amount=hourly.amount+excluded.amount"));
    for (auto it = metrics.begin(); it != metrics.end(); ++it) {
        sum.bindValue(0, now.left(13));
        sum.bindValue(1, source);
        sum.bindValue(2, kind);
        sum.bindValue(3, it.key());
        sum.bindValue(4, it.value());
        sum.bindValue(5, channel);
        if (!sum.exec())
            return rollback(sum);
    }
    if (!db.commit()) {
        db.rollback();
        return fail(db.lastError().text());
    }
    if (eventId)
        *eventId = insertedId;
    emit appended();
    return true;
}
qint64 Store::alarm(const QString &ip, int channel) {
    qint64 id = 0;
    if (ingest(ip, {{"ControlType", "Alarm8888"}, {"Command", "0C 01"}}, &id, channel))
        log("告警", "收到 0C 01 通知", ip, channel);
    return id;
}
