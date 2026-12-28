#pragma once
#include "tofu/Location.h"

#include <QJsonObject>
#include <QWidget>
#include <memory>
#include <functional>

namespace tofu {
class TargetHistory;
}

class TofuPage final : public QWidget {
    Q_OBJECT
  public:
    explicit TofuPage(QWidget *parent = nullptr);
    ~TofuPage() override;
    void setHost(const QString &ip);
    void setPort(int port);
    void setControlPort(int port);
    bool matchesPairRequest(const QString &ip, int controlPort, int dataPort) const;
    void pairedConnectionResult(const QString &ip, int controlPort, int dataPort, const QString &message);
    void setAutoReconnect(bool enabled);
    void setAlarmUpload(bool enabled);
    void showShieldControls();
    void showTransmission(int target, const QString &hex);
    void setTransmissionPermission(std::function<bool()> allowed);
    void setMotionKeys(class MonitorKeys *keys);
    void controlReading(const QString &ip, int code, const QByteArray &payload);
    tofu::TargetHistory *targetHistory();
    QString currentHost() const;
    int connectedPort() const;
    bool pairedDataReady() const;
    bool hasPreview() const;
    static constexpr int StaleFrameMs = 2000;
    bool followingLive() const;
    qint64 previewAgeMs() const; // -1 when no timestamped frame is on screen.
    QImage previewFrame(QString *frameId = nullptr) const;
    void connectDevice(const QString &ip, int port = 8089);
    bool send8089(int type, const QJsonObject &body = {});
    void setBandSession(const QString &ip, bool ready);
    void requestPosition(const QString &ip, int port, double longitude, double latitude,
                         const tofu::LocationOptions &options = {});
    void bandResult(const QString &ip, int band, bool ok);
    void stopAll();
    void maintenanceResult(const QString &ip, int code, const QString &issue);
    void cancelRestartReconnect();
    void restartReconnectResult(bool started);
    static int selfTest(const QString &directory);
    static QJsonObject unpack(const QString &file, const QString &destination);
  signals:
    void imageReady();
    void framesReceived(quint64 total); // Per connection, independent of presentation and filters.
    void alarmImage(const QString &ip, int dataPort, const QByteArray &jpeg);
    void deviceDetailsRequested();
    void thresholdDetailsRequested(const QString &ip);
    void previewReset();
    void manualDataSession();
    void pairedConnectionRequested(const QString &ip, int controlPort, int dataPort);
    void dataStatus(const QString &ip, int port, const QString &status);
    void positionSession(const QString &ip, int port);
    void positionResult(const QString &ip, int port, const QString &text, bool pending);
    void maintenanceRequested(const QString &ip, int code, const QByteArray &payload);
    // Acknowledged restart only. Workbench owns the one-use control login.
    void restartScheduled(const QString &ip, int dataPort);
    void restartDue(const QString &ip, int dataPort);
    void restartCancelled();
    void bandRequested(const QString &ip, int band);
    void detection(const QJsonObject &info);
    void deviceMessage(const QJsonObject &message);

  private:
    bool hasPairingHandler() const;
    class Impl;
    std::unique_ptr<Impl> d;
};
