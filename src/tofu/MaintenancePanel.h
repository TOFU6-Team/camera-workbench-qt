#pragma once

#include "FirmwareTransfer.h"
#include <QJsonObject>
#include <QScrollArea>
#include <QTimer>
#include <functional>

class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class TofuPage;

namespace tofu {
class MaintenancePanel final : public QScrollArea {
  public:
    struct Session {
        QString ip;
        int generation, authorization;
        bool active, settingsReady, infrared;
        int dataPort;
    };
    explicit MaintenancePanel(TofuPage *owner, std::function<Session()> snapshot);
    bool busy() const { return pending != 0; }
    void clearIdentity();
    void controlReading(const QString &ip, int code, const QByteArray &payload);
    QString field(int index) const;
    void result(const QString &ip, int code, const QString &issue);
    void settingsReading(const QJsonObject &values);
    void lostAuthorization();
    void cancelRestartReconnect();
    void restartReconnectResult(bool started);

  private:
    void restartTick();
    void finishCountdown();
    void request(int code);
    void restore(const Session &session);
    void chooseFirmware(bool simulate);
    void setBusy(int code);
    void finish(const QString &message);
    void revert();
    TofuPage *owner;
    std::function<Session()> snapshot;
    QList<QLineEdit *> identity;
    QStringList network;
    QLabel *readAt;
    QLabel *status;
    QList<QPushButton *> actions;
    QProgressBar *progress;
    QPushButton *cancel;
    FirmwareTransfer transfer;
    bool remoteOffer = false;
    QTimer timeout;
    QTimer countdown{this};
    QPushButton *cancelRestart;
    QString restartIp;
    int restartPort = 0, remaining = 0;
    bool reconnectOnce = false;
    int pending = 0;
    QString pendingHost, pendingAddress;
    bool waitingReadback = false;
    QJsonObject expected;
};
} // namespace tofu
