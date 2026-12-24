#include "Access.h"
#include "device/DeviceWire.h"
#include <QtWidgets>
#include <QtNetwork>
#ifdef Q_OS_MACOS
#include <Security/Security.h>
#endif

namespace {
QString pathFor(const Profile &p, bool sub) {
    const QString address = sub ? p.sub : p.main;
    if (!address.isEmpty())
        return address;
    return QString("rtsp://%1:554/live/%2").arg(p.ip).arg(sub ? 2 : 1);
}

enum class Action { Store, Read, Remove };
bool credential(Action mode, const QString &identity, QString &account, QString &secret) {
#ifdef Q_OS_MACOS
    auto item = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                          &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(item, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(item, kSecAttrService, CFSTR("TOFU6 Startup"));
    auto name = identity.toCFString();
    CFDictionarySetValue(item, kSecAttrAccount, name);
    CFRelease(name);
    bool ok = false;
    if (mode == Action::Remove) {
        auto status = SecItemDelete(item);
        ok = status == errSecSuccess || status == errSecItemNotFound;
    } else if (mode == Action::Store) {
        auto values = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                                &kCFTypeDictionaryValueCallBacks);
        auto payload = QJsonDocument(QJsonArray{account, secret}).toJson(QJsonDocument::Compact);
        auto data =
            CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(payload.constData()), payload.size());
        CFDictionarySetValue(values, kSecValueData, data);
        const auto status = SecItemUpdate(item, values);
        if (status == errSecItemNotFound) {
            CFDictionarySetValue(item, kSecValueData, data);
            ok = SecItemAdd(item, nullptr) == errSecSuccess;
        } else
            ok = status == errSecSuccess;
        CFRelease(values);
        CFRelease(data);
    } else {
        CFDictionarySetValue(item, kSecReturnData, kCFBooleanTrue);
        CFTypeRef data = nullptr;
        if (SecItemCopyMatching(item, &data) == errSecSuccess && data) {
            auto fields =
                QJsonDocument::fromJson(QByteArray::fromCFData(static_cast<CFDataRef>(data))).array();
            if (fields.size() == 2) {
                account = fields.at(0).toString();
                secret = fields.at(1).toString();
                ok = !account.isEmpty() && !secret.isEmpty();
            }
            CFRelease(data);
        }
    }
    CFRelease(item);
    return ok;
#else
    Q_UNUSED(mode)
    Q_UNUSED(identity)
    Q_UNUSED(account)
    Q_UNUSED(secret)
    return false;
#endif
}

QString prefix(int id) {
    return "access/profile-" + QString::number(id) + "/";
}
} // namespace

QString Access::url() const {
    return pathFor(device, sub);
}
QString Access::identity() const {
    auto fields = QJsonArray{device.id, device.ip, device.control, device.data, device.main, device.sub,
                             shared,    sub,       control,        data,        video};
    return QCryptographicHash::hash(QJsonDocument(fields).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256)
        .toHex();
}
bool Access::needsLogin() const {
    return device.id && QSettings().value(prefix(device.id) + "auth").toBool();
}
Access Access::from(const Profile &p) {
    Access a;
    a.device = p;
    if (p.kind == "NVR")
        a.control = a.data = false;
    if (!p.id)
        return a;
    QSettings cfg;
    const QString key = prefix(p.id);
    a.retry = cfg.value(key + "retry", true).toBool();
    a.control = cfg.value(key + "control", a.control).toBool();
    a.video = cfg.value(key + "video", true).toBool();
    a.data = cfg.value(key + "data", a.data).toBool();
    a.shared = cfg.value(key + "shared", true).toBool();
    a.sub = cfg.value(key + "sub", false).toBool();
    a.saved = true;
    a.startup = cfg.value("access/start").toString() == a.identity();
    return a;
}
void Access::forgetProfile(const Profile &p) {
    if (!p.id)
        return;
    QSettings cfg;
    if (from(p).startup || cfg.value("access/startId").toInt() == p.id)
        forgetStartup();
    cfg.remove(prefix(p.id).chopped(1));
}
void Access::forgetStartup() {
    QSettings cfg;
    const auto key = cfg.value("access/start").toString();
    cfg.remove("access/start");
    cfg.remove("access/startId");
    if (!key.isEmpty() && cfg.value("access/keychain").toBool()) {
        QString user, secret;
        credential(Action::Remove, key, user, secret);
    }
    cfg.remove("access/keychain");
}
bool Access::restore(Store &store, Access &a) {
    const auto key = QSettings().value("access/start").toString();
    if (key.isEmpty())
        return false;
    for (auto &p : store.profiles()) {
        auto candidate = from(p);
        if (!p.enabled || candidate.identity() != key || !p.validate().isEmpty())
            continue;
        a = candidate;
        if (a.needsLogin()) {
            if (!QSettings().value("access/keychain").toBool() ||
                !credential(Action::Read, key, a.user, a.secret))
                return false;
        }
        return true;
    }
    return false;
}

bool Access::edit(QWidget *parent, Store &store, Access &plan, bool test) {
    QDialog dialog(parent);
    dialog.setWindowTitle("设备接入");
    dialog.setObjectName("accessDialog");
    dialog.setMinimumWidth(474);
    auto *body = new QVBoxLayout(&dialog);
    body->setContentsMargins(20, 18, 20, 15);
    body->setSpacing(12);
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(9);
    body->addLayout(form);
    auto field = [&](QString name, QString label, QString value, QString hint) {
        auto *e = new QLineEdit(value);
        e->setObjectName(name);
        e->setPlaceholderText(hint);
        form->addRow(label, e);
        return e;
    };
    auto p = plan.device;
    const bool wasStartup = plan.startup;
    auto *ip = field("accessIp", "设备 IP", p.ip, "输入相机的 IPv4 地址");
    auto *name = field("accessName", "设备名称", p.name, "默认使用 IP 地址");
    auto *user = field("accessUser", "登录账号", {}, "支持匿名时可留空");
    auto *password = field("accessPassword", "登录密码", {}, "在本机输入");
    password->setEchoMode(QLineEdit::Password);
    user->setMaxLength(255);
    password->setMaxLength(4096);
    auto *ports = new QHBoxLayout;
    auto box = [](QString id, QString label, bool value) {
        auto *c = new QCheckBox(label);
        c->setChecked(value);
        c->setObjectName(id);
        return c;
    };
    auto *control = box("accessControl", "设备控制", plan.control);
    auto *data = box("accessData", "图像数据", plan.data);
    auto *cp = new QSpinBox, *dp = new QSpinBox;
    cp->setObjectName("accessControlPort");
    dp->setObjectName("accessDataPort");
    for (auto *s : {cp, dp})
        s->setRange(1, 65535);
    cp->setValue(p.control);
    dp->setValue(p.data);
    ports->addWidget(control);
    ports->addWidget(cp, 1);
    ports->addSpacing(10);
    ports->addWidget(data);
    ports->addWidget(dp, 1);
    form->addRow("接入端口", ports);
    auto *video = box("accessVideo", "自动预览", plan.video);
    auto *stream = new QComboBox;
    stream->setObjectName("accessStream");
    stream->addItems({"主码流", "子码流"});
    stream->setCurrentIndex(plan.sub);
    auto *shared = box("accessShared", "同 IP 复用账号", plan.shared);
    auto *choice = new QHBoxLayout;
    choice->addWidget(video);
    choice->addWidget(stream, 1);
    choice->addWidget(shared);
    form->addRow("视频", choice);
    auto *main = field("accessMain", "主码流", p.main, "默认 RTSP 554 /live/1");
    auto *sub = field("accessSub", "子码流", p.sub, "默认 RTSP 554 /live/2");
    auto *retry = box("accessRetry", "断线重连", plan.retry);
    auto *save = box("accessSave", "保存设备", true);
    auto *boot = box("accessStartup", "启动时自动接入", plan.startup);
    auto *autoRow = new QHBoxLayout;
    autoRow->addWidget(retry);
    autoRow->addWidget(save);
    autoRow->addWidget(boot);
    form->addRow("连接选项", autoRow);
    auto *remember = box("accessKeychain", "将本台设备的登录信息保存在 Mac 钥匙串", false);
    form->addRow("", remember);
    auto refresh = [&] {
        cp->setEnabled(control->isChecked());
        dp->setEnabled(data->isChecked());
        stream->setEnabled(video->isChecked());
        shared->setEnabled(video->isChecked());
        main->setEnabled(video->isChecked());
        sub->setEnabled(video->isChecked());
        boot->setEnabled(save->isChecked());
        if (!save->isChecked())
            boot->setChecked(false);
#ifdef Q_OS_MACOS
        remember->setVisible(!test && boot->isChecked() && !user->text().isEmpty());
#else
        remember->hide();
        boot->setToolTip("当前平台仅支持无需账号的设备在启动时自动接入");
        if (!user->text().isEmpty()) {
            boot->setChecked(false);
            boot->setEnabled(false);
        }
#endif
    };
    for (auto *b : {control, data, video, save, boot})
        QObject::connect(b, &QCheckBox::toggled, &dialog, refresh);
    QObject::connect(user, &QLineEdit::textChanged, &dialog, refresh);
    QObject::connect(ip, &QLineEdit::textEdited, &dialog, [&] {
        user->clear();
        password->clear();
        remember->setChecked(false);
        main->clear();
        sub->clear();
    });
    auto *info = new QLabel("控制连接就绪后联接数据口。未填写码流地址时使用原程序的默认路径。");
    info->setWordWrap(true);
    info->setTextFormat(Qt::PlainText);
    info->setMinimumHeight(38);
    body->addWidget(info);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *ok = buttons->addButton("一键接入", QDialogButtonBox::AcceptRole);
    buttons->button(QDialogButtonBox::Cancel)->setText("取消");
    ok->setDefault(true);
    ok->setProperty("primary", true);
    ok->setObjectName("accessConnect");
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(ok, &QPushButton::clicked, &dialog, [&] {
        auto fail = [&](const QString &why) {
            info->setStyleSheet("color:#ffcc87");
            info->setText(why);
        };
        Access a;
        a.device = p;
        a.device.ip = CameraWire::canonical(ip->text());
        a.device.control = cp->value();
        a.device.data = dp->value();
        a.device.main = main->text().trimmed();
        a.device.sub = sub->text().trimmed();
        a.device.name = name->text().trimmed();
        if (a.device.name.isEmpty())
            a.device.name = a.device.ip;
        if (a.device.kind.isEmpty())
            a.device.kind = "IPC";
        a.control = control->isChecked();
        a.data = data->isChecked();
        a.video = video->isChecked();
        a.shared = shared->isChecked();
        a.sub = stream->currentIndex() == 1;
        a.retry = retry->isChecked();
        a.user = user->text();
        a.secret = password->text();
        a.saved = save->isChecked();
        a.startup = boot->isChecked();
        if (a.device.ip.isEmpty())
            return fail("请填写单台设备的 IPv4 地址");
        if (!a.control && !a.video && !a.data)
            return fail("至少选择一项接入服务");
        if (a.control && a.data && a.device.data == a.device.control)
            return fail("控制与数据端口不能相同");
        if (auto error = a.device.validate(); !error.isEmpty())
            return fail(error);
        if (a.user.isEmpty() != a.secret.isEmpty())
            return fail("账号和密码需要同时填写或同时留空");
        if (!a.user.isEmpty() && a.control &&
            CameraWire::loginPayload(a.device.ip, a.user, a.secret).isEmpty())
            return fail("设备控制账号和密码须符合 Latin-1 格式");
        if (a.video && QUrl(a.url()).host() != a.device.ip)
            return fail("自动接入时所选码流必须与设备 IP 相同");
        if (a.startup && !a.user.isEmpty() && (test || !remember->isVisible() || !remember->isChecked()))
            return fail("需要登录时，请授权保存至钥匙串或取消启动时自动接入");
        if (a.saved) {
            if (!a.device.id) {
                for (auto &other : store.profiles())
                    if (other.name == a.device.name)
                        return fail("同名设备已存在，请在设备列表中编辑该设备");
            }
            if (!store.save(a.device))
                return fail(store.error);
            for (auto &item : store.profiles())
                if (item.name == a.device.name)
                    a.device.id = item.id;
            if (!a.device.id)
                return fail("档案未能保存");
            QSettings cfg;
            if (wasStartup && !a.startup)
                forgetStartup();
            const auto key = prefix(a.device.id);
            cfg.setValue(key + "retry", a.retry);
            cfg.setValue(key + "control", a.control);
            cfg.setValue(key + "data", a.data);
            cfg.setValue(key + "video", a.video);
            cfg.setValue(key + "sub", a.sub);
            cfg.setValue(key + "shared", a.shared);
            cfg.setValue(key + "auth", !a.user.isEmpty());
            if (a.startup) {
                if (!a.user.isEmpty() && !credential(Action::Store, a.identity(), a.user, a.secret)) {
                    if (wasStartup)
                        forgetStartup();
                    a.startup = false;
                    QMessageBox::warning(&dialog, "启动接入", "钥匙串保存失败。仅连接本次会话。");
                } else {
                    if (a.user.isEmpty() || cfg.value("access/start").toString() != a.identity())
                        forgetStartup();
                    cfg.setValue("access/start", a.identity());
                    cfg.setValue("access/startId", a.device.id);
                    cfg.setValue("access/keychain", !a.user.isEmpty());
                }
            }
        }
        plan = a;
        dialog.accept();
    });
    refresh();
    if (!p.ip.isEmpty())
        user->setFocus();
    return dialog.exec() == QDialog::Accepted;
}

QUrl discovery::address(const QByteArray &packet, const QString &sender, const QString &id) {
    if (packet.size() > 65535 || CameraWire::canonical(sender) != sender || id.isEmpty())
        return {};
    QXmlStreamReader xml(packet);
    QString relates;
    bool match = false;
    QUrl service;
    while (!xml.atEnd()) {
        const auto type = xml.readNext();
        if (type == QXmlStreamReader::DTD || type == QXmlStreamReader::EntityReference)
            return {};
        if (!xml.isStartElement())
            continue;
        const auto name = xml.name().toString();
        if (name == "RelatesTo")
            relates = xml.readElementText().trimmed();
        if (name == "ProbeMatch")
            match = true;
        if (name == "XAddrs" && match) {
            for (const auto &s : xml.readElementText().simplified().split(' ', Qt::SkipEmptyParts)) {
                QUrl endpoint(s, QUrl::StrictMode);
                if (!endpoint.isValid() || endpoint.host() != sender || !endpoint.userInfo().isEmpty() ||
                    endpoint.hasFragment() || endpoint.hasQuery() || endpoint.port(1) < 1 ||
                    (endpoint.scheme() != "http" && endpoint.scheme() != "https"))
                    continue;
                if (service.isEmpty())
                    service = endpoint;
            }
        }
    }
    return !xml.hasError() && relates == id && match ? service : QUrl{};
}

// Two WS-Discovery service types and two with an explicit ReplyTo match the four original probes.
static QByteArray probeMessage(const QString &id, int variant) {
    const bool reply = variant >= 2;
    const QString type =
        QStringList{"dn:NetworkVideoTransmitter", "tds:Device", "tds:Device", "dn:NetworkVideoDisplay"}.at(
            variant);
    const QString anonymous = reply ? "<a:ReplyTo><a:Address>http://schemas.xmlsoap.org/ws/2004/08/"
                                      "addressing/role/anonymous</a:Address></a:ReplyTo>"
                                    : "";
    return QString(R"(<s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope"
        xmlns:a="http://schemas.xmlsoap.org/ws/2004/08/addressing" xmlns:d="http://schemas.xmlsoap.org/ws/2005/04/discovery"
        xmlns:tds="http://www.onvif.org/ver10/device/wsdl" xmlns:dn="http://www.onvif.org/ver10/network/wsdl">
        <s:Header><a:MessageID>%1</a:MessageID>%2<a:To s:mustUnderstand="1">urn:schemas-xmlsoap-org:ws:2005:04:discovery</a:To>
        <a:Action s:mustUnderstand="1">http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</a:Action></s:Header>
        <s:Body><d:Probe><d:Types>%3</d:Types>%4</d:Probe></s:Body></s:Envelope>)")
        .arg(id, anonymous, type, reply ? "" : "<d:Scopes/>")
        .toUtf8();
}

static QList<QUrl> findEndpoints(QWidget *parent, bool multiple, quint16 fixturePort = 0) {
    QDialog dialog(parent);
    dialog.setObjectName("discoveryDialog");
    dialog.setWindowTitle("搜索设备 · ONVIF");
    dialog.resize(695, 450);
    QVBoxLayout layout(&dialog);
    auto *settings = new QWidget;
    layout.addWidget(settings);
    auto *head = new QGridLayout(settings);
    head->setContentsMargins(0, 0, 0, 0);
    QDialogButtonBox buttons(QDialogButtonBox::Cancel);
    QComboBox adapters;
    adapters.setObjectName("searchLocalIP");
    if (fixturePort)
        adapters.addItem("模拟网卡 · 127.0.0.1", "127.0.0.1");
    else
        for (auto nic : QNetworkInterface::allInterfaces()) {
            if (!(nic.flags() & QNetworkInterface::IsRunning) ||
                (nic.flags() & QNetworkInterface::IsLoopBack))
                continue;
            for (auto entry : nic.addressEntries()) {
                if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
                    continue;
                const QString ip = entry.ip().toString();
                adapters.addItem(nic.humanReadableName() + "  ·  " + ip, ip);
                adapters.setItemData(adapters.count() - 1, nic.index(), Qt::UserRole + 1);
            }
        }
    QSettings prefs;
    const int saved = adapters.findData(prefs.value("discovery/local"));
    if (saved >= 0)
        adapters.setCurrentIndex(saved);
    QLineEdit target(prefs.value("discovery/address").toString());
    target.setPlaceholderText("输入单台设备的 IPv4");
    target.setObjectName("searchDeviceIP");
    QComboBox filter;
    filter.setEditable(true);
    filter.setObjectName("searchFilter");
    filter.addItems({"none", ":80", ":8000", ":2000", ".1."});
    filter.setCurrentText(prefs.value("discovery/filter", "none").toString());
    filter.setToolTip("none 不过滤。按原版约定，:80 仅匹配不带端口号的地址。其余按地址片段筛选。");
    QSpinBox interval;
    interval.setObjectName("searchInterval");
    interval.setRange(100, 3000);
    interval.setSuffix(" 毫秒");
    interval.setValue(prefs.value("discovery/interval", 500).toInt());
    QCheckBox clean("搜索前清空");
    clean.setObjectName("searchClear");
    clean.setChecked(prefs.value("discovery/clear", true).toBool());
    QPushButton scan("搜索全部"), one("搜索单个"), cancel("停止搜索");
    scan.setObjectName("searchAll");
    one.setObjectName("searchOne");
    cancel.setObjectName("searchStop");
    scan.setAutoDefault(false);
    one.setAutoDefault(false);
    cancel.setAutoDefault(false);
    head->addWidget(new QLabel("本地网卡"), 0, 0);
    head->addWidget(&adapters, 0, 1, 1, 3);
    head->addWidget(&scan, 0, 4);
    head->addWidget(new QLabel("设备地址"), 1, 0);
    head->addWidget(&target, 1, 1, 1, 3);
    head->addWidget(&one, 1, 4);
    head->addWidget(new QLabel("地址过滤"), 2, 0);
    head->addWidget(&filter, 2, 1);
    head->addWidget(new QLabel("发送间隔"), 2, 2);
    head->addWidget(&interval, 2, 3);
    head->addWidget(&clean, 2, 4);
    settings->setEnabled(adapters.count() > 0);
    QTableWidget matches(0, 2);
    matches.setObjectName("searchResults");
    matches.setHorizontalHeaderLabels({"设备 IP", "ONVIF 服务"});
    matches.horizontalHeader()->setStretchLastSection(true);
    matches.setColumnWidth(0, 150);
    matches.setSelectionBehavior(QAbstractItemView::SelectRows);
    matches.setSelectionMode(multiple ? QAbstractItemView::ExtendedSelection
                                      : QAbstractItemView::SingleSelection);
    matches.setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout.addWidget(&matches);
    QLabel note(adapters.count()
                    ? "搜索单个仅联系所填地址。搜索全部会在选定网卡发送四次发现请求，不发送账号。"
                    : "没有可用网卡，请返回手动输入 IP。");
    note.setWordWrap(true);
    note.setObjectName("searchStatus");
    layout.addWidget(&note);
    buttons.button(QDialogButtonBox::Cancel)->setText("取消");
    buttons.button(QDialogButtonBox::Cancel)->setObjectName("searchCancel");
    buttons.addButton(&cancel, QDialogButtonBox::ActionRole);
    cancel.setEnabled(false);
    auto *pick = buttons.addButton(multiple ? "添加选中" : "选择设备", QDialogButtonBox::AcceptRole);
    pick->setObjectName("searchPick");
    if (multiple) {
        auto *all = buttons.addButton("全选", QDialogButtonBox::ActionRole);
        all->setObjectName("searchSelectAll");
        QObject::connect(all, &QPushButton::clicked, &matches, &QTableWidget::selectAll);
    }
    pick->setEnabled(false);
    layout.addWidget(&buttons);
    QUdpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    QTimer timer, period;
    timer.setSingleShot(true);
    QSet<QString> ids, ips;
    QHostAddress destination;
    int sent = 0;
    bool single = false;
    auto finish = [&](const QString &why) {
        period.stop();
        timer.stop();
        socket.close();
        ids.clear();
        settings->setEnabled(adapters.count() > 0);
        cancel.setEnabled(false);
        note.setText(why.isEmpty()
                         ? (ips.isEmpty() ? "没有收到匹配的设备应答。可修改过滤条件或网卡。"
                                          : QString("列表中共 %1 台设备，选择后核对地址。").arg(ips.size()))
                         : why);
    };
    auto send = [&] {
        if (sent >= 4 || !timer.isActive())
            return;
        const QString id = "uuid:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto data = probeMessage(id, sent);
        ids.insert(id);
        if (socket.writeDatagram(data, destination, fixturePort ? fixturePort : 3702) != data.size()) {
            finish("发送失败，请检查网卡和本地网络权限。");
            return;
        }
        ++sent;
        if (sent == 4)
            period.stop();
        note.setText(single ? "等待指定设备应答…" : QString("已发送 %1 / 4 次发现请求，等待应答…").arg(sent));
    };
    auto start = [&](bool justOne) {
        const QString ip = target.text().trimmed();
        if (justOne &&
            (ip.isEmpty() || CameraWire::canonical(ip) != ip || (fixturePort && ip != "127.0.0.1"))) {
            note.setText("请输入单台设备的有效 IPv4 地址。");
            target.setFocus();
            return;
        }
        if (timer.isActive())
            return;
        const QHostAddress local(adapters.currentData().toString());
        if (local.isNull() || !socket.bind(local, 0)) {
            finish("无法使用该网络，请检查本地网络权限。");
            return;
        }
        if (!fixturePort && !justOne) {
            const auto nic =
                QNetworkInterface::interfaceFromIndex(adapters.currentData(Qt::UserRole + 1).toInt());
            if (!nic.isValid() || !(nic.flags() & QNetworkInterface::CanMulticast)) {
                finish("该网卡不支持组播，请选择其他网卡或搜索单个。");
                return;
            }
            socket.setMulticastInterface(nic);
            socket.setSocketOption(QAbstractSocket::MulticastTtlOption, 1);
        }
        if (!fixturePort) {
            prefs.setValue("discovery/local", local.toString());
            if (justOne)
                prefs.setValue("discovery/address", ip);
            prefs.setValue("discovery/filter", filter.currentText().trimmed());
            prefs.setValue("discovery/interval", interval.value());
            prefs.setValue("discovery/clear", clean.isChecked());
        }
        single = justOne;
        sent = 0;
        if (single || clean.isChecked()) {
            matches.setRowCount(0);
            ips.clear();
            pick->setEnabled(false);
        }
        destination = fixturePort ? QHostAddress(QHostAddress::LocalHost)
                                  : QHostAddress(single ? ip : "239.255.255.250");
        settings->setEnabled(false);
        cancel.setEnabled(true);
        timer.start(single ? 1000 : qMax(2000, interval.value() * 4 + 500));
        if (!single)
            period.start(interval.value());
        send();
    };
    QObject::connect(&one, &QPushButton::clicked, &dialog, [&] { start(true); });
    QObject::connect(&target, &QLineEdit::returnPressed, &dialog, [&] { start(true); });
    QObject::connect(&scan, &QPushButton::clicked, &dialog, [&] { start(false); });
    QObject::connect(&timer, &QTimer::timeout, &dialog, [&] { finish({}); });
    QObject::connect(&period, &QTimer::timeout, &dialog, send);
    QObject::connect(&cancel, &QPushButton::clicked, &dialog, [&] { finish("已停止搜索，保留本次结果。"); });
    QObject::connect(&matches, &QTableWidget::itemSelectionChanged, &dialog,
                     [&] { pick->setEnabled(!matches.selectedItems().isEmpty()); });
    QObject::connect(&socket, &QUdpSocket::readyRead, &dialog, [&] {
        while (socket.hasPendingDatagrams()) {
            const auto datagram = socket.receiveDatagram(65535);
            const auto ip = datagram.senderAddress().toString();
            if (!timer.isActive() || (single && datagram.senderAddress() != destination) ||
                ips.contains(ip) || ips.size() >= 256)
                continue;
            QUrl url;
            for (const auto &id : std::as_const(ids)) {
                url = discovery::address(datagram.data(), ip, id);
                if (!url.isEmpty())
                    break;
            }
            const auto mask = filter.currentText().trimmed();
            if (url.isEmpty() ||
                (mask == ":80" ? url.port() != -1
                               : !mask.isEmpty() && mask != "none" && !url.toString().contains(mask)))
                continue;
            ips.insert(ip);
            int row = matches.rowCount();
            matches.insertRow(row);
            matches.setItem(row, 0, new QTableWidgetItem(ip));
            matches.setItem(row, 1, new QTableWidgetItem(url.toString(QUrl::FullyEncoded)));
            if (!row)
                matches.setCurrentCell(0, 0);
        }
    });
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&matches, &QTableWidget::cellDoubleClicked, &dialog, &QDialog::accept);
    QList<QUrl> result;
    if (dialog.exec() == QDialog::Accepted) {
        for (int row = 0; row < matches.rowCount(); ++row)
            if (matches.item(row, 0)->isSelected())
                result << QUrl(matches.item(row, 1)->text());
    }
    return result;
}
QList<QUrl> discovery::simulate(QWidget *parent, bool multiple, quint16 port) {
    return port ? findEndpoints(parent, multiple, port) : QList<QUrl>{};
}

QUrl discovery::choose(QWidget *parent) {
    return findEndpoints(parent, false).value(0);
}
QList<QUrl> discovery::chooseSeveral(QWidget *parent) {
    return findEndpoints(parent, true);
}
