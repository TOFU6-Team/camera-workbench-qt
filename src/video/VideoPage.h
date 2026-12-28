#pragma once

#include <QJsonObject>
#include <QWidget>
#include <functional>
#include <memory>

class VideoPage final : public QWidget {
    Q_OBJECT
  public:
    static constexpr int ChannelCount = 64;
    static constexpr int layoutsAvailable[] = {1, 4, 6, 8, 9, 13, 16, 25, 36, 64};
    explicit VideoPage(QWidget *parent = nullptr);
    ~VideoPage() override;
    void stopAll();
    void alarm(const QString &ip, bool capturePreview = true);
    QString saveAlarmUpload(int channel, const QByteArray &jpeg);
    void openSource(const QString &url);
    void setPlayback(bool on);
    bool playStream(const QString &url, const QString &user, const QString &password, bool retry);
    void stopCurrent();
    bool toggleAcquisition(std::function<bool()> prepare = {});
    void stopAcquisition();
    void stopHost(const QString &ip);
    void pauseEncoding(const QString &ip);
    void resumeEncoding(const QString &ip);
    void clearEncoding(const QString &ip);
    void setDragGuard(std::function<bool()> allow);
    int selectedChannel() const;
    bool replaceable() const;
    quint64 selectedGeneration() const;
    void selectChannel(int channel);
    void setLayoutEnabled(int count, bool enabled);
    bool channelIdle(int channel) const;
    QString selectedHost() const;
    void setDetections(int channel, const QJsonObject &result);
    void setFullScreenMode(bool on);
    QImage previewFrame(int channel) const;
    QImage alarmFrame(const QString &ip, int *channel = nullptr) const;
    static int selfTest(const QString &directory, bool allChannels = false);
    static int rtspTest(const QString &directory, quint16 port);

  public slots:
    void startAlarm();
    void stopAlarm();

  signals:
    void selectedSourceChanged(int channel, const QString &host);
    void channelsSwapped(int from, int to);
    void dragStopped(int channel);
    void deviceDropped(int channel, qint64 profileId, int stream = -1);
    void pollSwitching();
    void fullscreenRequested(bool on);
    void showStatistics();
    void showAlarmImage();
#ifdef Q_OS_WIN
    void showChannelAlarmImage(int channel);
#endif
    void tipRequested(const QString &message, bool centered = false);
    void activity(const QString &message, int channel = 0);

  private:
    void closeEvent(QCloseEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void showEvent(QShowEvent *event) override;
    struct Impl;
    std::unique_ptr<Impl> d;
};
