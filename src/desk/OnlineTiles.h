#pragma once
#include "simulation/Isolation.h"
#include <QtWidgets>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <utility>

// A source exists only for the current, explicitly confirmed viewing session.
class OnlineTiles final : public QObject {
    QCache<QString, QPixmap> cache{192};
    QHash<QString, QNetworkReply *> pending;
    QNetworkAccessManager *manager = nullptr;
    QString source;
    static constexpr int maxBytes = 2 * 1024 * 1024;

    static QString expand(QString text, int z, int x, int y) {
        return text.replace("{z}", QString::number(z))
                   .replace("{x}", QString::number(x))
                   .replace("{y}", QString::number(y));
    }
    static QImage decode(const QByteArray &bytes) {
        QBuffer data;
        data.setData(bytes);
        data.open(QIODevice::ReadOnly);
        const auto format = QImageReader::imageFormat(&data);
        if (format != "png" && format != "jpeg" && format != "webp")
            return {};
        QImageReader reader(&data, format);
        auto size = reader.size();
        if (size.isEmpty() || size.width() != size.height() || size.width() > 1024)
            return {};
        return reader.read().scaled(256, 256, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

  public:
    QString credit;
    std::function<void()> failed, changed;

    void reserveVisible(int count) {
        // Ensure a large screen never continuously evicts tiles still inside its own viewport.
        if (count + 6 > cache.maxCost())
            cache.setMaxCost(count + 6);
    }
    bool active() const { return manager != nullptr; }
    static bool valid(const QString &text) {
        if (!text.startsWith("https://", Qt::CaseInsensitive) &&
            !text.startsWith("http://127.0.0.1", Qt::CaseInsensitive))
            return false;
        const auto path = text.indexOf('/', text.indexOf("://") + 3);
        if (path < 0 || !text.mid(path).contains("{z}") || !text.mid(path).contains("{x}") ||
            !text.mid(path).contains("{y}") || text.left(path).contains('{') || text.contains('\\'))
            return false;
        const QUrl url(expand(text, 3, 4, 5), QUrl::StrictMode);
        return url.isValid() && !url.host().isEmpty() && !url.authority().contains('@') &&
               !url.hasFragment() && (url.scheme() == "https" ||
                                       (url.scheme() == "http" && url.host() == "127.0.0.1"));
    }
    void refresh() {
        for (auto *reply : std::as_const(pending)) {
            reply->disconnect(this);
            reply->abort();
            reply->deleteLater();
        }
        pending.clear();
        cache.clear();
    }
    void stop() {
        refresh();
        source.clear();
        credit.clear();
        if (manager)
            manager->deleteLater();
        manager = nullptr;
    }
    bool configure(QWidget *parent) {
        if (isolation::simulated()) {
            QMessageBox::information(parent, "在线地图", isolation::notice());
            return false;
        }
        QDialog dialog(parent);
        dialog.setObjectName("mapOnlineDialog");
        dialog.setWindowTitle("在线地图");
        dialog.setMinimumWidth(460);
        QFormLayout form(&dialog);
        QLabel notice("请使用已获授权的 XYZ 图源。加载后将向服务商发送当前视野的瓦片编号。\n"
                      "仅在本次在线查看期间使用地址，切换到离线或网格后清除。");
        form.addRow(&notice);
        QLineEdit url(source), owner(credit);
        url.setObjectName("mapTemplate");
        owner.setObjectName("mapAttribution");
        url.setPlaceholderText("https://…/{z}/{x}/{y}.png");
        owner.setMaxLength(120);
        form.addRow("地址模板", &url);
        form.addRow("地图署名", &owner);
        QLabel error;
        error.setObjectName("mapTemplateError");
        form.addRow(&error);
        QDialogButtonBox actions(QDialogButtonBox::Cancel);
        actions.button(QDialogButtonBox::Cancel)->setText("取消");
        auto *load = actions.addButton("加载地图", QDialogButtonBox::AcceptRole);
        load->setObjectName("mapLoadOnline");
        form.addRow(&actions);
        connect(&actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(&actions, &QDialogButtonBox::accepted, &dialog, [&] {
            if (!valid(url.text().trimmed()))
                error.setText("请输入含 {z}、{x}、{y} 的 HTTPS 地址，不支持内嵌用户名和密码。");
            else if (owner.text().trimmed().isEmpty())
                error.setText("请按授权条款填写地图署名。");
            else
                dialog.accept();
        });
        if (dialog.exec() != QDialog::Accepted)
            return false;
        stop();
        source = url.text().trimmed();
        credit = owner.text().trimmed();
        manager = new QNetworkAccessManager(this);
        if (QUrl(expand(source, 0, 0, 0)).host() == "127.0.0.1")
            manager->setProxy(QNetworkProxy::NoProxy);
        return true;
    }
    const QPixmap *tile(int z, int x, int y) {
        const auto key = QString("%1/%2/%3").arg(z).arg(x).arg(y);
        if (auto *hit = cache.object(key))
            return hit;
        if (!manager || pending.size() >= 6 || pending.contains(key))
            return nullptr;
        QNetworkRequest request(QUrl(expand(source, z, x, y), QUrl::StrictMode));
        request.setTransferTimeout(7000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        auto *reply = manager->get(request);
        pending.insert(key, reply);
        reply->setReadBufferSize(maxBytes + 1);
        connect(reply, &QNetworkReply::readyRead, this, [reply] {
            if (reply->bytesAvailable() > maxBytes)
                reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, key, reply] {
            pending.remove(key);
            reply->deleteLater();
            QImage image;
            if (reply->error() == QNetworkReply::NoError && reply->bytesAvailable() <= maxBytes &&
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)
                image = decode(reply->readAll());
            if (image.isNull()) {
                stop();
                failed();
                return;
            }
            cache.insert(key, new QPixmap(QPixmap::fromImage(image)));
            changed();
        });
        return nullptr;
    }
};
