#include "lab/FrameLab.h"
#include "desk/Language.h"

namespace lab {
Tool edges() {
    return {ui::english() ? "Edge map" : "边缘预览", ui::english() ? "Minimum change" : "最小亮度差", 32,
            [](const QImage &input, int threshold) {
                const auto gray = input.convertToFormat(QImage::Format_Grayscale8);
                QImage output(gray.size(), QImage::Format_Grayscale8);
                output.fill(0);
                for (int y = 1; y < gray.height(); ++y) {
                    const auto *row = gray.constScanLine(y), *above = gray.constScanLine(y - 1);
                    auto *dst = output.scanLine(y);
                    for (int x = 1; x < gray.width(); ++x) {
                        const auto change = qMax(qAbs(row[x] - above[x]), qAbs(row[x] - row[x - 1]));
                        dst[x] = change >= threshold ? 255 : 0;
                    }
                }
                return output;
            }};
}
} // namespace lab
