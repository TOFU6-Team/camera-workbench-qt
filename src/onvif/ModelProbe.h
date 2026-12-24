#pragma once
#include <QNetworkAccessManager>
#include <QSet>
#include <QQueue>
#include <functional>

namespace onvif {
// A shared search never propagates an account to discovered devices.
// A single explicit request may carry credentials for just that URL.
class ModelProbe : public QObject {
  public:
    ModelProbe();
    ~ModelProbe() override;
    void enqueue(const QUrl &url);
    bool single(const QUrl &url, const QString &user, const QString &secret);
    void stop();
    bool busy() const { return !waiting.isEmpty() || !active.isEmpty(); }
    std::function<void(const QUrl &, const QString &, const QString &, const QString &)> completed;

  private:
    QNetworkAccessManager network;
    QSet<QNetworkReply *> active;
    QQueue<QUrl> waiting;
    void pump();
    void start(const QUrl &url, const QString &user, const QString &secret);
};
} // namespace onvif
