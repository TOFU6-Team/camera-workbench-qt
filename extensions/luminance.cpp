#include "lab/FrameLab.h"
#include "desk/Language.h"

namespace lab {
Tool luminance() {
    return {ui::english() ? "Highlight clipping" : "高亮过曝区域",
            ui::english() ? "Luma threshold" : "亮度阈值", 235, [](const QImage &input, int threshold) {
                auto result = input.convertToFormat(QImage::Format_RGB32);
                for (int y = 0; y < result.height(); ++y) {
                    auto *row = reinterpret_cast<QRgb *>(result.scanLine(y));
                    for (int x = 0; x < result.width(); ++x)
                        if (qGray(row[x]) >= threshold)
                            row[x] = qRgb(255, 65, 72);
                }
                return result;
            }};
}
} // namespace lab
