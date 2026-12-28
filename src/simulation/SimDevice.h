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
    bool motionActive() const;
    // Exclusive motion until disconnect. The server restores the idle pose
    // and discards only this connection's temporary, initially unused preset.
    bool reserveMotion(quint16 clientPort, int &sparePreset);
    void dropClients();
    void setSilent(bool enabled);
    void setFragmented(bool enabled);
    void setRejectWrites(bool enabled);
    void setStreaming(bool enabled);
    void sendAlarm();

  signals:
    void message(QString text);
    // Emitted only for a complete, validated control-channel packet.
    void motionReceived(const QByteArray &command, bool accepted);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
