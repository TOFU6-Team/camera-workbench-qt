#include "SqlWorkspace.h"
#include "Language.h"
#include "Store.h"
#include <QFileInfo>
#include <QUrl>
#include <QUuid>

namespace workspace {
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
