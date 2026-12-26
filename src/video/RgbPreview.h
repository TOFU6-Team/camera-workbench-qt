#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QtGlobal>
#include <cstring>
#include <utility>

namespace media {

// FFmpeg's ppm encoder emits a small P6 header before each packed RGB24 image.
// Use the actual dimensions of each frame, including after a stream resolution change.
// Keep at most one partial frame and publish only the latest complete one per read.
class RgbPreview {
  public:
    bool push(QByteArrayView input, QImage &latest) {
        while (!input.empty()) {
            if (partial.isNull()) {
                const char c = input.front();
                input = input.sliced(1);
                header.append(c);
                if (header.size() > 24)
                    return false;
                if (c != '\n' || ++lines < 3)
                    continue;
                if (!beginFrame())
                    return false;
                if (input.empty())
                    break;
            }
            const qsizetype stride = partial.width() * 3;
            const qsizetype total = stride * partial.height();
            const qsizetype size = qMin(input.size(), total - received);
            auto *dest = partial.bits();
            if (partial.bytesPerLine() == stride) {
                std::memcpy(dest + received, input.data(), size);
            } else {
                // P6 rows are packed. Qt scanlines can have additional alignment bytes.
                for (qsizetype i = 0; i < size;) {
                    const auto pos = received + i;
                    const auto column = pos % stride;
                    const auto count = qMin(stride - column, size - i);
                    std::memcpy(dest + pos / stride * partial.bytesPerLine() + column, input.data() + i, count);
                    i += count;
                }
            }
            received += size;
            input = input.sliced(size);
            if (received == total) {
                latest = std::exchange(partial, QImage());
                received = 0;
            }
        }
        return true;
    }

  private:
    bool beginFrame() {
        const auto fields = header.split('\n');
        if (fields.size() != 4 || fields[0] != "P6" || fields[2] != "255")
            return false;
        const auto dimensions = fields[1].split(' ');
        if (dimensions.size() != 2)
            return false;
        const int width = dimensions[0].toInt(), height = dimensions[1].toInt();
        if (width < 1 || width > 1280 || height < 1 || height > 720 ||
            dimensions[0] != QByteArray::number(width) || dimensions[1] != QByteArray::number(height))
            return false;
        header.clear();
        lines = 0;
        partial = QImage(width, height, QImage::Format_RGB888);
        return !partial.isNull();
    }

    QImage partial;
    QByteArray header;
    int lines = 0;
    qsizetype received = 0;
};

} // namespace media
