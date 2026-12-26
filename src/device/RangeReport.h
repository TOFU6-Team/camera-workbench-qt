#pragma once
#include <QJsonObject>
#include <QString>
#include <cmath>

namespace RangeReport {
// ZoomInfo is JSON telemetry. It does not use the separate binary receiver's decimetre scale.
inline QString laserRange(const QJsonObject &zoom) {
    const auto field = zoom.value("LaserRange");
    if (zoom.contains("Error") || !field.isDouble())
        return {};
    const auto value = field.toDouble();
    if (!std::isfinite(value) || value < 0)
        return {};
    return QString::number(value == 0 ? 0.0 : value, 'f', 1);
}
} // namespace RangeReport
