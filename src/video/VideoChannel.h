#pragma once

#include "AudioOutput.h"
#include "RgbPreview.h"
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QTimer>

namespace media {

#ifdef Q_OS_WIN
class HttpRecording;
#endif

QProcessEnvironment toolEnvironment();
QString tool(const QString &name, const QString &preferred = {});
QString clockText(qint64 milliseconds);
QString selectedDecoder();
int selectedImageFlag();

struct Source {
    enum Mode { Tcp, Udp, Http, Demo, Local };
    Mode mode = Tcp;
    QString location;
    int channel = 1;
    qint64 offsetMs = 0;
    double rate = 1;
    bool legacy = false;
    bool audio = false;
    QString hardware;
    int demoPattern = 0;
    int imageFlag = -1; // Resolve the saved preference once when this channel starts.
    int networkTimeoutMs = 6000;
    bool replay = false; // NVR playback over RTSP keeps its normal timing.
    bool directPreview = false;
    bool singleFrame = false; // Decode one silent frame for a paused local seek.
#ifdef Q_OS_WIN
    bool limitInitialBurst = false; // Resolved for this operation and the selected FFmpeg executable.
#endif
    bool rgbPreview() const { return directPreview && !audio && !replay && mode != Local; }
    bool valid() const;
    Source withCredentials(const QString &username, const QString &password) const;
    bool matchesIPv4(const QString &ip) const;
    QStringList arguments(bool record, int segmentSeconds = 0, int clipSeconds = 0) const;
    QByteArray manifest() const;
};

struct AlarmResult {
    QString photo;
    bool started = false;
    bool extended = false;
};

class Channel final : public QObject {
    Q_OBJECT
  public:
    explicit Channel(QObject *parent = nullptr);
    ~Channel() override;
    bool start(const Source &source, const QString &program);
    void stop();
    void waitForStop(int timeoutMs);
    bool active() const { return player.state() != QProcess::NotRunning; }
    bool ready() const { return active() && (!lastFrame.isEmpty() || !lastRgb.isNull()); }
    bool retryAllowed() const { return !permanentError; }
    bool recording() const;
    const Source &source() const { return current; }
    void setChannelNumber(int number) { current.channel = number; }
    void setSound(int percent) { sound.setVolume(percent); }
    int soundLevel() const { return sound.volume(); }
    bool audioAvailable() const { return sound.available(); }
    qint64 audioBytes() const { return decoded; }
    qint64 outputBytes() const { return sound.bytesSubmitted(); }
    int frameCount() const { return frames; }
#ifdef Q_OS_WIN
    // Payload actually published to the local preview, not network or recorder traffic.
    qsizetype previewFrameBytes() const {
        return current.rgbPreview() ? lastRgb.sizeInBytes() : lastFrame.size();
    }
#endif
    qint64 playbackMs() const;
    qint64 recordingMs() const;
    static QString saveAlarmFrame(const QString &directory, int number, const QByteArray &jpeg);
    QString snapshot(const QString &directory, bool fromAlarm = false);
    QString collect(const QString &directory);
    AlarmResult react(const QString &directory, bool capture, int seconds, const QString &movieFolder = {},
                      int photoGapSeconds = 2, int movieGapSeconds = 3);
    bool automatic() const { return alarmStop.isActive(); }
    void cancelAlarm();
    // A positive duration is the segment interval, or the clip length for an alarm recording.
    bool record(const QString &directory, bool fromAlarm = false, int seconds = 0);
    bool continuous() const { return recording() && interval > 0; }
    void stopRecording();
    QString lastMovie() const { return output.isOpen() ? QString() : movie; }
    QString writingFile() const { return output.isOpen() ? movie : QString(); }

  signals:
    void frame(const QImage &image);
    void status(const QString &text, bool warning);
    void saved(const QString &file);
    void ended(bool natural);

  private:
    void readPlayerError();
    void pumpFrames();
    bool readAvi(QByteArray &latest);
    bool saveFrame(QFile &file) const;
    void publish(const QImage &image);
    void pumpMovie();
    void writeMovie(const QByteArray &chunk);
    void killRecorder();
    bool openRecording(const QString &name);
    void finalize();
    void finishRecording(bool reachedAlarmDeadline);
    bool writeMovieBoxes(QByteArrayView chunk);
    QString segmentFolder;
    QByteArray boxHeader;
    quint32 leftInBox = 0;
    int interval = 0;
    void launch(QProcess &process, bool record, int clipSeconds = 0);
    void shutdown(bool userRequest, const QString &error = {});

    QProcess player, recorder;
    AudioOutput sound;
    qint64 decoded = 0;
    bool movi = false;
    QTimer watchdog, alarmStop, recorderKill;
    QElapsedTimer alarmPhotoTime, alarmMovieTime;
    QElapsedTimer previewTime, recordingTime;
    Source current;
    QByteArray bytes, lastFrame;
    RgbPreview rgb;
    QImage lastRgb;
    QString executable, movie, playerError;
    QFile output;
    bool stopRequested = false;
    bool writeError = false, permanentError = false;
#ifdef Q_OS_WIN
    HttpRecording *httpRecording = nullptr;
    void finishHttpRecording();
    enum class MjpegTail { Off, Probe, Detected, Pending, LastFrame, Sealed, Discard };
    MjpegTail tail = MjpegTail::Off;
#endif
    QByteArray diagnosticTail;
    int frames = 0;
};

} // namespace media
