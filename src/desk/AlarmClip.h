#pragma once
#include "video/AudioOutput.h"
#include <QString>

namespace desk {
class AlarmClip {
  public:
    static QString path();
    bool load(const QString &path);
    int duration() const { return durationMs; }
    bool play();
    void stop() { output.stop(); }
    qint64 playedBytes() const { return output.bytesSubmitted(); }
    int bufferSize() const { return buffer.size(); }

  private:
    QByteArray buffer;
    int durationMs = 0;
    media::AudioOutput output;
};
} // namespace desk
