#include "simulation/Isolation.h"
#include "ModelProbe.h"
#include "desk/Access.h"
#include "desk/Language.h"
#include "desk/Store.h"
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>

namespace onvif {
bool validMainStream(const QUrl &device, const QString &uri) {
    const QUrl url(uri, QUrl::StrictMode);
    const auto path = url.path();
    return ::Profile::validOnvif(device.host(), device.toString(QUrl::FullyEncoded)) &&
           permitted(device, url, true, false) && !url.hasQuery() && !url.authority().contains('@') &&
           !path.startsWith("//") && !path.contains('?') && !path.contains('#') &&
           !path.contains(QRegularExpression("[\\x00-\\x1f\\x7f]")) && url.toEncoded().size() <= 2048;
}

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
    if (isolation::simulated())
        return;
    waiting.enqueue(url);
    pump();
}
bool ModelProbe::single(const QUrl &url, const QString &user, const QString &secret, bool withStream) {
    if (isolation::simulated() || busy() || user.isEmpty() != secret.isEmpty() ||
        !::Profile::validOnvif(url.host(), url.toString(QUrl::FullyEncoded)))
        return false;
    DiscoveryInfo reading;
    reading.device = url;
    reading.withStream = withStream;
    start(reading, user, secret);
    return true;
}
void ModelProbe::pump() {
    while (!waiting.isEmpty() && active.size() < 4) {
        const auto url = waiting.dequeue();
        if (::Profile::validOnvif(url.host(), url.toString(QUrl::FullyEncoded)))
            start({url}, {}, {});
    }
}
void ModelProbe::start(const DiscoveryInfo &reading, const QString &user, const QString &secret,
                       Method method, const QUrl &media, const QString &token) {
    QNetworkRequest request(media.isEmpty() ? reading.device : media);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Content-Type",
                         "application/soap+xml; charset=utf-8; action=\"" + action(method).toUtf8() + "\"");
    auto *reply = network.post(request, envelope(method, user, secret, token));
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
    connect(reply, &QNetworkReply::finished, this, [this, reply, reading, media, method, user, secret] {
        if (!active.remove(reply))
            return;
        reply->deleteLater();
        auto result = reading;
        auto done = [&](const QString &issue = {}) {
            result.issue = issue;
            pump();
            if (completed)
                completed(result);
        };
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (http == 401 || http == 403)
            return done(ui::text("需设备账号"));
        if (http != 200 || reply->error() != QNetworkReply::NoError || reply->bytesAvailable() > 131072)
            return done(ui::text("读取失败"));
        const auto data = parse(method, reply->readAll());
        if (!data.error.isEmpty())
            return done(ui::text(data.error));
        if (method == Method::Device) {
            const auto model = data.info.value("Model").trimmed();
            if (model.isEmpty() || model.size() > 100 ||
                model.contains(QRegularExpression("[\\x00-\\x1f\\x7f]")))
                return done(ui::text("未返回有效型号"));
            result.vendor = data.info.value("Manufacturer").simplified().left(100);
            result.model = model;
            if (!result.withStream || discovery::Equipment{result.vendor, model}.kind() != "IPC")
                return done();
            return start(result, user, secret, Method::Capabilities);
        }
        if (method == Method::Capabilities) {
            if (data.endpoint.isEmpty())
                return done(ui::text("设备未报告 Media 1 服务"));
            const QUrl endpoint(data.endpoint, QUrl::StrictMode);
            const auto service = result.device.resolved(endpoint);
            if (!endpoint.isValid() || !permitted(result.device, service, false, false) ||
                !::Profile::validOnvif(result.device.host(), service.toString(QUrl::FullyEncoded)))
                return done(ui::text("媒体服务必须与当前设备使用相同的 IP、协议和端口。"));
            return start(result, user, secret, Method::Profiles, service);
        }
        if (method == Method::Profiles) {
            for (const auto &profile : data.profiles)
                if (profile.video)
                    return start(result, user, secret, Method::Stream, media, profile.token);
            return done(ui::text("设备未报告可用的视频配置"));
        }
        if (!validMainStream(result.device, data.stream))
            return done(ui::text("主码流须为同 IP 的 RTSP 地址，不能含账号、查询参数或片段。"));
        result.stream = QUrl(data.stream, QUrl::StrictMode).toString(QUrl::FullyEncoded);
        done();
    });
}
} // namespace onvif
