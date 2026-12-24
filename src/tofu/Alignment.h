#pragma once

#include <QJsonObject>
#include <QPointF>
#include <QSize>
#include <QtMath>
#include <cmath>

namespace tofu {
// The desktop client assumes native sensor coordinates throughout. A resized
// or cropped preview cannot be used to write a new optical alignment.
struct Alignment {
    static constexpr QSize sensor{8000, 6000};
    static bool valid(const QJsonObject &state, bool calibrate) {
        const QStringList fields{"PTZInfoH", "PTZInfoV", "PTZInfoHTofu6", "PTZInfoVTofu6"};
        for (int i = 0; i < (calibrate ? 4 : 2); ++i) {
            const auto reading = state.value(fields.at(i));
            if (!reading.isDouble() || !std::isfinite(reading.toDouble()) ||
                std::abs(reading.toDouble()) > 360)
                return false;
        }
        return state.value("Tofu7PixSize").toDouble() > 0 &&
               state.value("Tofu7MinFocalLength").toDouble() > 0;
    }

    static QPointF displacement(const QJsonObject &state, const QPoint &pixel) {
        const auto pitch = state.value("Tofu7PixSize").toDouble();
        const auto focal = state.value("Tofu7MinFocalLength").toDouble();
        auto degreesPerPixel = [=](int dimension) {
            return qRadiansToDegrees(2 * std::atan(dimension * pitch / (2000.0 * focal))) / dimension;
        };
        return {(pixel.x() - sensor.width() / 2) * degreesPerPixel(sensor.width()),
                (sensor.height() / 2 - pixel.y()) * degreesPerPixel(sensor.height())};
    }
    static QPointF pose(const QJsonObject &state, const QPoint &pixel) {
        const auto delta = displacement(state, pixel);
        const double x = state.value("PTZInfoH").toDouble() + delta.x();
        const double y = state.value("PTZInfoV").toDouble() + delta.y();
        const int pan = (qRound(std::fmod(x, 360.0) * 100.0) + 36000) % 36000;
        const int tilt = (qRound(std::fmod(y, 360.0) * 100.0) + 54000) % 36000 - 18000;
        return {pan / 100.0, tilt / 100.0};
    }
    static QJsonObject offsets(const QJsonObject &state, const QPoint &pixel, bool high, bool infrared) {
        const auto delta = displacement(state, pixel);
        const auto x =
            state.value("PTZInfoHTofu6").toDouble() - state.value("PTZInfoH").toDouble() - delta.x();
        const auto y =
            state.value("PTZInfoVTofu6").toDouble() - state.value("PTZInfoV").toDouble() - delta.y();
        const QString prefix = high ? "MaxZoomOffset" : "MinZoomOffset";
        const QString suffix = infrared ? "_IR" : "";
        return {{"ControlType", "48MTofu7Setting"},
                {prefix + "X" + suffix, std::round(x * 10) / 10},
                {prefix + "Y" + suffix, std::round(y * 10) / 10}};
    }
};
} // namespace tofu
