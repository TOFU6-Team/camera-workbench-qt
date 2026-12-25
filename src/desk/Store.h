#pragma once
#include <QtCore>
#include <QtSql>

struct Profile {
    int id = 0;
    QString name, ip, kind, group, main, sub, vendor, model, note;
    bool enabled = true;
    int control = 8888, data = 8089;
    double lat = 0, lon = 0;
    bool located = false;
    QString ipcType;
    QString onvifEndpoint;
    int scanDirection = -1; // Unspecified, standard (0), or reversed (1).
    QString recorderName;   // Original IPC recorder field is a name, never a connection target.
    static bool validOnvif(const QString &ip, const QString &endpoint);
    QString validate() const;
    QJsonObject toJson() const;
    static Profile fromJson(const QJsonObject &obj);
};

class Store : public QObject {
    Q_OBJECT
  public:
    explicit Store(const QString &path);
    static QString initializeSchema(QSqlDatabase database);
    // Login, permissions, and credential references always belong to the local file.
    QSqlDatabase accounts() const { return remote() ? local : db; }
    bool remote() const { return local.isValid(); }
    bool serverSchema() const { return db.driverName() != "QSQLITE"; }
    bool postgres() const {
        return db.driverName() == "QPSQL" ||
               (db.driverName() == "QODBC" && db.driver()->property("workspacePostgreSQL").toBool());
    }
    qint64 insertId(QSqlQuery &query) const;
    bool mysql() const { return db.driverName() == "QMYSQL"; }
    void useWorkspace(const QSqlDatabase &server) {
        local = db;
        db = server;
    }
    ~Store() override;
    QString error;
    QSqlDatabase db;
    QList<Profile> profiles() const;
    bool save(Profile p);
    bool importProfiles(const QJsonArray &list);
    bool replaceProfiles(const QString &kind, const QList<Profile> &expected, const QJsonArray &batch);
    bool remove(int id);
    bool removeBatch(const QList<Profile> &expected);
    QString operatorName;
    bool verifyOnExit = false;
    int permissions = 127;
    void log(const QString &area, const QString &text, const QString &device = {}, int channel = 0);
    static QMap<int, qint64> counts(const QJsonObject &info, bool stats);
    // Only the local binding can identify a video channel. A missing binding stays unassigned.
    bool ingest(const QString &source, const QJsonObject &info, qint64 *eventId = nullptr, int channel = 0);
    qint64 alarm(const QString &ip, int channel = 0);
  signals:
    void devicesChanged();
    void deviceRemoved(const Profile &device);
    void appended();
    void errorOccurred(const QString &error);

  private:
    QSqlDatabase local;
    bool write(const Profile &p);
    bool fail(const QString &message);
};
