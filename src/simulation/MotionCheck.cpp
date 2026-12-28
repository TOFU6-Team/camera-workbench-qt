#include "MotionCheck.h"
#include "Isolation.h"
#include "SimDevice.h"
#include "desk/Language.h"
#include "device/FactoryDefaults.h"
#include <QtEndian>
#include <utility>

namespace {
constexpr int directions[] = {8, 16, 4, 2}; // up, down, left, right
constexpr int speed = 8;
const QString loopback = QStringLiteral("127.0.0.1");
}

MotionCheck::MotionCheck(SimDevice &device, std::function<bool()> permitted, QObject *parent)
    : QObject(parent), server(&device), port(device.devicePort()), dataPort(device.tofuPort()),
      allowed(std::move(permitted)) {
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, [this] { fail(ui::text("仿真应答超时")); });
    connect(&device, &QObject::destroyed, this, [this] { fail(ui::text("仿真连接已断开")); });
    connect(&device, &SimDevice::motionReceived, this, [this](const QByteArray &command, bool accepted) {
        // Only the owner of the exclusive motion session can send an accepted stop.
        if (stage == Draining && accepted && command == stopPacket)
            finishStop();
    });
    connect(&session, &CameraWire::Session::ended, this, [this] { fail(ui::text("仿真连接已断开")); });
    connect(&session, &CameraWire::Session::response, this, &MotionCheck::receive);
    connect(&session, &CameraWire::Session::online, this, [this] {
        if (stage != Connecting)
            return;
        stage = Serial;
        if (!isolated() || !allowed() || !session.request(0x0D08, factory::readBody(0x0D08)))
            fail(ui::text("无法读取仿真云台编号"));
    });
}

MotionCheck::~MotionCheck() {
    cancel();
    if (stage == Draining)
        finishStop();
}

bool MotionCheck::isolated() const {
    // controlAllowed alone also permits normal operation outside simulation.
    return isolation::simulated() && server && port && dataPort && port != dataPort &&
           server->devicePort() == port && server->tofuPort() == dataPort &&
           isolation::controlAllowed(loopback, port) && isolation::dataAllowed(loopback, dataPort);
}

void MotionCheck::start() {
    if (stage == Draining)
        return emit failed(ui::text("请先接入空闲的虚拟相机"));
    if (stage != Idle)
        return;
    stage = Connecting;
    if (!isolated() || !allowed() || server->motionActive())
        return fail(ui::text("请先接入空闲的虚拟相机"));
    axis = id = 0;
    timeout.start(3500);
    // Version and model reads initialize a dedicated loopback session. No
    // credentials, profile addresses or normal control sessions are reused.
    session.start(loopback, port, {}, true);
}

void MotionCheck::cancel() {
    if (stage == Idle || stage == Draining)
        return;
    const bool stopSent = stage == StopAck;
    const bool stopping = !stopPacket.isEmpty() && isolated() && session.ready();
    timeout.stop();
    if (!stopping) {
        stage = Idle;
        stopPacket.clear();
        return session.cancel();
    }
    // On Windows, closing with an unread move reply can discard a flushed stop.
    // Keep this loopback session until the simulator parses the stop. A lost
    // peer still releases the reservation and restores the pose on disconnect.
    stage = Draining;
    timeout.start(500);
    if (stopSent) {
        if (!server->motionActive())
            finishStop();
    } else if (!session.control(stopPacket) && stage == Draining) {
        finishStop();
    }
}

void MotionCheck::finishStop() {
    stage = Idle;
    timeout.stop();
    stopPacket.clear();
    session.cancelAfterWrite();
}

void MotionCheck::fail(const QString &reason) {
    if (stage == Draining)
        return finishStop();
    if (stage == Idle)
        return;
    cancel();
    emit failed(reason);
}

void MotionCheck::move() {
    if (stage == Idle)
        return;
    if (axis == 6) {
        if (!preset)
            return fail(ui::text("虚拟相机没有空闲预置位"));
        // Move off the recorded position in all three coordinates. Confirm
        // this new location on the wire before asking the camera to return.
        offsetPan = (pan + 100) % 36000;
        offsetTilt = tilt + (tilt > 0 ? -100 : 100);
        offsetZoom = zoom + (zoom > 20 ? -20 : 20);
        return presetRequest(SetAck, CameraWire::presetCommand(id, CameraWire::Preset::Set, preset));
    }
    if (!isolated() || !allowed() || !session.idle() || server->motionActive())
        return fail(ui::text("仿真会话或云台状态已变化"));
    using CameraWire::Lens;
    const auto command = axis < 4 ? CameraWire::pelco(id, directions[axis], speed)
                                 : CameraWire::lensCommand(id, camera, axis == 4 ? Lens::ZoomIn : Lens::ZoomOut);
    stopPacket = axis < 4 ? CameraWire::pelco(id, 0, 0) : CameraWire::lensCommand(id, camera, Lens::ZoomStop);
    stage = MoveAck;
    timeout.start(1600);
    if (command.isEmpty() || stopPacket.isEmpty() || !session.request(0x0D0C, command))
        fail(ui::text("仿真运动请求失败"));
}

void MotionCheck::presetRequest(Stage next, const QByteArray &command) {
    if (!isolated() || !allowed() || !session.idle() || server->motionActive())
        return fail(ui::text("仿真会话或云台状态已变化"));
    stage = next;
    timeout.start(2200);
    if (command.isEmpty() || !session.request(0x0D0C, command))
        fail(ui::text("仿真通信失败"));
}

void MotionCheck::presetReply() {
    using CameraWire::Pod;
    switch (stage) {
    case SetAck:
        return presetRequest(PanAck, CameraWire::podCommand(id, camera, Pod::Heading, offsetPan));
    case PanAck:
        return presetRequest(TiltAck, CameraWire::podCommand(id, camera, Pod::Pitch, offsetTilt));
    case TiltAck:
        return presetRequest(RatioAck, CameraWire::podCommand(id, camera, Pod::Ratio, offsetZoom));
    case RatioAck:
    case RecallAck:
        stage = stage == RatioAck ? Offset : Recalled;
        timeout.start(2200);
        return;
    case RemoveAck:
        emit passed(ui::text("临时预置位 %1 已回调并清除").arg(preset));
        if (stage != RemoveAck)
            return;
        if (!exact)
            return fail(errors);
        cancel();
        emit passed(errors);
        return;
    default:
        fail(ui::text("仿真会话或云台状态已变化"));
    }
}

void MotionCheck::receive(int code, const QByteArray &data, const QString &issue) {
    if (stage == Idle || stage == Draining)
        return;
    if (!isolated() || !allowed())
        return fail(ui::text("仿真会话或云台状态已变化"));
    if (!issue.isEmpty()) {
        if (issue == "请求超时" || issue == "连接超时")
            return fail(ui::text("仿真应答超时"));
        if (code == 0x0D0C && data == QByteArray(1, 3)) {
            if (stage == MoveAck && !server->motionActive())
                stopPacket.clear();
            return fail(ui::text("虚拟相机拒绝指令"));
        }
        return fail(ui::text("仿真通信失败"));
    }
    if (code == 0x0D08 && stage == Serial) {
        if (!factory::validValue(code, data))
            return fail(ui::text("无法读取仿真云台编号"));
        if (!server->reserveMotion(session.localPort(), preset))
            return fail(ui::text("请先接入空闲的虚拟相机"));
        id = quint8(data.at(5)) & 15;
        camera = quint8(data.at(5)) >> 4;
        stage = Baseline;
    } else if (code == 0x0D0C) {
        if (data != QByteArray(1, 0))
            return fail(ui::text("仿真通信失败"));
        if (stage == MoveAck && server->motionActive())
            stage = Moving;
        else if (stage == StopAck && !server->motionActive()) {
            stopPacket.clear();
            stage = Stationary;
            timeout.start(2200);
        } else if (!server->motionActive())
            presetReply();
        else
            fail(ui::text("仿真会话或云台状态已变化"));
    } else if (code == 0x0C08 && (stage == Baseline || stage == Moving || stage == Stationary ||
                                  stage == Offset || stage == Recalled))
        sample(data);
}

void MotionCheck::sample(const QByteArray &data) {
    if (data.size() != 14)
        return fail(ui::text("仿真通信失败"));
    const int x = qFromBigEndian<qint32>(data.constData() + 2);
    const int y = qFromBigEndian<qint32>(data.constData() + 6);
    const int z = CameraWire::number(data, 0);
    if (x < 0 || x >= 36000 || y < -9000 || y > 9000 || !z)
        return fail(ui::text("仿真通信失败"));
    if (stage == Baseline) {
        if (server->motionActive())
            return fail(ui::text("请先接入空闲的虚拟相机"));
        pan = x;
        tilt = y;
        zoom = z;
        emit passed(ui::text("已读取仿真云台编号和初始姿态"));
        return move();
    }
    // Signed shortest angular displacement, including 359.99 -> 0.00.
    const int dx = (x - pan + 54000) % 36000 - 18000, dy = y - tilt, dz = z - zoom;
    if (stage == Offset) {
        if (server->motionActive() || x != offsetPan || y != offsetTilt || z != offsetZoom)
            return fail(ui::text("仿真预置位偏移回报不符"));
        return presetRequest(RecallAck, CameraWire::presetCommand(id, CameraWire::Preset::Go, preset));
    }
    if (stage == Recalled) {
        if (server->motionActive() || dz || x == offsetPan || y == offsetTilt)
            return fail(ui::text("仿真预置位回调未恢复角度或倍率"));
        // The digital simulator stores integer hundredths. Exact equality
        // here is not an optical or mechanical tolerance for real hardware.
        exact = !dx && !dy;
        errors = ui::text("仿真回调误差 · 水平 %1° · 俯仰 %2°")
                     .arg(dx / 100., 0, 'f', 2).arg(dy / 100., 0, 'f', 2);
        return presetRequest(RemoveAck, CameraWire::presetCommand(id, CameraWire::Preset::Remove, preset));
    }
    if (stage == Moving) {
        const bool correct[] = {dy > 0 && !dx && !dz, dy < 0 && !dx && !dz,
                                dx < 0 && !dy && !dz, dx > 0 && !dy && !dz,
                                dz > 0 && !dx && !dy, dz < 0 && !dx && !dy};
        if (!correct[axis] || !server->motionActive())
            return fail(ui::text("仿真运动方向不符"));
        displacement = axis < 4 ? ui::text("仿真位移 %1°，已确认停止").arg((dx + dy) / 100., 0, 'f', 2)
                                : ui::text("仿真倍率变化 %1×，已确认停止").arg(dz / 100., 0, 'f', 2);
        pan = x;
        tilt = y;
        zoom = z;
        stage = StopAck;
        if (!session.request(0x0D0C, stopPacket))
            fail(ui::text("仿真停止请求失败"));
        return;
    }
    // The stop reply alone is insufficient. Require a subsequent stationary
    // sample from this same TCP stream, including the untouched axes.
    if (server->motionActive() || pan != x || tilt != y || zoom != z)
        return fail(ui::text("仿真停止后姿态仍在变化"));
    ++axis;
    emit passed(displacement);
    if (stage == Stationary)
        move();
}
