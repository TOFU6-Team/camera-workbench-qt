#pragma once

#include <QWidget>
#include <memory>

class VideoPage;
class TofuPage;

// One explicitly selected source and local model. No device commands or event writes.
class LocalAIPage final : public QWidget {
    Q_OBJECT
  public:
    LocalAIPage(VideoPage *video, TofuPage *tofu, QWidget *parent = nullptr);
    ~LocalAIPage() override;
    void stop();
    void prepareSimulation();
    QJsonObject currentResult() const;
    bool prepareChannel(int channel);
    bool analyzeChannel(int channel);
    int runningChannel() const;
  signals:
    void streamAnalysis(int channel, const QString &status);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
