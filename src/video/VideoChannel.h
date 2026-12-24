#pragma once

#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QTimer>

namespace media {

QProcessEnvironment toolEnvironment();
QString tool(const QString &name, const QString &preferred = {});
QString clockText(qint64 milliseconds);

struct Source {
    enum Mode { Tcp, Udp, Http, Demo, Local };
    Mode mode = Tcp;
    QString location;
    int channel = 1;
    qint64 offsetMs = 0;
    double rate = 1;
    bool legacy = false;
    bool valid() const;
    Source withCredentials(const QString &username, const QString &password) const;
    bool matchesIPv4(const QString &ip) const;
    QStringList arguments(bool record) const;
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
    bool ready() const { return active() && !lastFrame.isEmpty(); }
    bool retryAllowed() const { return !permanentError; }
    bool recording() const { return recorder.state() != QProcess::NotRunning; }
    const Source &source() const { return current; }
    int frameCount() const { return frames; }
    qint64 playbackMs() const;
    qint64 recordingMs() const;
    QString snapshot(const QString &directory, bool fromAlarm = false);
    AlarmResult react(const QString &directory, bool capture, int seconds, const QString &movieFolder = {});
    bool automatic() const { return alarmStop.isActive(); }
    void cancelAlarm();
    bool record(const QString &directory, bool fromAlarm = false);
    void stopRecording();
    QString lastMovie() const { return movie; }
    QString writingFile() const { return output.isOpen() ? output.fileName() : QString(); }

  signals:
    void frame(const QImage &image);
    void status(const QString &text, bool warning);
    void saved(const QString &file);
    void ended(bool natural);

  private:
    void readPlayerError();
    void pumpFrames();
    void pumpMovie();
    void finalize();
    void launch(QProcess &process, bool record);
    void shutdown(bool userRequest, const QString &error = {});

    QProcess player, recorder;
    QTimer watchdog, alarmStop;
    QElapsedTimer alarmPhotoTime, alarmMovieTime;
    QElapsedTimer previewTime, recordingTime;
    Source current;
    QByteArray bytes, lastFrame;
    QString executable, movie, playerError;
    QFile output;
    bool stopRequested = false;
    bool writeError = false, permanentError = false;
    QByteArray diagnosticTail;
    int frames = 0;
};

} // namespace media
