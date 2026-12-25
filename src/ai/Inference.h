#pragma once

#include <QImage>
#include <QJsonObject>
#include <QPolygonF>
#include <QTimer>

class QProcess;

namespace ai {

struct Detection {
    int classId = 0;
    QString label;
    double score = 0;
    QPolygonF points;
};

struct Result {
    QImage image;
    int id = 0;
    double ms = 0;
    QList<Detection> detections;
};

class Inference final : public QObject {
    Q_OBJECT
  public:
    explicit Inference(QObject *parent = nullptr);
    ~Inference() override;
    void start(const QString &python, const QString &worker, const QJsonObject &config);
    void stop();
    QJsonObject modelInfo() const { return metadata; }
    bool running() const { return process != nullptr; }
    bool ready() const { return running() && phase == Idle; }
    // One request at a time. A busy worker never queues or replaces a frame.
    bool submit(const QImage &image);

  signals:
    void started();
    void failed(const QString &message);
    void result(const ai::Result &value);

  private:
    enum Phase { Loading, Idle, Encoding, Awaiting };
    void receive();
    void fail(const QString &message);
    QProcess *process = nullptr;
    QTimer deadline;
    QByteArray input;
    QString backend, task;
    QJsonObject metadata;
    Phase phase = Loading;
    int frameId = 0;
    QImage pending;
};

} // namespace ai

Q_DECLARE_METATYPE(ai::Result)
