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
    enum Stage {
        Idle, Connecting, Serial, Baseline, MoveAck, Moving, StopAck, Stationary, Draining,
        SetAck, PanAck, TiltAck, RatioAck, Offset, RecallAck, Recalled, RemoveAck
    };
    Stage stage = Idle;
    QPointer<SimDevice> server;
    const quint16 port, dataPort;
    const std::function<bool()> allowed;
    CameraWire::Session session;
    QTimer timeout;
    int axis = 0, id = 0, camera = 0, preset = 0;
    int pan = 0, tilt = 0, zoom = 0;
    int offsetPan = 0, offsetTilt = 0, offsetZoom = 0;
    QByteArray stopPacket;
    QString displacement, errors;
    bool exact = false;
    bool isolated() const;
    void finishStop();
    void fail(const QString &reason);
    void move();
    void presetRequest(Stage next, const QByteArray &command);
    void presetReply();
    void receive(int code, const QByteArray &data, const QString &issue);
    void sample(const QByteArray &data);
};
