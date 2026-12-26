#pragma once
#include <QJsonArray>
#include <QSqlDatabase>
#include <QStringList>

class Store;
namespace workspace {
enum class Route { Default, SqlServer18, OracleService, KingBasePg };
struct Backend {
    QString label, driver;
    int port;
    Route route = Route::Default;
    bool native() const { return driver == "QPSQL" || driver == "QMYSQL"; }
    bool workspaceCapable() const { return native() || label == "ODBC"; }
    bool dsn() const { return driver == "QODBC" && route == Route::Default; }
};
const QList<Backend> &backends();
QList<Backend> routes(const Backend &base);
bool matchesKingBase(const QString &version);

struct Connection {
    Backend backend;
    QString name, host, user, password;
    int port = 0;
    QString validate() const;
    QString target() const;
    bool sameAs(const Connection &other) const;
};
struct Result {
    QString message;
    bool connected = false;
    bool ready = false;
};
QString legacyProfiles(QSqlDatabase db, QJsonArray &out);
bool compatibleFile(QSqlDatabase db);
QString attachFile(Store &store, const QString &file);
QString displayName(const Store &store);
Result inspect(const Connection &server, bool create);
QString attach(Store &store, const Connection &server);
bool chooseOnStartup(Store &store);
} // namespace workspace
