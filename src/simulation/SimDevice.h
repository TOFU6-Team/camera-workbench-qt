#pragma once

#include <QObject>
#include <memory>

// Two protocol services, always on ephemeral IPv4 loopback ports. No upstream,
// credentials, device file access or settings persistence. New instance = reset.
class SimDevice final : public QObject {
    Q_OBJECT
  public:
    explicit SimDevice(QObject *parent = nullptr);
    ~SimDevice() override;
    bool start();
    quint16 devicePort() const;
    quint16 tofuPort() const;
    void dropClients();
    void setSilent(bool enabled);
    void setFragmented(bool enabled);
    void setRejectWrites(bool enabled);
    void setStreaming(bool enabled);
    void sendAlarm();

  signals:
    void message(QString text);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
