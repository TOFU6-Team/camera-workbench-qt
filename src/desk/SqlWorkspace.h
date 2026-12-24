#pragma once
#include <QSqlDatabase>
#include <QStringList>

class Store;
namespace workspace {
struct Backend {
    QString label, driver;
    int port;
    bool native() const { return driver == "QPSQL" || driver == "QMYSQL"; }
    bool workspaceCapable() const { return native() || label == "ODBC"; }
    bool dsn() const { return driver == "QODBC"; }
};
const QList<Backend> &backends();

struct Connection {
    Backend backend;
    QString name, host, user, password;
    int port = 0;
    QString validate() const;
};
struct Result {
    QString message;
    bool connected = false;
    bool ready = false;
};
bool compatibleFile(QSqlDatabase db);
QString attachFile(Store &store, const QString &file);
QString displayName(const Store &store);
Result inspect(const Connection &server, bool create);
QString attach(Store &store, const Connection &server);
bool chooseOnStartup(Store &store);
} // namespace workspace
