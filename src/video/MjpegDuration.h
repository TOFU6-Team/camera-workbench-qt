#pragma once

#include <QtGlobal>
#ifdef Q_OS_WIN
#include <QFile>
#include <QtEndian>

namespace media {

// Recognise only the single-track, constant 25 fps MJPEG fragments emitted
// by our MP4 muxer. An unfamiliar layout leaves the muxer's timing untouched.
class MjpegDuration {
    static quint32 word(QByteArrayView box, qsizetype index) {
        return qFromBigEndian<quint32>(box.data() + index);
    }
    static QByteArrayView child(QByteArrayView parent, QByteArrayView name, qsizetype offset = 8) {
        QByteArrayView found;
        while (offset < parent.size()) {
            if (parent.size() - offset < 8)
                return {};
            const auto size = word(parent, offset);
            if (size < 8 || size > parent.size() - offset)
                return {};
            if (parent.sliced(offset + 4, 4) == name) {
                if (!found.empty())
                    return {};
                found = parent.sliced(offset, size);
            }
            offset += size;
        }
        return found;
    }
    bool track(QByteArrayView moov) {
        const auto trak = child(moov, "trak");
        const auto tkhd = child(trak, "tkhd");
        const auto mdia = child(trak, "mdia");
        const auto mdhd = child(mdia, "mdhd");
        const auto hdlr = child(mdia, "hdlr");
        const auto stsd = child(child(child(mdia, "minf"), "stbl"), "stsd");
        // The visual sample entry has 86 fixed bytes. Its MPEG-4 decoder
        // descriptor must identify JPEG (0x6c), not just generic mp4v.
        const auto esds = child(child(stsd, "mp4v", 16), "esds", 86);
        if (tkhd.size() != 92 || word(tkhd, 8) != 3 || word(tkhd, 20) != 1 ||
            hdlr.size() < 20 || hdlr.sliced(16, 4) != "vide" ||
            mdhd.size() != 32 || word(mdhd, 8) != 0 || stsd.size() < 16 || word(stsd, 12) != 1 ||
            esds.size() != 44 || word(esds, 12) != 0x03808080 || word(esds, 16) != 0x1b000100 ||
            word(esds, 20) != 0x04808080 || word(esds, 24) != 0x0d6c1100)
            return false;
        const auto scale = word(mdhd, 20);
        if (scale != 12800 && scale != 90000)
            return false;
        step = scale / 25;
        return true;
    }
    bool fragment(QByteArrayView moof, qint64 start) {
        const auto mfhd = child(moof, "mfhd");
        const auto traf = child(moof, "traf");
        const auto tfhd = child(traf, "tfhd");
        const auto tfdt = child(traf, "tfdt");
        const auto trun = child(traf, "trun");
        // Exactly one sample, no per-sample duration or composition offset.
        // Its duration is the 32-bit default in this fragment's tfhd.
        if (mfhd.size() != 16 || word(mfhd, 8) != 0 || word(mfhd, 12) != samples + 1 ||
            tfhd.size() != 28 || word(tfhd, 8) != 0x020038 || word(tfhd, 12) != 1 || word(tfhd, 16) != step ||
            tfdt.size() != 20 || word(tfdt, 8) != 0x01000000 ||
            qFromBigEndian<quint64>(tfdt.data() + 12) != samples * step ||
            trun.size() != 24 || word(trun, 8) != 5 || word(trun, 12) != 1 || word(trun, 16) != moof.size() + 8)
            return false;
        duration = start + (tfhd.data() - moof.data()) + 16;
        payload = word(tfhd, 20);
        return payload >= 3;
    }
    quint64 samples = 0;
    quint32 step = 0, payload = 0;
    qint64 duration = -1;

  public:
    bool observe(QFile &file, const QByteArray &header, quint32 size) {
        if (header.endsWith("ftyp"))
            return file.pos() == 8;
        if (header.endsWith("moov") && !step && size <= 65536) {
            const auto box = header + file.read(size - 8);
            return box.size() == size && track(box);
        }
        if (header.endsWith("moof") && step && !payload && size == 104) {
            const auto box = header + file.read(size - 8);
            return box.size() == size && fragment(box, file.pos() - size);
        }
        if (header.endsWith("mdat") && payload && size - 8 == payload && file.read(3) == "\xff\xd8\xff") {
            ++samples;
            payload = 0;
            return true;
        }
        return false;
    }

    bool finish(QFile &file) const {
        if (samples < 2 || payload || duration < 0)
            return true;
        // TVMS gives the last sample one tick of the existing track clock.
        // Keep all timestamps, samples and offsets. Use only the original
        // recording handle and restore the old value on an I/O error.
        char original[4], tick[4];
        qToBigEndian<quint32>(step, original);
        qToBigEndian<quint32>(1, tick);
        if (!file.seek(duration) || file.read(4) != QByteArray(original, 4))
            return false;
        if (file.seek(duration) && file.write(tick, 4) == 4 && file.flush())
            return true;
        if (file.seek(duration)) {
            file.write(original, 4);
            file.flush();
        }
        return false;
    }
};

} // namespace media
#endif
