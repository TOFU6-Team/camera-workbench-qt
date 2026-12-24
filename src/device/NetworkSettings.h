#pragma once

#include <QWidget>
#include <functional>

class QLineEdit;
class QLabel;
class QPushButton;

// UI and payload validation only. DevicePanel owns the single authenticated Session.
class NetworkSettings final : public QWidget {
  public:
    explicit NetworkSettings(QWidget *parent = nullptr);
    std::function<void(int, const QByteArray &)> dispatch;
    void reset();
    void updateAccess(const QString &host, bool authenticated, bool idle);
    void updateReading(int code, const QByteArray &data);
    void result(const QString &message);
    static int readbackCode(int writeCode);
    static QString peripheralName(int query);
    QString addressFor(int query) const;
    QString serverAddress() const { return serialAddress; }

  private:
    QLineEdit *ip, *mask, *gateway, *server, *stream, *rangeIp, *lightIp;
    QPushButton *rangeUpdate, *lightUpdate, *openRanging;
    QString rangeAddress, lightAddress;
    QLabel *reply, *access, *extra;
    QPushButton *read, *writeDevice, *writeServer, *writeStream;
    QString target, serialAddress;
    QStringList addresses;
    quint64 revision = 0;
    bool available = false, signedIn = false, direct = false;
    void refresh();
    void apply(int code);
};
