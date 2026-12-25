#include "FactoryDefaults.h"
#include "DeviceSettings.h"
#include "DeviceWire.h"
#include "desk/Language.h"

namespace factory {
const QList<int> &queries() {
    static const QList<int> codes{0x0D08, 0x0B11, 0x0B0D, 0x0B23, 0x0B20, 0x0B27, 0x0B1E};
    return codes;
}

QByteArray readBody(int code) {
    return code == 0x0D08 ? QByteArray(1, 1) : QByteArray();
}

bool validValue(int code, const QByteArray &data) {
    if (data.isEmpty() || data.front() != 0)
        return false;
    switch (code) {
    case 0x0D08:
        return data.size() == 7 && data.at(1) == 1 && (quint8(data.at(5)) & 15) && (quint8(data.at(5)) >> 4);
    case 0x0B11:
        return data.size() == 15;
    case 0x0B0D:
        return data.size() == 13 && quint8(data.at(7)) <= 1;
    case 0x0B20:
        return data.size() == 2 && (quint8(data.at(1)) <= 3 || data.at(1) == 16);
    case 0x0B23:
    case 0x0B27:
        return data.size() == 2 && quint8(data.at(1)) <= 1;
    case 0x0B1E:
        return data.size() == 2 && (data.at(1) & 15) >= 1 && (data.at(1) & 15) <= 8;
    }
    return false;
}

QList<Step> plan(const Snapshot &before) {
    using namespace CameraWire;
    for (int code : queries())
        if (!validValue(code, before.value(code)))
            return {};
    const auto serial = before.value(0x0D08);
    const auto track = before.value(0x0B0D);
    // The original defaults overwrite the two IDs but not the three serial bytes or
    // the third tracking byte. Use the same encoders as the individual controls.
    const auto serialWrite =
        pack(0x0D08, serial, {quint8(serial[2]), quint8(serial[3]), quint8(serial[4]), 1, 1});
    const auto pid = pack(0x0B11, before.value(0x0B11), {20, 20, 5, 30, 0});
    const auto tracking = pack(0x0B0D, track, {80, 50, 10, 200, 0, 0});
    // Device commands following the serial update use the IDs verified by its readback.
    // Do not use an address from another camera or a previous session.
    const int pan = 1, lens = 1;
    const QByteArray off(1, 0);
    return {{ui::text("串口与云台、镜头编号"), 0x0D09, serialWrite, 0x0D08},
            {ui::text("云台 PID"), 0x0B12, pid, 0x0B11},
            {ui::text("跟踪参数"), 0x0B0E, tracking, 0x0B0D},
            {ui::text("丢失跟随"), 0x0B24, off, 0x0B23},
            {ui::text("工作模式"), 0x0D0C, podCommand(pan, lens, Pod::Work, 0)},
            {ui::text("画中画"), 0x0B1B, off, 0x0B20},
            {ui::text("伪彩模式"), 0x0D0C, podCommand(pan, lens, Pod::Color, 1), 0, 100},
            {ui::text("数字变倍"), 0x0D0C, podCommand(pan, lens, Pod::Zoom, 0), 0, 100},
            {ui::text("镜头叠加"), 0x0D0C, QByteArray::fromHex("01ff01120800001b"), 0, 100},
            {ui::text("AI 叠加"), 0x0B28, off, 0x0B27, 100},
            {ui::text("自动聚焦"), 0x0D0C, QByteArray::fromHex("018101043802ff")},
            {ui::text("算法编号"), 0x0B1F, QByteArray(1, 3), 0x0B1E}};
}

QByteArray expected(const Step &step) {
    if (!step.read)
        return {};
    if (step.read == 0x0D08)
        return QByteArray::fromHex("0001") + step.data.left(4) + char(0);
    return QByteArray(1, 0) + step.data;
}

bool matches(const Step &step, const QByteArray &reply) {
    if (!step.read || !validValue(step.read, reply))
        return false;
    switch (step.read) {
    case 0x0D08:
        return reply.mid(2, 4) == step.data.left(4);
    case 0x0B11:
        return reply.mid(3, 10) == step.data.mid(2, 10);
    case 0x0B0D:
        return reply.mid(1, 8) == step.data.left(8);
    case 0x0B1E:
        return (reply.at(1) & 15) == 3;
    default:
        return reply == expected(step);
    }
}

Snapshot example() {
    return {{0x0D08, QByteArray::fromHex("00010203043700")},
            {0x0B11, QByteArray::fromHex("000000001800200007001b00010000")},
            {0x0B0D, QByteArray::fromHex("002837330f5002010000000000")},
            {0x0B23, QByteArray::fromHex("0001")},
            {0x0B20, QByteArray::fromHex("0010")},
            {0x0B27, QByteArray::fromHex("0001")},
            {0x0B1E, QByteArray::fromHex("0025")}};
}
} // namespace factory
