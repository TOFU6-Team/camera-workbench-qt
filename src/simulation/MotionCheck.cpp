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

MotionCheck::~MotionCheck() { cancel(); }

bool MotionCheck::isolated() const {
    // controlAllowed alone also permits normal operation outside simulation.
    return isolation::simulated() && server && port && dataPort && port != dataPort &&
           server->devicePort() == port && server->tofuPort() == dataPort &&
           isolation::controlAllowed(loopback, port) && isolation::dataAllowed(loopback, dataPort);
}

void MotionCheck::start() {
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
    if (stage == Idle)
        return;
    stage = Idle;
    timeout.stop();
    // Do not queue behind an outstanding movement acknowledgement. Dropping
    // this peer also clears its motion in SimDevice if the stop is lost.
    if (mayMove && isolated() && session.ready())
        session.control(CameraWire::pelco(id, 0, 0));
    mayMove = false;
    session.cancel();
}

void MotionCheck::fail(const QString &reason) {
    if (stage == Idle)
        return;
    cancel();
    emit failed(reason);
}

void MotionCheck::move() {
    if (stage == Idle)
        return;
    if (!isolated() || !allowed() || !session.idle() || server->motionActive())
        return fail(ui::text("仿真会话或云台状态已变化"));
    stage = MoveAck;
    mayMove = true;
    timeout.start(1600);
    if (!session.request(0x0D0C, CameraWire::pelco(id, directions[axis], speed)))
        fail(ui::text("仿真运动请求失败"));
}

void MotionCheck::receive(int code, const QByteArray &data, const QString &issue) {
    if (stage == Idle)
        return;
    if (!isolated() || !allowed())
        return fail(ui::text("仿真会话或云台状态已变化"));
    if (!issue.isEmpty()) {
        if (issue == "请求超时" || issue == "连接超时")
            return fail(ui::text("仿真应答超时"));
        if (code == 0x0D0C && data == QByteArray(1, 3)) {
            if (stage == MoveAck && !server->motionActive())
                mayMove = false;
            return fail(ui::text("虚拟相机拒绝指令"));
        }
        return fail(ui::text("仿真通信失败"));
    }
    if (code == 0x0D08 && stage == Serial) {
        if (!factory::validValue(code, data))
            return fail(ui::text("无法读取仿真云台编号"));
        if (!server->reserveMotion(session.localPort()))
            return fail(ui::text("请先接入空闲的虚拟相机"));
        id = quint8(data.at(5)) & 15;
        stage = Baseline;
    } else if (code == 0x0D0C) {
        if (data != QByteArray(1, 0))
            return fail(ui::text("仿真通信失败"));
        if (stage == MoveAck && server->motionActive())
            stage = Moving;
        else if (stage == StopAck && !server->motionActive()) {
            mayMove = false;
            stage = Stationary;
            timeout.start(2200);
        } else
            fail(ui::text("仿真会话或云台状态已变化"));
    } else if (code == 0x0C08 && (stage == Baseline || stage == Moving || stage == Stationary))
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
    if (stage == Moving) {
        // Signed shortest angular displacement, including 359.99 -> 0.00.
        const int dx = (x - pan + 54000) % 36000 - 18000, dy = y - tilt;
        const bool correct[] = {dy > 0 && !dx, dy < 0 && !dx, dx < 0 && !dy, dx > 0 && !dy};
        if (!correct[axis] || z != zoom || !server->motionActive())
            return fail(ui::text("仿真运动方向不符"));
        displacement = ui::text("仿真位移 %1°，已确认停止").arg((dx + dy) / 100., 0, 'f', 2);
        pan = x;
        tilt = y;
        stage = StopAck;
        if (!session.request(0x0D0C, CameraWire::pelco(id, 0, 0)))
            fail(ui::text("仿真停止请求失败"));
        return;
    }
    // The stop reply alone is insufficient. Require a subsequent stationary
    // sample from this same TCP stream, including the untouched axes.
    if (server->motionActive() || pan != x || tilt != y || zoom != z)
        return fail(ui::text("仿真停止后姿态仍在变化"));
    if (++axis == 4)
        cancel();
    emit passed(displacement);
    if (stage != Idle)
        move();
}
