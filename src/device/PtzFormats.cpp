#include "PtzFormats.h"

namespace CameraWire {
namespace {
QByteArray axis(int id, int kind, int value) {
    const auto word = quint16(value);
    const int hi = word >> 8, lo = word & 255;
    return QByteArray(1, char(id)) + char(0xff) + char(id) + char(0) + char(kind) + char(hi) + char(lo) +
           char((id + kind + hi + lo) & 255);
}
} // namespace

ExtendedMotion extendedMotion(int id, int direction, int speed, int zoomHundredths) {
    if (id < 0 || id > 15)
        return {};
    if (!direction)
        return {axis(id, 0xa3, 0), axis(id, 0xa1, 0), {}, {}};
    if (speed < 1 || speed > 30000 || zoomHundredths < 1 || (direction & ~0x1e) ||
        (direction & 0x06) == 0x06 || (direction & 0x18) == 0x18)
        return {};
    if (zoomHundredths > 100)
        speed = int(speed / (zoomHundredths / 100.0));
    if (speed < 1)
        return {};
    ExtendedMotion out;
    if (direction & 0x18) {
        out.first = axis(id, 0xa3, direction & 8 ? speed : -speed);
        out.stopFirst = axis(id, 0xa3, 0);
    }
    if (direction & 0x06) {
        auto &start = out.first.isEmpty() ? out.first : out.second;
        auto &stop = out.stopFirst.isEmpty() ? out.stopFirst : out.stopSecond;
        start = axis(id, 0xa1, direction & 4 ? speed : -speed);
        stop = axis(id, 0xa1, 0);
    }
    return out;
}
} // namespace CameraWire
