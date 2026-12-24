#pragma once
#include "Soap.h"
#include <QNetworkAccessManager>
#include <QSet>
#include <QQueue>
#include <functional>

namespace onvif {
struct DiscoveryInfo {
    QUrl device;
    QString vendor, model, issue, stream;
    bool withStream = false;
};
bool validMainStream(const QUrl &device, const QString &uri);

// Discovery never propagates an account. An explicit single-device request can also
// use that account for Media 1, confined to the exact same HTTP(S) origin.
class ModelProbe : public QObject {
  public:
    ModelProbe();
    ~ModelProbe() override;
    void enqueue(const QUrl &url);
    bool single(const QUrl &url, const QString &user, const QString &secret, bool withStream = false);
    void stop();
    bool busy() const { return !waiting.isEmpty() || !active.isEmpty(); }
    std::function<void(const DiscoveryInfo &)> completed;

  private:
    QNetworkAccessManager network;
    QSet<QNetworkReply *> active;
    QQueue<QUrl> waiting;
    void pump();
    void start(const DiscoveryInfo &reading, const QString &user, const QString &secret,
               Method method = Method::Device, const QUrl &media = {}, const QString &token = {});
};
} // namespace onvif
