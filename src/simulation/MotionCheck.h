#pragma once
#include "device/DeviceWire.h"
#include <QPointer>
#include <functional>

class SimDevice;

// No caller-supplied endpoint or arbitrary commands. This client is only
// attached to a running, isolated practice server.
class MotionCheck final : public QObject {
    Q_OBJECT
  public:
    MotionCheck(SimDevice &device, std::function<bool()> permitted, QObject *parent);
    ~MotionCheck() override;
    void start();
    void cancel();

  signals:
    void passed(const QString &detail);
    void failed(const QString &reason);

  private:
    enum Stage { Idle, Connecting, Serial, Baseline, MoveAck, Moving, StopAck, Stationary };
    Stage stage = Idle;
    QPointer<SimDevice> server;
    const quint16 port, dataPort;
    const std::function<bool()> allowed;
    CameraWire::Session session;
    QTimer timeout;
    int axis = 0, id = 0, pan = 0, tilt = 0, zoom = 0;
    bool mayMove = false;
    QString displacement;
    bool isolated() const;
    void fail(const QString &reason);
    void move();
    void receive(int code, const QByteArray &data, const QString &issue);
    void sample(const QByteArray &data);
};
