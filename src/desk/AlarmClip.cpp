#include "AlarmClip.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QtEndian>

namespace desk {
QString AlarmClip::path() {
    const QDir bin(QCoreApplication::applicationDirPath());
#ifdef Q_OS_MACOS
    if (bin.dirName() == "MacOS")
        return bin.absoluteFilePath("../Resources/sound/arming.wav");
#endif
    return bin.absoluteFilePath("sound/arming.wav");
}

// Read a short local RIFF/PCM alert only. Skip LIST and other metadata chunks.
// Convert the source to the existing player's 48 kHz stereo, 16-bit format.
bool AlarmClip::load(const QString &name) {
    stop();
    durationMs = 0;
    buffer.clear();
    QFile f(name);
    constexpr int maxSize = 4 * 1024 * 1024;
    if (!f.open(QIODevice::ReadOnly) || f.size() < 44 || f.size() > maxSize)
        return false;
    auto wave = f.read(maxSize + 1);
    auto u32 = [&](int i) { return qFromLittleEndian<quint32>(wave.constData() + i); };
    auto u16 = [&](int i) { return qFromLittleEndian<quint16>(wave.constData() + i); };
    if (wave.size() < 44 || wave.size() > maxSize || !wave.startsWith("RIFF") || wave.mid(8, 4) != "WAVE" ||
        u32(4) != wave.size() - 8)
        return false;
    int format = 0, data = 0, length = 0;
    for (int i = 12; i < wave.size();) {
        if (i + 8 > wave.size())
            return false;
        const auto size = u32(i + 4);
        if (size > quint32(wave.size() - i - 8))
            return false;
        if (wave.mid(i, 4) == "fmt ") {
            if (format || size < 16)
                return false;
            format = i + 8;
        } else if (wave.mid(i, 4) == "data") {
            if (data || !size)
                return false;
            data = i + 8;
            length = int(size);
        }
        i += 8 + int(size) + int(size % 2);
        if (i > wave.size())
            return false;
    }
    if (!format || !data || u16(format) != 1)
        return false;
    const auto rate = u32(format + 4);
    const int channels = u16(format + 2), bits = u16(format + 14);
    const int stride = channels * (bits / 8);
    if ((channels != 1 && channels != 2) || (bits != 8 && bits != 16) || rate < 8000 || rate > 96000 ||
        u16(format + 12) != stride || u32(format + 8) != rate * stride || length % stride)
        return false;
    const int frames = length / stride;
    if (frames < 1 || frames > int(rate) * 10)
        return false;
    const int count = int((qint64(frames) * 48000 + rate - 1) / rate);
    durationMs = int((qint64(frames) * 1000 + rate - 1) / rate);
    auto sample = [&](int t, int channel) -> int {
        const auto pos = data + t * stride + (channels == 1 ? 0 : channel) * (bits / 8);
        if (bits == 8)
            return (int(quint8(wave.at(pos))) - 128) * 256;
        return qFromLittleEndian<qint16>(wave.constData() + pos);
    };
    buffer = QByteArray(((count + 479) / 480) * 480 * 4, 0);
    char *bytes = buffer.data();
    for (int i = 0; i < count; ++i) {
        auto pos = qint64(i) * rate;
        const int index = int(pos / 48000), frac = int(pos % 48000);
        for (int ch = 0; ch < 2; ++ch) {
            const int value =
                (sample(index, ch) * (48000 - frac) + sample(qMin(index + 1, frames - 1), ch) * frac) / 48000;
            qToLittleEndian<qint16>(qint16(value), bytes + 4 * i + 2 * ch);
        }
    }
    return true;
}

bool AlarmClip::play() {
    if (buffer.isEmpty())
        return false;
    output.setVolume(100);
    return output.queueAlert(buffer);
}
} // namespace desk
