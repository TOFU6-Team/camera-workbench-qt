#pragma once
#include <QDateTime>
#include <QJsonObject>
#include <cmath>
#include <optional>

namespace tofu {
struct LocationOptions {
    std::optional<double> north, height;
    bool syncClock = false;
    bool empty() const { return !north && !height && !syncClock; }
    bool valid() const {
        return (!north || (std::isfinite(*north) && std::abs(*north) <= 180)) &&
               (!height || (std::isfinite(*height) && std::abs(*height) <= 214748364.7));
    }
    QJsonObject message(double lon, double lat) const {
        const auto longitude = QString::number(std::abs(lon), 'f', 7) + (lon < 0 ? 'W' : 'E');
        const auto latitude = QString::number(std::abs(lat), 'f', 7) + (lat < 0 ? 'S' : 'N');
        QJsonObject body{{"ControlType", "SetLatlng"}, {"Latitude", latitude}, {"Longitude", longitude}};
        if (north)
            body["NorthOffset"] = std::round(*north * 100) / 100;
        if (height)
            body["Height"] = std::round(*height * 10) / 10;
        if (syncClock) {
            const auto now = QDateTime::currentDateTime();
            body["CurrentTime"] = now.toOffsetFromUtc(now.offsetFromUtc()).toString(Qt::ISODateWithMs);
        }
        return body;
    }
};
} // namespace tofu
