#pragma once

#include <QByteArray>

namespace CameraWire {
// Never reuse a stop from another axis, camera or transport. For a diagonal,
// the second start is delayed but both stops are ready before either send.
struct ExtendedMotion {
    QByteArray first, second;
    QByteArray stopFirst, stopSecond;
};
ExtendedMotion extendedMotion(int id, int direction, int speed, int zoomHundredths);
} // namespace CameraWire
