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
    QString validate() const;
    QJsonObject toJson() const;
    static Profile fromJson(const QJsonObject &obj);
};

class Store : public QObject {
    Q_OBJECT
  public:
    explicit Store(const QString &path);
    static QString initializeSchema(QSqlDatabase database);
    QString error;
    QSqlDatabase db;
    QList<Profile> profiles() const;
    bool save(Profile p);
    bool importProfiles(const QJsonArray &list);
    bool remove(int id);
    bool removeBatch(const QList<Profile> &expected);
    QString operatorName;
    bool verifyOnExit = false;
    int permissions = 127;
    void log(const QString &area, const QString &text, const QString &device = {});
    static QMap<int, qint64> counts(const QJsonObject &info, bool stats);
    bool ingest(const QString &source, const QJsonObject &info, qint64 *eventId = nullptr);
    qint64 alarm(const QString &ip);
  signals:
    void devicesChanged();
    void deviceRemoved(const Profile &device);
    void appended();
    void errorOccurred(const QString &error);

  private:
    bool write(const Profile &p);
    bool fail(const QString &message);
};
