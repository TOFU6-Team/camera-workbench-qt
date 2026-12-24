#pragma once
#include <QWidget>
#include <QStringList>

class DevicePanel;
class DevicePage final : public QWidget {
    Q_OBJECT
  public:
    explicit DevicePage(QWidget *parent = nullptr);
    ~DevicePage() override;
    static int cli(const QStringList &args);
  public slots:
    void setHost(const QString &ip);
    void setPort(int port);
    // Invoked by the dual-camera page after explicit operator consent.
    void requestBand(const QString &ip, int band);
    void stopAll();
  signals:
    void readyForData(const QString &ip);
    void sessionClosed();
    void bandResult(const QString &ip, int band, bool ok);
    void hostChanged(const QString &ip);
    void controlStatus(const QString &ip, int port, const QString &status);
    void activity(const QString &message);
    void alarm(const QString &ip);

  private:
    DevicePanel *panel;
};
