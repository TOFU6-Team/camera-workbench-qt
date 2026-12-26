#include "simulation/Isolation.h"
#include "OnvifPage.h"
#include "Soap.h"
#include "desk/Store.h"
#include "desk/Language.h"

#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGridLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUuid>
#include <QVBoxLayout>

using onvif::Method;

struct OnvifPage::Impl {
    explicit Impl(OnvifPage *page) : owner(page) {
        manager.setProxy(QNetworkProxy::NoProxy);
        auto *layout = new QVBoxLayout(page);
        auto *heading = new QLabel("ONVIF  ·  设备资料与媒体配置");
        QFont font = heading->font();
        font.setPointSize(qMax(14, font.pointSize() + 3));
        font.setBold(true);
        heading->setFont(font);
        layout->addWidget(heading);
        auto *description = new QLabel("仅查询指定设备的 ONVIF 服务。服务端口可在相机设置中查看。");
        description->setWordWrap(true);
        layout->addWidget(description);
        auto *grid = new QGridLayout;
        host = new QLineEdit;
        host->setPlaceholderText("设备 IPv4");
        port = new QSpinBox;
        port->setRange(1, 65535);
        port->setValue(80);
        secure = new QCheckBox("HTTPS");
        path = new QLineEdit("/onvif/device_service");
        host->setObjectName("onvifHost");
        path->setObjectName("onvifPath");
        port->setObjectName("onvifPort");
        secure->setObjectName("onvifHttps");
        otherPort = new QCheckBox("允许同 IP 媒体服务使用其他端口");
        username = new QLineEdit;
        username->setPlaceholderText("ONVIF 用户名，可选");
        password = new QLineEdit;
        password->setPlaceholderText("密码");
        password->setEchoMode(QLineEdit::Password);
        username->setMaxLength(256);
        password->setMaxLength(1024);
        query = new QPushButton("查询设备");
        auto *clear = new QPushButton("取消并清除");
        clear->setObjectName("onvifClear");
        grid->addWidget(new QLabel("设备"), 0, 0);
        grid->addWidget(host, 0, 1);
        grid->addWidget(port, 0, 2);
        grid->addWidget(secure, 0, 3);
        grid->addWidget(query, 0, 4);
        automatic = new QPushButton("自动取流");
        automatic->setObjectName("onvifAuto");
        automatic->setProperty("primary", true);
        automatic->setToolTip("查询设备，按第一个视频配置取得同 IP 的 RTSP 地址并预览");
        grid->addWidget(automatic, 0, 5);
        grid->addWidget(new QLabel("服务路径"), 1, 0);
        grid->addWidget(path, 1, 1);
        grid->addWidget(otherPort, 1, 2, 1, 3);
        grid->addWidget(new QLabel("账号"), 2, 0);
        grid->addWidget(username, 2, 1);
        grid->addWidget(password, 2, 2, 1, 2);
        grid->addWidget(clear, 2, 4, 1, 2);
        grid->setColumnStretch(1, 2);
        layout->addLayout(grid);
        info = new QLabel;
        info->setWordWrap(true);
        info->setTextFormat(Qt::PlainText);
        info->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(info);
        table = new QTableWidget(0, 6);
        table->setHorizontalHeaderLabels({"配置名称", "标识", "编码", "分辨率", "帧率上限", "码率 kb/s"});
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        table->setAlternatingRowColors(true);
        table->verticalHeader()->hide();
        table->setShowGrid(false);
        layout->addWidget(table, 1);
        auto *actions = new QHBoxLayout;
        fetch = new QPushButton("获取流地址");
        address = new QLineEdit;
        address->setReadOnly(true);
        address->setPlaceholderText("选择一行配置以获取 RTSP 地址");
        transfer = new QPushButton("送到视频监看");
        actions->addWidget(fetch);
        actions->addWidget(address, 1);
        actions->addWidget(transfer);
        layout->addLayout(actions);
        useCredentials = new QCheckBox("将本次账号用于同一设备的 RTSP 预览");
        auto *events = new QHBoxLayout;
        events->addWidget(useCredentials, 1);
        subscribe = new QPushButton("订阅事件（自动续订）");
        subscribe->setObjectName("onvifSubscribe");
        subscribe->setToolTip(
            ui::text("仅限启用且地址匹配的摄像机。每次申请 10 分钟，离开此页即停止接收和续订。"));
        events->addWidget(subscribe);
        layout->addLayout(events);
        poll.setSingleShot(true);
        refresh.setSingleShot(true);
        refresh.setTimerType(Qt::PreciseTimer);
        QObject::connect(subscribe, &QPushButton::clicked, page, [this] {
            if (eventName.isEmpty())
                begin(false, true);
            else
                stopEvents("已停止接收 ONVIF 事件。");
        });
        QObject::connect(&poll, &QTimer::timeout, page, [this] {
            if (!eventName.isEmpty() && !pending)
                send(Method::Pull);
        });
        QObject::connect(&refresh, &QTimer::timeout, page, [this] {
            if (eventName.isEmpty())
                return;
            poll.stop();
            // Keep one outstanding long poll alive until the replacement is ready.
            // It may carry an alarm during the handover, but cannot start another poll.
            lastPull = pending;
            pending = nullptr;
            send(Method::Subscribe);
        });
        message = new QLabel(
            "用户名与密码均留空时不附加认证。支持 WS-Security UsernameToken，请保持设备时钟同步。");
        message->setObjectName("onvifStatus");
        message->setWordWrap(true);
        message->setTextFormat(Qt::PlainText);
        layout->addWidget(message);
        QObject::connect(secure, &QCheckBox::toggled, page, [this](bool tls) {
            if (port->value() == 80 || port->value() == 443)
                port->setValue(tls ? 443 : 80);
            invalidate(true);
        });
        QObject::connect(port, &QSpinBox::valueChanged, page, [this] { invalidate(true); });
        for (auto *entry : {host, path})
            QObject::connect(entry, &QLineEdit::textChanged, page, [this] { invalidate(true); });
        for (auto *entry : {username, password})
            QObject::connect(entry, &QLineEdit::textChanged, page, [this] {
                if (pending || !deviceUrl.isEmpty()) {
                    useCredentials->setChecked(false);
                    invalidate(false);
                }
            });
        QObject::connect(clear, &QPushButton::clicked, page, [this] {
            invalidate(true);
            message->setText("已清除账号和本次查询");
        });
        QObject::connect(otherPort, &QCheckBox::toggled, page, [this] { invalidate(false); });
        QObject::connect(query, &QPushButton::clicked, page, [this] { begin(); });
        QObject::connect(automatic, &QPushButton::clicked, page, [this] { begin(true); });
        QObject::connect(table, &QTableWidget::currentCellChanged, page, [this](int row, int, int previous, int) {
            if (previous == row)
                return;
            if (!address->text().isEmpty() && row >= 0)
                message->setText("已切换配置，请重新获取流地址");
            address->clear();
            update();
        });
        QObject::connect(fetch, &QPushButton::clicked, page, [this] {
            autoPlay = false;
            if (table->currentRow() < 0)
                return;
            address->clear();
            send(Method::Stream, table->item(table->currentRow(), 1)->text());
        });
        QObject::connect(transfer, &QPushButton::clicked, page, [this] {
            QUrl url(address->text(), QUrl::StrictMode);
            if (!onvif::permitted(deviceUrl, url, true, false))
                return;
            if (useCredentials->isChecked() && !username->text().isEmpty()) {
                url.setUserName(username->text());
                url.setPassword(password->text());
            }
            emit owner->streamSelected(QString::fromLatin1(url.toEncoded()));
        });
        update();
    }

    void update() {
        const bool listening = !eventName.isEmpty();
        const bool idle = !pending && !listening;
        subscribe->setEnabled(idle || listening);
        subscribe->setText(ui::text(listening ? "停止订阅" : "订阅事件（自动续订）"));
        query->setEnabled(idle);
        automatic->setEnabled(idle);
        useCredentials->setEnabled(idle);
        for (auto *control : QList<QWidget *>{host, port, secure, path, otherPort, username, password, table})
            control->setEnabled(idle);
        fetch->setEnabled(idle && table->currentRow() >= 0);
        transfer->setEnabled(idle && !address->text().isEmpty());
    }

    void abortRequest(QNetworkReply *&request) {
        if (!request)
            return;
        auto *reply = request;
        request = nullptr;
        reply->disconnect(owner);
        reply->abort();
        reply->deleteLater();
    }

    void cancel() {
        abortRequest(lastPull);
        abortRequest(pending);
    }

    void resetEvents() {
        poll.stop();
        refresh.stop();
        abortRequest(lastPull);
        eventName.clear();
        eventService.clear();
        eventUrl.clear();
        if (!activeEvents.isEmpty()) {
            activeEvents.clear();
            emit owner->eventAlarm(false);
        }
    }

    // Re-create on the selected Events service, never on a PullPoint URL. The
    // original requests 600 s. A camera can grant less or shorten a running lease.
    bool scheduleRefresh(qint64 leaseMs, bool created) {
        if (created && leaseMs >= 0 && leaseMs < 1000) {
            stopEvents("设备返回的订阅时间无效，已停止订阅。");
            return false;
        }
        if (!created && (leaseMs < 0 || !refresh.isActive()))
            return true;
        qint64 delay = 600000;
        if (leaseMs >= 0) {
            delay = qMin(delay, leaseMs - qMin<qint64>(1000, leaseMs / 10));
            if (created)
                delay -= creation.elapsed();
            // Never let a bad clock or a stale response cause a tight retry loop.
            delay = qMax<qint64>(delay, qMax<qint64>(1, 900 - creation.elapsed()));
        }
        if (created || delay < refresh.remainingTime())
            refresh.start(int(delay));
        return true;
    }

    void deliver(const onvif::Response &result, bool previous) {
        if (!authorized())
            return stopEvents("摄像机档案已变化，已停止订阅。");
        for (const auto &item : result.events) {
            const auto state = item.first == "IsMotion" ? ui::text(item.second ? "移动侦测" : "移动结束")
                                                        : ui::text(item.second ? "触发报警" : "报警恢复");
            message->setText(eventName + " " + state);
            if (item.second) {
                activeEvents.insert(item.first);
                emit owner->eventAlarm(true);
            } else if (activeEvents.remove(item.first) && activeEvents.isEmpty())
                emit owner->eventAlarm(false);
            emit owner->eventReceived(eventName, deviceUrl.host(), state, item.second);
            if (eventName.isEmpty())
                return;
        }
        if (!previous && scheduleRefresh(result.leaseMs, false))
            poll.start(500);
    }

    void stopEvents(const QString &reason) {
        resetEvents();
        cancel();
        update();
        message->setText(ui::text(reason));
    }

    void invalidate(bool resetAccount) {
        resetEvents();
        autoPlay = false;
        cancel();
        if (resetAccount) {
            const QSignalBlocker blockUser(username), blockPassword(password), blockPort(otherPort);
            username->clear();
            password->clear();
            useCredentials->setChecked(false);
            otherPort->setChecked(false);
        }
        address->clear();
        deviceUrl.clear();
        mediaUrl.clear();
        info->clear();
        table->setRowCount(0);
        message->setText("已更新查询条件，请重新读取");
        update();
    }

    void begin(bool play = false, bool events = false) {
        invalidate(false);
        autoPlay = play;
        QHostAddress addressIp(host->text().trimmed());
        const int first = int(addressIp.toIPv4Address() >> 24);
        if (addressIp.protocol() != QAbstractSocket::IPv4Protocol ||
            addressIp.toString() != host->text().trimmed() || first < 1 || first > 223) {
            message->setText("请输入一台设备的完整 IPv4 地址");
            return;
        }
        if (username->text().isEmpty() != password->text().isEmpty()) {
            message->setText("请同时填写账号与密码，或全部留空");
            return;
        }
        if (!path->text().startsWith('/') || path->text().startsWith("//") || path->text().contains('?') ||
            path->text().contains('#')) {
            message->setText("请输入以 / 开头的设备服务路径");
            return;
        }
        deviceUrl.setScheme(secure->isChecked() ? "https" : "http");
        deviceUrl.setHost(addressIp.toString());
        deviceUrl.setPort(port->value());
        deviceUrl.setPath(path->text());
        if (events) {
            if (owner->isVisible() && owner->eventDevice)
                eventName = owner->eventDevice(deviceUrl);
            if (eventName.isEmpty())
                return stopEvents("请先启用摄像机档案，并核对已保存的 ONVIF 服务地址。");
            send(Method::EventCapabilities);
            return;
        }
        send(Method::Device);
    }

    void send(Method method, const QString &profile = {}) {
        if (isolation::simulated())
            return message->setText(isolation::notice());
        const bool media = method == Method::Profiles || method == Method::Stream;
        const bool eventCall = method == Method::Subscribe || method == Method::Pull;
        const QUrl url = method == Method::Subscribe ? eventService
                         : method == Method::Pull    ? eventUrl
                         : media                     ? mediaUrl
                                                     : deviceUrl;
        if (eventCall && !authorized())
            return stopEvents("摄像机档案已变化，已停止订阅。");
        if (!onvif::permitted(deviceUrl, url, false, media && otherPort->isChecked())) {
            if (eventCall)
                return stopEvents("未取得同一设备、协议和端口的 ONVIF 事件地址。");
            message->setText("设备报告的媒体服务地址与所选设备、协议或允许的端口不符");
            return;
        }
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setRawHeader("Content-Type", "application/soap+xml; charset=utf-8; action=\"" +
                                                 onvif::action(method).toUtf8() + "\"");
        if (method == Method::Subscribe)
            creation.start();
        const int wait = method == Method::Pull ? qBound(1, (refresh.remainingTime() - 200) / 1000, 60) : 60;
        const QByteArray body = onvif::envelope(method, username->text(), password->text(),
                                                eventCall ? url.toString(QUrl::FullyEncoded) : profile, wait);
        auto *reply = manager.post(request, body);
        pending = reply;
        if (method == Method::EventCapabilities)
            message->setText(ui::text("正在申请 ONVIF 事件订阅…"));
        else if (!eventCall)
            message->setText("正在读取 " + onvif::action(method).section('/', -1) + "…");
        update();
        reply->setReadBufferSize(2 * 1024 * 1024 + 1);
        QTimer::singleShot(method == Method::Pull ? 69000 : 9000, reply, [this, reply] {
            if (pending == reply) {
                resetEvents();
                cancel();
                update();
                message->setText("响应超时，已停止查询");
            }
        });
        QObject::connect(reply, &QNetworkReply::readyRead, owner, [this, reply] {
            if (reply->bytesAvailable() > 2 * 1024 * 1024) {
                resetEvents();
                cancel();
                update();
                message->setText("响应超过 2 MiB，已停止查询");
            }
        });
        QObject::connect(reply, &QNetworkReply::finished, owner, [this, reply, method, profile, url] {
            if (reply == lastPull) {
                lastPull = nullptr;
                reply->deleteLater();
                if (reply->error() == QNetworkReply::NoError &&
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
                    const auto data = onvif::parse(Method::Pull, reply->readAll());
                    if (data.error.isEmpty())
                        deliver(data, true);
                }
                return;
            }
            if (pending != reply)
                return;
            pending = nullptr;
            reply->deleteLater();
            update();
            const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (code != 200 || reply->error() != QNetworkReply::NoError) {
                resetEvents();
                update();
                if (code == 401 || code == 403)
                    message->setText("设备拒绝访问，请核对 ONVIF 账号、权限和认证方式");
                else if (code > 0)
                    message->setText(QString("设备返回 HTTP %1，请检查服务路径、时钟与权限").arg(code));
                else
                    message->setText("无法连接 ONVIF 服务，请检查地址、网络和证书");
                return;
            }
            auto result = onvif::parse(method, reply->readAll());
            if (!result.error.isEmpty()) {
                return stopEvents(result.error);
            }
            switch (method) {
            case Method::EventCapabilities:
            case Method::Subscribe: {
                const QUrl reference(result.endpoint, QUrl::StrictMode);
                const QUrl next = url.resolved(reference);
                if (result.endpoint.isEmpty() || result.endpoint.size() > 2048 || !reference.isValid() ||
                    (reference.isRelative() && !result.endpoint.startsWith('/')) ||
                    next.authority().contains('@') || !onvif::permitted(deviceUrl, next, false, false))
                    return stopEvents("未取得同一设备、协议和端口的 ONVIF 事件地址。");
                if (method == Method::EventCapabilities) {
                    eventService = next;
                    return send(Method::Subscribe);
                }
                abortRequest(lastPull);
                if (!authorized())
                    return stopEvents("摄像机档案已变化，已停止订阅。");
                if (!scheduleRefresh(result.leaseMs, true))
                    return;
                if (eventUrl.isEmpty())
                    message->setText(ui::text("正在接收 ONVIF 事件…"));
                eventUrl = next;
                poll.start(100);
                break;
            }
            case Method::Pull:
                deliver(result, false);
                break;
            case Method::Device:
                info->setText(
                    QString("厂商  %1    型号  %2    固件  %3\n序列号  %4    硬件  %5")
                        .arg(result.info.value("Manufacturer", "—"), result.info.value("Model", "—"),
                             result.info.value("FirmwareVersion", "—"),
                             result.info.value("SerialNumber", "—"), result.info.value("HardwareId", "—")));
                send(Method::Capabilities);
                break;
            case Method::Capabilities:
                if (result.endpoint.isEmpty()) {
                    message->setText("设备未报告 Media 1 服务");
                    return;
                }
                mediaUrl = deviceUrl.resolved(QUrl(result.endpoint, QUrl::StrictMode));
                send(Method::Profiles);
                break;
            case Method::Profiles: {
                int firstVideo = -1;
                for (const auto &p : result.profiles) {
                    // Some cameras list a talkback-only profile before the actual video profiles.
                    if (p.audio && !p.video)
                        continue;
                    const int row = table->rowCount();
                    if (p.video && firstVideo < 0)
                        firstVideo = row;
                    table->insertRow(row);
                    int col = 0;
                    for (const QString &value : QStringList{
                             p.name, p.token, p.codec,
                             p.width.isEmpty() ? QString() : p.width + " × " + p.height, p.rate, p.bitrate})
                        table->setItem(row, col++, new QTableWidgetItem(value));
                }
                if (!table->rowCount()) {
                    message->setText("设备未报告可用的视频配置");
                    break;
                }
                table->setCurrentCell(qMax(0, firstVideo), 0);
                message->setText(QString("已读取 %1 个视频配置").arg(table->rowCount()));
                if (autoPlay) {
                    send(Method::Stream, table->item(table->currentRow(), 1)->text());
                    return;
                }
                break;
            }
            case Method::Stream: {
                if (table->currentRow() < 0 || table->item(table->currentRow(), 1)->text() != profile) {
                    message->setText("已切换配置，请重新获取流地址");
                    break;
                }
                QUrl uri(result.stream, QUrl::StrictMode);
                uri.setUserInfo(QString());
                if (!onvif::permitted(deviceUrl, uri, true, false)) {
                    message->setText("未收到同 IP 的有效 RTSP 地址");
                    break;
                }
                const auto encoded = uri.toEncoded();
                if (encoded.size() > address->maxLength()) {
                    message->setText("设备返回的流地址过长，请更换配置");
                    break;
                }
                address->setText(QString::fromLatin1(encoded));
                message->setText("已移除地址中的账号信息，流地址可能含临时令牌，请勿公开");
                if (autoPlay) {
                    autoPlay = false;
                    update();
                    transfer->click();
                    return;
                }
                break;
            }
            }
            update();
        });
    }

    bool authorized() const {
        return !eventName.isEmpty() && owner->isVisible() && owner->eventDevice &&
               owner->eventDevice(deviceUrl) == eventName;
    }

    OnvifPage *owner;
    QPushButton *subscribe;
    QTimer poll, refresh;
    QElapsedTimer creation;
    QNetworkReply *lastPull = nullptr;
    QUrl eventService, eventUrl;
    QSet<QString> activeEvents;
    QString eventName;
    QNetworkAccessManager manager;
    QNetworkReply *pending = nullptr;
    QUrl deviceUrl, mediaUrl;
    QLineEdit *host, *path, *username, *password, *address;
    QSpinBox *port;
    QCheckBox *secure, *otherPort, *useCredentials;
    QTableWidget *table;
    bool autoPlay = false;
    QPushButton *query, *fetch, *transfer, *automatic;
    QLabel *info, *message;
};

OnvifPage::OnvifPage(QWidget *parent) : QWidget(parent), d(std::make_unique<Impl>(this)) {
}
OnvifPage::~OnvifPage() {
    d->cancel();
}
void OnvifPage::hideEvent(QHideEvent *event) {
    if (!d->eventName.isEmpty())
        d->stopEvents("已停止接收 ONVIF 事件。");
    if (d->autoPlay && d->pending) {
        d->invalidate(false);
        d->message->setText("已离开 ONVIF 页面，自动取流已取消");
    }
    QWidget::hideEvent(event);
}
void OnvifPage::stopAll() {
    d->invalidate(true);
}
void OnvifPage::checkSubscription(const QString &removedName) {
    if (!d->eventName.isEmpty() && (d->eventName == removedName || !d->authorized()))
        d->stopEvents("摄像机档案已变化，已停止订阅。");
}
void OnvifPage::setEndpoint(const QUrl &url) {
    d->invalidate(true);
    d->host->setText(url.host());
    d->secure->setChecked(url.scheme() == "https");
    d->port->setValue(url.port(d->secure->isChecked() ? 443 : 80));
    d->path->setText(url.path().isEmpty() ? "/onvif/device_service" : url.path());
}
void OnvifPage::setProfileEndpoint(const QString &ip, const QString &endpoint) {
    // Filling a profile never starts a request or reuses another profile's media policy.
    d->otherPort->setChecked(false);
    if (Profile::validOnvif(ip, endpoint))
        return setEndpoint(QUrl(endpoint, QUrl::StrictMode));
    QUrl standard;
    standard.setScheme("http");
    standard.setHost(ip);
    setEndpoint(standard);
}
void OnvifPage::setHost(const QString &ip) {
    d->host->setText(ip);
}

int OnvifPage::selfTest() {
    const QUrl local("http://127.0.0.1:8000/onvif/device_service");
    if (onvif::permitted(local, QUrl("http://192.0.2.1/media"), false, true) ||
        onvif::permitted(local, QUrl("http://127.0.0.1:8080/media"), false, false) ||
        onvif::permitted(local, QUrl("file:///example"), true, true) ||
        onvif::parse(Method::Device, "<!DOCTYPE invalid><invalid/>").error.isEmpty())
        return 1;
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0))
        return 2;
    const QString secret = QUuid::createUuid().toString(QUuid::WithoutBraces);
    int received = 0;
    bool invalid = false;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        QTcpSocket *socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
            const QByteArray req = socket->peek(socket->bytesAvailable());
            const auto boundary = req.indexOf("\r\n\r\n");
            if (boundary < 0)
                return;
            int length = 0;
            for (const auto &line : req.left(boundary).split('\n')) {
                if (line.toLower().startsWith("content-length:"))
                    length = line.mid(15).trimmed().toInt();
            }
            if (req.size() < boundary + 4 + length)
                return;
            socket->readAll();
            if (req.contains(secret.toUtf8()) || !req.contains("#PasswordDigest") ||
                !req.contains("user&amp;test"))
                invalid = true;
            const auto method = static_cast<Method>(received++);
            const auto uri = onvif::action(method);
            if (received > 4 || !req.contains(uri.toUtf8())) {
                invalid = true;
                return;
            }
            QString fields;
            switch (method) {
            case Method::EventCapabilities:
            case Method::Subscribe:
            case Method::Pull:
                invalid = true;
                return;
            case Method::Device:
                fields = "<Model>FixtureCam</Model>";
                break;
            case Method::Capabilities:
                fields = QString("<Capabilities><Media><XAddr>http://127.0.0.1:%1/media</XAddr>"
                                 "</Media></Capabilities>")
                             .arg(server.serverPort());
                break;
            case Method::Profiles:
                fields = "<Profiles token=\"talkback\"><AudioEncoderConfiguration/></Profiles>"
                         "<Profiles token=\"p&amp;t\"><Name>Test</Name>"
                         "<VideoEncoderConfiguration><Encoding>H264</Encoding><Resolution>"
                         "<Width>640</Width><Height>360</Height></Resolution></VideoEncoderConfiguration>"
                         "</Profiles><Profiles token=\"sub\"><VideoSourceConfiguration/></Profiles>";
                break;
            case Method::Stream:
                if (!req.contains("p&amp;t") || !req.startsWith("POST /media "))
                    invalid = true;
                fields = "<MediaUri><Uri>rtsp://127.0.0.1:8554/example</Uri></MediaUri>";
                break;
            }
            const QByteArray reply =
                QString("<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\"><s:Body>"
                        "<%1Response xmlns=\"%2\">%3</%1Response></s:Body></s:Envelope>")
                    .arg(uri.section('/', -1), uri.section('/', 0, -2), fields)
                    .toUtf8();
            socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/soap+xml\r\n"
                          "Content-Length: " +
                          QByteArray::number(reply.size()) + "\r\n\r\n" + reply);
            socket->disconnectFromHost();
        });
    });
    OnvifPage page;
    auto &ui = *page.d;
    auto *clear = page.findChild<QPushButton *>("onvifClear");
    page.resize(891, 534);
    page.show();
    if (!clear || !clear->isVisible() || ui.fetch->isEnabled() || ui.transfer->isEnabled())
        return 10;
    for (auto *button : {ui.query, ui.automatic, ui.fetch, ui.transfer, clear}) {
        if (!button->isVisible() || !page.rect().contains(button->geometry()))
            return 10;
    }
    ui.query->click();
    if (ui.pending || !ui.message->text().contains("IPv4"))
        return 11;
    ui.secure->click();
    if (!ui.secure->isChecked() || ui.port->value() != 443)
        return 12;
    ui.secure->click();
    if (ui.port->value() != 80)
        return 12;
    page.setHost("127.0.0.1");
    ui.port->setValue(server.serverPort());
    ui.username->setText("user&test");
    ui.automatic->click();
    if (ui.pending || !ui.message->text().contains("同时填写"))
        return 13;
    ui.path->setText("missing-slash");
    ui.query->click();
    if (ui.pending || !ui.message->text().contains("服务路径"))
        return 14;
    ui.path->setText("/onvif/device_service");
    ui.username->setText("user&test");
    ui.password->setText(secret);
    QEventLoop loop;
    QTimer poll;
    bool asked = false;
    bool autoCheck = false;
    QString stream;
    QObject::connect(&page, &OnvifPage::streamSelected, &loop, [&](const QString &url) { stream = url; });
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (ui.pending)
            return;
        if (invalid || !ui.info->text().contains("FixtureCam") || ui.table->rowCount() != 2 ||
            ui.table->item(0, 3)->text() != "640 × 360") {
            qWarning() << ui.message->text();
            loop.exit(3);
            return;
        }
        if (!asked) {
            asked = true;
            ui.fetch->click();
            return;
        }
        if (!autoCheck) {
            ui.table->setCurrentCell(0, 3);
            ui.transfer->click();
            if (received != 4 || invalid || stream != "rtsp://127.0.0.1:8554/example") {
                loop.exit(4);
                return;
            }
            ui.useCredentials->click();
            ui.transfer->click();
            const QUrl authenticated(stream);
            if (authenticated.userName() != "user&test" || authenticated.password() != secret ||
                ui.address->text() != "rtsp://127.0.0.1:8554/example") {
                loop.exit(15);
                return;
            }
            ui.useCredentials->click();
            ui.table->setCurrentCell(1, 0);
            if (ui.transfer->isEnabled() || !ui.address->text().isEmpty()) {
                loop.exit(6);
                return;
            }
            autoCheck = true;
            received = 0;
            stream.clear();
            ui.automatic->click();
            return;
        }
        if (received != 4 || invalid || stream != "rtsp://127.0.0.1:8554/example") {
            loop.exit(4);
            return;
        }
        ui.useCredentials->click();
        ui.username->setText("new-user");
        if (!ui.address->text().isEmpty() || ui.transfer->isEnabled() || ui.fetch->isEnabled() ||
            ui.table->rowCount() || ui.useCredentials->isChecked()) {
            loop.exit(7);
            return;
        }
        ui.otherPort->click();
        if (!ui.otherPort->isChecked()) {
            loop.exit(16);
            return;
        }
        page.setHost("127.0.0.2");
        if (!ui.password->text().isEmpty() || ui.otherPort->isChecked()) {
            loop.exit(8);
            return;
        }
        page.setHost("127.0.0.1");
        ui.username->setText("user&test");
        ui.password->setText(secret);
        ui.query->click();
        if (!ui.pending || ui.query->isEnabled() || ui.automatic->isEnabled() ||
            ui.host->isEnabled() || !clear->isEnabled()) {
            loop.exit(17);
            return;
        }
        clear->click();
        if (ui.pending || !ui.query->isEnabled() || !ui.username->text().isEmpty() ||
            !ui.password->text().isEmpty() || !ui.message->text().contains("已清除")) {
            loop.exit(18);
            return;
        }
        ui.automatic->click();
        if (!ui.pending || !ui.autoPlay) {
            loop.exit(9);
            return;
        }
        page.hide();
        loop.exit(!ui.pending && !ui.autoPlay && ui.automatic->isEnabled() &&
                          ui.message->text().contains("自动取流已取消")
                      ? 0
                      : 9);
    });
    poll.start(20);
    QTimer::singleShot(5000, &loop, [&loop] { loop.exit(5); });
    ui.query->click();
    const int result = loop.exec();
    if (result == 0)
        qInfo() << "PASS ONVIF manual and automatic stream selection on loopback";
    return result;
}
