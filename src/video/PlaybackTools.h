#pragma once
#ifdef Q_OS_WIN
#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QStringList>

namespace media::playback {
// A plain zero leaves FFmpeg's default half-second burst in place.
inline constexpr auto burstOption = "-readrate_initial_burst";
inline constexpr auto initialBurst = "0.001";

struct Features {
    bool legacy = false;
    bool burst = false;
};

class ToolCache {
  public:
    // Network preview already needs the FFmpeg version. Ask for the optional
    // pacing flag in that same invocation so starting local playback cannot
    // block another recorder's event loop with a second version probe.
    template <typename Probe> Features lookup(const QString &exe, Probe probe) {
        const QFileInfo file(exe);
        const auto path = file.absoluteFilePath();
        const auto modified = file.lastModified();
        const auto size = file.size();
        const auto found = tools.constFind(path);
        if (found != tools.cend() && found->modified == modified && found->size == size)
            return found->features;
        QByteArray banner = probe(QStringList{"-hide_banner", "-loglevel", "error", burstOption,
                                             initialBurst, "-version"});
        const bool supported = banner.startsWith("ffmpeg version ");
        if (!supported)
            banner = probe(QStringList{"-version"});
        if (!banner.startsWith("ffmpeg version "))
            return {}; // Never cache failed probes, including a temporarily unavailable executable.
        const bool old = QRegularExpression("^ffmpeg version [nN]?[0-4][.]")
                             .match(QString::fromLatin1(banner))
                             .hasMatch();
        const Features result{old, supported && !old};
        tools.insert(path, Entry{modified, size, result});
        return result;
    }

  private:
    struct Entry {
        QDateTime modified;
        qint64 size;
        Features features;
    };
    QHash<QString, Entry> tools;
};
} // namespace media::playback
#endif
