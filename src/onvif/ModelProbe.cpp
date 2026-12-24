#include "ModelProbe.h"
#include "Soap.h"
#include "desk/Language.h"
#include "desk/Store.h"
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>

namespace onvif {
ModelProbe::ModelProbe() {
    network.setProxy(QNetworkProxy::NoProxy);
}
ModelProbe::~ModelProbe() {
    stop();
}
void ModelProbe::stop() {
    waiting.clear();
    const auto replies = active;
    active.clear();
    for (auto *reply : replies) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}
void ModelProbe::enqueue(const QUrl &url) {
    waiting.enqueue(url);
    pump();
}
bool ModelProbe::single(const QUrl &url, const QString &user, const QString &secret) {
    if (busy() || user.isEmpty() != secret.isEmpty() ||
        !::Profile::validOnvif(url.host(), url.toString(QUrl::FullyEncoded)))
        return false;
    start(url, user, secret);
    return true;
}
void ModelProbe::pump() {
    while (!waiting.isEmpty() && active.size() < 4) {
        const auto url = waiting.dequeue();
        if (::Profile::validOnvif(url.host(), url.toString(QUrl::FullyEncoded)))
            start(url, {}, {});
    }
}
void ModelProbe::start(const QUrl &url, const QString &user, const QString &secret) {
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Content-Type", "application/soap+xml; charset=utf-8; action=\"" +
                                             action(Method::Device).toUtf8() + "\"");
    auto *reply = network.post(request, envelope(Method::Device, user, secret));
    active.insert(reply);
    reply->setReadBufferSize(131073);
    QTimer::singleShot(3500, reply, [reply] {
        if (!reply->isFinished())
            reply->abort();
    });
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > 131072)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
        if (!active.remove(reply))
            return;
        reply->deleteLater();
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString vendor, model, error;
        if (http == 401 || http == 403)
            error = ui::text("需设备账号");
        else if (http != 200 || reply->error() != QNetworkReply::NoError || reply->bytesAvailable() > 131072)
            error = ui::text("读取失败");
        else {
            const auto info = parse(Method::Device, reply->readAll());
            if (info.error.isEmpty()) {
                vendor = info.info.value("Manufacturer").simplified().left(100);
                model = info.info.value("Model").trimmed();
            }
            if (model.isEmpty() || model.size() > 100 ||
                model.contains(QRegularExpression("[\\x00-\\x1f\\x7f]"))) {
                vendor.clear();
                model.clear();
                error = ui::text("未返回有效型号");
            }
        }
        pump();
        if (completed)
            completed(url, vendor, model, error);
    });
}
} // namespace onvif
