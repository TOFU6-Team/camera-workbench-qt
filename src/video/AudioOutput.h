#pragma once
#include <QByteArray>
#include <memory>

namespace media {
// Per-source PCM queue. All audible sources share one output device on the GUI thread.
class Mixer;
class AudioOutput {
  public:
    AudioOutput() = default;
    ~AudioOutput();
    AudioOutput(const AudioOutput &) = delete;
    AudioOutput &operator=(const AudioOutput &) = delete;
    void setVolume(int percent);
    void stop();
    bool push(const QByteArray &pcm);
    bool queueAlert(const QByteArray &pcm);
    int volume() const { return gain; }
    bool available() const { return !failed; }
    qint64 bytesSubmitted() const { return submitted; }

  private:
    friend class Mixer;
    bool enqueue(const QByteArray &pcm, int capacity);
    int gain = 0;
    bool failed = false;
    qint64 submitted = 0;
    QByteArray pending;
    std::shared_ptr<Mixer> output;
};
} // namespace media
