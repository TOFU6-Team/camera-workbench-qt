#pragma once
#include "PanoramaSeam.h"
#include <QBitArray>
#include <QImage>
#include <QList>
#include <QPainter>
#include <cmath>

// A horizontal bearing strip, starting one half field of view before the first heading.
// The unwrapped pixel position controls overlap. Only drawing wraps at the 360° seam.
class PanoramaStrip {
  public:
    bool begin(const QImage &first, double field, bool cyclic) {
        if (first.isNull() || !std::isfinite(field) || field < .01 || field > 180)
            return false;
        pixels = first.convertToFormat(QImage::Format_RGB32);
        if (pixels.isNull())
            return false;
        width = pixels.width();
        fov = field;
        period = qRound(width * 360. / field);
        loop = cyclic;
        previous = 0;
        restricted.clear();
        last = {};
        sources.clear();
        bytes = 0;
        remember(0, pixels);
        return true;
    }

    bool add(const QImage &frame, double angle, bool restarting = false) {
        if (pixels.isNull() || frame.isNull() || frame.width() != width ||
            frame.height() != pixels.height() || !std::isfinite(angle) || angle < -1 || angle > 540)
            return false;
        const int offset = qRound(angle * width / fov);
        const int overlap = restarting ? 0 : previous + width - offset;
        if (overlap < 0 || overlap > width || (restarting && (!loop || pixels.width() != period)))
            return false;
        const int extent = qMin(period, qMax(pixels.width(), offset + width));
        if (extent > 16384)
            return false;
        QImage joined(extent, pixels.height(), QImage::Format_RGB32);
        if (joined.isNull())
            return false;
        auto layer = frame.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (layer.isNull())
            return false;
        last = PanoramaSeam::estimate(pixels, offset, frame, overlap);
        restricted.resize(extent);
        if (last.state == PanoramaSeam::Adjusted || last.state == PanoramaSeam::Uncertain) {
            // Corrections are for viewing only. Never convert an adjusted or
            // disputed column to a motion target, even if covered again later.
            for (int i = 0; i < overlap; ++i) {
                int x = offset + i;
                if (loop)
                    x = (x + period) % period;
                if (x >= 0 && x < extent)
                    restricted.setBit(x);
            }
        }
        if (overlap) {
            // Blend consecutive samples, never fade the replacement against the preceding lap.
            int begin = 0, end = overlap;
            if (last.shift) {
                // Align the blend, then taper to the pose-derived grid entirely
                // inside the overlap. Neither edge of the strip can drift.
                const int d = last.shift, h = frame.height();
                begin = qMax(0, -d);
                end = overlap / 2;
                QPainter warp(&layer);
                warp.setRenderHint(QPainter::SmoothPixmapTransform);
                warp.drawImage(QRect(begin, 0, end - begin, h), frame, QRect(begin + d, 0, end - begin, h));
                warp.drawImage(QRect(end, 0, overlap - end, h), frame,
                               QRect(end + d, 0, overlap - end - d, h));
            }
            QLinearGradient weights(begin, 0, end, 0);
            weights.setColorAt(0, Qt::transparent);
            weights.setColorAt(1, Qt::white);
            QPainter mask(&layer);
            mask.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            mask.fillRect(0, 0, overlap, layer.height(), weights);
        }
        QPainter painter(&joined);
        painter.drawImage(0, 0, pixels);
        painter.drawImage(offset, 0, layer);
        if (loop && offset + width > period)
            painter.drawImage(offset - period, 0, layer);
        if (loop && offset < 0)
            painter.drawImage(offset + period, 0, layer);
        painter.end();
        pixels = joined;
        previous = offset;
        remember(offset, frame);
        return true;
    }

    const QImage &image() const { return pixels; }
    PanoramaSeam lastSeam() const { return last; }
    bool poseColumn(double fraction) const {
        if (pixels.isNull() || !(fraction >= 0. && fraction < 1.))
            return false;
        const int x = int(fraction * pixels.width());
        return x < restricted.size() && !restricted.testBit(x);
    }

    double offsetDegrees(double fraction) const {
        if (pixels.isNull())
            return 0.;
        const double span = pixels.width() == period ? 360. : pixels.width() * fov / width;
        return fraction * span - .5 * fov;
    }

    QImage detail(double fraction) const {
        if (pixels.isNull())
            return {};
        const int column = qBound(0, int(fraction * pixels.width()), pixels.width() - 1);
        // Prefer the most recent source covering this bearing, including a range straddling zero.
        for (auto it = sources.crbegin(); it != sources.crend(); ++it) {
            const int dx = column - it->left;
            if ((dx >= 0 && dx < width) || (loop && (dx % period + period) % period < width))
                return it->picture;
        }
        // A long scan can evict a source. Fall back to the same sector of the stitched strip.
        if (!loop || pixels.width() < period)
            return pixels.copy(qBound(0, column - width / 2, pixels.width() - width), 0, width,
                               pixels.height());
        const int start = (column - width / 2 + period) % period;
        QImage crop(width, pixels.height(), pixels.format());
        if (crop.isNull())
            return {};
        QPainter painter(&crop);
        painter.drawImage(-start, 0, pixels);
        painter.drawImage(period - start, 0, pixels);
        painter.end();
        return crop;
    }

  private:
    struct Source {
        int left;
        QImage picture;
    };
    void remember(int offset, const QImage &frame) {
        constexpr qsizetype budget = 32 * 1024 * 1024;
        if (frame.sizeInBytes() > budget)
            return;
        while (!sources.empty() && (bytes + frame.sizeInBytes() > budget || sources.size() >= 256)) {
            bytes -= sources.first().picture.sizeInBytes();
            sources.removeFirst();
        }
        sources.append(Source{offset, frame});
        bytes += frame.sizeInBytes();
    }
    QList<Source> sources;
    QBitArray restricted;
    PanoramaSeam last;
    qsizetype bytes = 0;
    QImage pixels;
    int width = 0, period = 0, previous = 0;
    double fov = 0;
    bool loop = false;
};
