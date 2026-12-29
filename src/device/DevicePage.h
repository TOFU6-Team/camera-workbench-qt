#pragma once
#include <QImage>
#include <QWidget>
#include <QStringList>
#include <functional>

class DevicePanel;
class DevicePage final : public QWidget {
    Q_OBJECT
  public:
    explicit DevicePage(QWidget *parent = nullptr);
    void setMaintenanceAdmin(bool enabled);
    bool proportionalSpeed() const;
    void setProportionalSpeed(bool enabled);
    ~DevicePage() override;
    static int cli(const QStringList &args);
    QWidget *createMonitorPanel(QWidget *parent);
    bool connectFromMonitor(const QString &ip, int port, const QString &user, const QString &password);
    void setMonitorTarget(const QString &ip);
    void setMonitorSettingsMode(bool enabled);
    QStringList settingReadback(int code) const;
    bool selectMonitorParameter(int code);
    void setMonitorDeviceType(const QString &ip, const QString &type, int channel, int direction = -1);
    void setMonitorFrameProvider(std::function<QImage(const QString &)> provider);
    std::function<bool()> captureSetup(int channel, std::function<bool()> validPreview);
    bool canDragVideo() const;
    bool showThresholdDetails(const QString &ip);
  public slots:
    void setHost(const QString &ip);
    void setPort(int port);
    // Invoked by the dual-camera page after explicit operator consent.
    void requestBand(const QString &ip, int band);
    // The 48M page obtains operator confirmation before dispatching a maintenance command.
    void requestMaintenance(const QString &ip, int code, const QByteArray &payload);
    void stopMotion();
    void stopAll();
  signals:
    void transmissionRequested(int target, const QString &hex, const QString &host);
    void proportionalSpeedChanged(bool enabled);
    void parametersRequested(bool monitorSettings = false);
    void settingsReadbackChanged(int code);
    void regionsRequested();
    void acquisitionRequested(const QString &host);
    void modeConfirmed(const QString &host);
    void monitorReady(const QString &ip, bool authenticated);
    void monitorEnded(const QString &ip, bool retryable);
    void controlReading(const QString &ip, int code, const QByteArray &payload);
    void readyForData(const QString &ip);
    void sessionClosed();
    void changingPassword(const QString &ip, int port);
    void bandResult(const QString &ip, int band, bool ok);
    void maintenanceResult(const QString &ip, int code, const QString &issue);
    void maintenancePreviewStopped(const QString &ip);
    void networkRestartRequested(const QString &ip);
    void encodingPreviewPaused(const QString &ip);
    void encodingPreviewResumeRequested(const QString &ip);
    void encodingPreviewFinished(const QString &ip);
    void hostChanged(const QString &ip);
    void controlStatus(const QString &ip, int port, const QString &status);
    void activity(const QString &message);
    void alarm(const QString &ip);

  private:
    DevicePanel *panel;
};
