#pragma once
#include <QImage>
#include <array>
#include <limits>

// The original matcher discards rotation, scale and perspective before rendering.
// Compare only horizontal shifts near the position predicted by the head.
struct PanoramaSeam {
    enum State { Plain, Aligned, Adjusted, Uncertain };
    State state = Plain;
    int shift = 0;

    static PanoramaSeam estimate(const QImage &strip, int start, const QImage &frame, int overlap) {
        if (overlap < 56 || frame.height() < 44 || frame.width() < overlap || strip.width() < overlap ||
            strip.height() != frame.height() || strip.format() != QImage::Format_RGB32 ||
            frame.format() != QImage::Format_RGB32)
            return {};
        const int limit = qMin(16, qMin(frame.width() / 20, overlap / 8));
        // Select one textured patch per cell. A single object or a repeating
        // fence must not move the rest of the image.
        struct Vote {
            int x, y, shift;
        };
        std::array<Vote, 16> votes{};
        int textured = 0, count = 0;
        constexpr int half = 4, margin = half + 1;
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                int x = 0, y = 0, strength = 0;
                std::array<int, 81> pattern;
                for (int i = 1; i <= 3; ++i) {
                    const int px = margin + ((4 * col + i) * (overlap - 2 * margin)) / 16;
                    const int py = margin + ((4 * row + 2) * (frame.height() - 2 * margin)) / 16;
                    int score = 0, k = 0;
                    std::array<int, 81> patch;
                    for (int j = -half; j <= half; ++j) {
                        const auto *line = reinterpret_cast<const QRgb *>(strip.constScanLine(py + j));
                        for (int p = -half; p <= half; ++p) {
                            const int pos = (start + strip.width() + px + p) % strip.width();
                            const int g = qGray(line[(pos + 1) % strip.width()]) -
                                          qGray(line[pos == 0 ? strip.width() - 1 : pos - 1]);
                            patch[k++] = g;
                            score += qAbs(g);
                        }
                    }
                    if (score > strength) {
                        strength = score;
                        x = px;
                        y = py;
                        pattern = patch;
                    }
                }
                if (strength < 81 * 9)
                    continue;
                ++textured;
                // Search beyond the permitted correction to reject periodic
                // matches and actual motion inconsistent with the telemetry.
                int best = std::numeric_limits<int>::max(), second = best, shift = 0;
                const int from = qMax(-96, margin - x), to = qMin(96, overlap - margin - 1 - x);
                for (int d = from; d <= to; ++d) {
                    int error = 0, k = 0;
                    for (int j = -half; j <= half && error < second; ++j) {
                        const auto *line = reinterpret_cast<const QRgb *>(frame.constScanLine(y + j));
                        for (int p = -half; p <= half; ++p) {
                            const int pos = x + d + p;
                            error += qAbs(pattern[k++] - (qGray(line[pos + 1]) - qGray(line[pos - 1])));
                        }
                    }
                    if (error < best) {
                        second = best;
                        best = error;
                        shift = d;
                    } else if (error < second)
                        second = error;
                }
                if (qAbs(shift) <= limit && best * 5 <= strength * 2 && second > best * 1.35 + strength * .06)
                    votes[count++] = {col, row, shift};
            }
        }
        if (!textured)
            return {};
        for (int i = 0; i < count; ++i) {
            int support = 0, rows = 0, columns = 0;
            for (int j = 0; j < count; ++j) {
                if (votes[i].shift != votes[j].shift)
                    continue;
                ++support;
                rows |= 1 << votes[j].y;
                columns |= 1 << votes[j].x;
            }
            if (support >= 8 && 4 * support >= 3 * textured && qPopulationCount(uint(rows)) >= 3 &&
                qPopulationCount(uint(columns)) >= 3)
                return {votes[i].shift ? Adjusted : Aligned, votes[i].shift};
        }
        return {Uncertain, 0};
    }
};
