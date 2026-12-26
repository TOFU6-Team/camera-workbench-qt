#include "SqlWorkspace.h"
#include "Language.h"
#include "Store.h"
#include "FleetCsv.h"
#include <QFileInfo>
#include <QUrl>
#include <QUuid>

namespace workspace {
// Recognize the seven tables in the v4 video_system.db shipped with 1.0.9.5.
// Select only the public profile columns. Never execute the vendor initialization
// script or carry over stream URLs, logins, operator records, or auto-connect flags.
QString legacyProfiles(QSqlDatabase db, QJsonArray &out) {
    out = {};
    QSqlQuery q(db);
    if (!q.exec("PRAGMA user_version") || !q.next() || q.value(0).toInt() != 4)
        return {};
    if (!q.exec("SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' "
                "ORDER BY name"))
        return {};
    QStringList tables;
    while (q.next())
        tables << q.value(0).toString();
    if (tables != QStringList{"IpcInfo", "LogInfo", "NvrInfo", "PollInfo", "SearchDeviceInfo",
                              "TargetStatistics", "UserInfo"})
        return {};
    const QStringList signatures{
        "IpcID IpcName NvrName IpcType IpcCode IpcNetWork IpcAIPort IpcJsonPort OnvifAddr "
        "ProfileToken VideoSource RtspMain RtspSub IpcPosition IpcImage IpcX IpcY UserName "
        "UserPwd IpcEnable IpcMaxDis IpcMaxZoom IpcMinFocalLen IpcZero IpcPtz IpcPhotoStyle "
        "IpcPtzDir",
        "LogID TriggerTime UserName LogCh LogType LogContent LogMark",
        "NvrID NvrName NvrType NvrIP UserName UserPwd NvrEnable NvrMark",
        "PollID PollGroup RtspMain RtspSub",
        "IpcID IpcName IpcCode IpcNetWork IpcIpAddress IpcAIPort IpcJsonPort IpcPosition "
        "IpcImage IpcX IpcY UserName UserPwd IpcEnable IpcMaxDis IpcMaxZoom IpcMinFocalLen "
        "IpcZero IpcPtz IpcPtzDir",
        "SaveTime VideoCh Class1 Class2 Class3 Class4",
        "UserName UserPwd UserType Permission1 Permission2 Permission3 Permission4 Permission5 "
        "Permission6 Permission7 UserMark",
    };
    for (int i = 0; i < tables.size(); ++i) {
        const auto record = db.record(tables.at(i));
        QStringList fields;
        for (int j = 0; j < record.count(); ++j)
            fields << record.fieldName(j);
        if (fields.join(' ') != signatures.at(i))
            return {};
    }
    if (!q.exec("PRAGMA quick_check(1)") || !q.next() || q.value(0).toString() != "ok")
        return {};
    const auto invalid = ui::english()
        ? QString("Original database contains invalid, duplicate or unsupported profiles. No files created.")
        : QString("原版库有无效、重复或不支持的档案，未生成文件。");
    struct Source {
        QString kind, sql;
    };
    const Source sources[] = {
        {"NVR", "SELECT NvrName,NvrType,NvrIP FROM NvrInfo ORDER BY NvrID LIMIT 2001"},
        {"IPC", "SELECT IpcName,IpcCode,OnvifAddr,IpcAIPort,IpcJsonPort,NvrName,IpcType "
                "FROM IpcInfo ORDER BY IpcID LIMIT 2001"},
        {"GSS", "SELECT IpcName,IpcCode,IpcIpAddress,IpcAIPort,IpcJsonPort "
                "FROM SearchDeviceInfo ORDER BY IpcID LIMIT 2001"}};
    QJsonArray rows;
    QSet<QString> names;
    for (const auto &source : sources) {
        if (!q.exec(source.sql))
            return invalid;
        QList<Profile> batch;
        while (q.next()) {
            Profile profile;
            profile.kind = source.kind;
            profile.enabled = false;
            profile.name = q.value(0).toString();
            profile.model = q.value(1).toString();
            profile.ip = q.value(2).toString();
            if (source.kind != "NVR") {
                profile.control = q.value(3).toString().toInt();
                profile.data = q.value(4).toString().toInt();
            }
            if (source.kind == "IPC") {
                profile.recorderName = q.value(5).toString();
                profile.vendor = q.value(6).toString();
                if (profile.ip.contains(':')) {
                    profile.onvifEndpoint = profile.ip;
                    profile.ip = QUrl(profile.onvifEndpoint, QUrl::StrictMode).host();
                }
            }
            if (names.size() >= 2000 || names.contains(profile.name) || !profile.validate().isEmpty())
                return invalid;
            names.insert(profile.name);
            batch << profile;
        }
        // Reuse the original table export's validation of public text and URLs.
        QByteArray checked;
        if (q.lastError().isValid() || (!batch.isEmpty() && !FleetCsv::encode(batch, source.kind, checked).isEmpty()))
            return invalid;
        for (const auto &profile : std::as_const(batch))
            rows.append(profile.toJson());
    }
    if (rows.isEmpty())
        return ui::english() ? QString("Original v4 database · no device profiles to copy.")
                             : QString("原版 v4 库 · 0 条设备档案，无需转存。");
    out = rows;
    return ui::english() ? QString("Original v4 database · %1 profiles. Initialize a new copy with disabled "
                                   "devices only. Accounts, streams and history are excluded.").arg(rows.size())
                         : QString("原版 v4 库 · %1 条档案。填写新路径后点初始化数据，仅转存停用的设备档案，"
                                   "不含账号、码流或历史记录。").arg(rows.size());
}

// Other local files use the ordinary SQLite schema. Account lookup remains in
// the original local database. Never auto-migrate an unrecognized file.
bool compatibleFile(QSqlDatabase db) {
    if (db.driverName() != "QSQLITE" || !db.isOpen())
        return false;
    QSqlQuery q(db);
    if (!q.exec("PRAGMA quick_check(1)") || !q.next() || q.value(0).toString() != "ok")
        return false;
    for (const auto &statement : {"SELECT id,name,profile FROM device",
                                  "SELECT id,stamp,module,source,note,channel,operator_name FROM diary",
                                  "SELECT id,stamp,source,kind,frame,data,ack,channel FROM event",
                                  "SELECT hour,source,kind,class_id,channel,amount FROM hourly",
                                  "SELECT id,name,rights,active FROM local_operator"})
        if (!q.exec(QString::fromLatin1(statement) + " WHERE 1=0"))
            return false;
    if (!q.exec("PRAGMA table_info(hourly)"))
        return false;
    QMap<int, QString> pk;
    while (q.next())
        if (q.value(5).toInt() > 0)
            pk.insert(q.value(5).toInt(), q.value(1).toString());
    if (pk.values() != QStringList{"hour", "source", "kind", "class_id", "channel"})
        return false;
    // A view with a familiar name is not a writable application table.
    return q.exec("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN "
                  "('device','diary','event','hourly','local_operator')") &&
           q.next() && q.value(0).toInt() == 5;
}

QString attachFile(Store &store, const QString &path) {
    if (store.permissions != 127 || store.remote())
        return ui::text("当前会话不能切换工作库。");
    const QFileInfo file(path);
    if (!file.isAbsolute() || !file.isFile() || file.isSymLink() || file.canonicalFilePath().isEmpty())
        return ui::text("请选择现有的非空 SQLite 文件。");
    if (file == QFileInfo(store.accounts().databaseName()))
        return ui::text("这是当前本机库，请点使用本机库。");
    const auto id = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", id);
        auto uri = QUrl::fromLocalFile(file.canonicalFilePath());
        uri.setQuery("mode=rw");
        db.setDatabaseName(uri.toString(QUrl::FullyEncoded));
        db.setConnectOptions("QSQLITE_OPEN_URI;QSQLITE_BUSY_TIMEOUT=3000");
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec("PRAGMA trusted_schema=OFF") && compatibleFile(db) && q.exec("BEGIN IMMEDIATE") &&
                q.exec("ROLLBACK")) {
                store.useWorkspace(db);
                return {};
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(id);
    return ui::text("无法打开工作库，请检查文件、写入权限和工作表结构。");
}
QString displayName(const Store &store) {
    const auto &db = store.db;
    if (!store.remote())
        return ui::text("本次工作库　本机 SQLite");
    if (!store.serverSchema())
        return ui::text("本次工作库　%1 / %2").arg("SQLite", QUrl(db.databaseName()).toLocalFile());
    return ui::text("本次工作库　%1 / %2")
        .arg(db.driverName() == "QODBC" ? "ODBC" : db.hostName(), db.databaseName());
}
} // namespace workspace
