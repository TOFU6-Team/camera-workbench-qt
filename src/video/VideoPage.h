#pragma once

#include <QWidget>
#include <memory>

class VideoPage final : public QWidget {
    Q_OBJECT
  public:
    explicit VideoPage(QWidget *parent = nullptr);
    ~VideoPage() override;
    void stopAll();
    void alarm(const QString &ip);
    void openSource(const QString &url);
    QImage previewFrame(int channel) const;
    static int selfTest(const QString &directory, bool allChannels = false);
    static int rtspTest(const QString &directory, quint16 port);

  signals:
    void activity(const QString &message);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
