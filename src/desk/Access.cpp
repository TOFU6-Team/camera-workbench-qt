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

static QList<QUrl> findEndpoints(QWidget *parent, bool multiple) {
    using discovery::address;
    QDialog dialog(parent);
    dialog.setObjectName("discoveryDialog");
    dialog.setWindowTitle("搜索设备 · ONVIF");
    dialog.resize(560, 388);
    QVBoxLayout layout(&dialog);
    QHBoxLayout head;
    QComboBox adapters;
    for (auto nic : QNetworkInterface::allInterfaces()) {
        if (!(nic.flags() & QNetworkInterface::IsRunning) ||
            !(nic.flags() & QNetworkInterface::CanMulticast) || (nic.flags() & QNetworkInterface::IsLoopBack))
            continue;
        for (auto item : nic.addressEntries())
            if (item.ip().protocol() == QAbstractSocket::IPv4Protocol)
                adapters.addItem(nic.humanReadableName() + "  ·  " + item.ip().toString(),
                                 item.ip().toString());
    }
    QPushButton scan("开始搜索");
    scan.setEnabled(adapters.count() > 0);
    head.addWidget(&adapters, 1);
    head.addWidget(&scan);
    layout.addLayout(&head);
    QTableWidget matches(0, 2);
    matches.setHorizontalHeaderLabels({"设备 IP", "ONVIF 服务"});
    matches.horizontalHeader()->setStretchLastSection(true);
    matches.setColumnWidth(0, 150);
    matches.setSelectionBehavior(QAbstractItemView::SelectRows);
    matches.setSelectionMode(multiple ? QAbstractItemView::ExtendedSelection
                                      : QAbstractItemView::SingleSelection);
    matches.setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout.addWidget(&matches);
    QLabel note(adapters.count() ? "请选择有权使用的本地网络。只发送一次 ONVIF 发现请求，不附带账号。"
                                 : "没有支持组播的网络接口，可返回手动输入 IP。");
    note.setWordWrap(true);
    layout.addWidget(&note);
    QDialogButtonBox buttons(QDialogButtonBox::Cancel);
    buttons.button(QDialogButtonBox::Cancel)->setText("取消");
    auto *pick = buttons.addButton(multiple ? "添加选中" : "选择设备", QDialogButtonBox::AcceptRole);
    if (multiple) {
        auto *all = buttons.addButton("全选", QDialogButtonBox::ActionRole);
        QObject::connect(all, &QPushButton::clicked, &matches, &QTableWidget::selectAll);
    }
    pick->setEnabled(false);
    layout.addWidget(&buttons);
    QUdpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    QTimer timer;
    timer.setSingleShot(true);
    QString key;
    QSet<QString> ips;
    QObject::connect(&scan, &QPushButton::clicked, &dialog, [&] {
        matches.setRowCount(0);
        ips.clear();
        pick->setEnabled(false);
        auto local = QHostAddress(adapters.currentData().toString());
        if (local.isNull() || !socket.bind(local, 0)) {
            note.setText("无法使用该网络，请检查本地网络权限");
            return;
        }
        socket.setSocketOption(QAbstractSocket::MulticastTtlOption, 1);
        key = "urn:uuid:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QByteArray probe = QString(R"(<s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope"
            xmlns:a="http://schemas.xmlsoap.org/ws/2004/08/addressing" xmlns:d="http://schemas.xmlsoap.org/ws/2005/04/discovery"
            xmlns:dn="http://www.onvif.org/ver10/network/wsdl"><s:Header>
            <a:MessageID>%1</a:MessageID><a:To>urn:schemas-xmlsoap-org:ws:2005:04:discovery</a:To>
            <a:Action>http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</a:Action></s:Header>
            <s:Body><d:Probe><d:Types>dn:NetworkVideoTransmitter</d:Types></d:Probe></s:Body></s:Envelope>)")
                                     .arg(key)
                                     .toUtf8();
        if (socket.writeDatagram(probe, QHostAddress("239.255.255.250"), 3702) != probe.size()) {
            note.setText("发现请求发送失败，请检查网卡或本地网络权限");
            socket.close();
            return;
        }
        note.setText("正在等待本地 ONVIF 设备应答…");
        scan.setEnabled(false);
        adapters.setEnabled(false);
        timer.start(3500);
    });
    QObject::connect(&timer, &QTimer::timeout, &dialog, [&] {
        socket.close();
        scan.setEnabled(true);
        adapters.setEnabled(true);
        note.setText(ips.isEmpty() ? "没有收到匹配的设备应答。可手动填写 IP 或切换网卡。"
                                   : QString("已发现 %1 台设备，选择设备后核对地址。").arg(ips.size()));
    });
    QObject::connect(&socket, &QUdpSocket::readyRead, &dialog, [&] {
        while (socket.hasPendingDatagrams()) {
            auto datagram = socket.receiveDatagram(65535);
            QString ip = datagram.senderAddress().toString();
            if (!timer.isActive() || ips.contains(ip) || ips.size() >= 256)
                continue;
            auto url = address(datagram.data(), ip, key);
            if (url.isEmpty())
                continue;
            ips.insert(ip);
            int row = matches.rowCount();
            matches.insertRow(row);
            matches.setItem(row, 0, new QTableWidgetItem(ip));
            matches.setItem(row, 1, new QTableWidgetItem(url.toString(QUrl::FullyEncoded)));
            if (!row)
                matches.setCurrentCell(0, 0);
            pick->setEnabled(true);
        }
    });
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&matches, &QTableWidget::cellDoubleClicked, &dialog, &QDialog::accept);
    QList<QUrl> answer;
    if (dialog.exec() == QDialog::Accepted) {
        for (int i = 0; i < matches.rowCount(); ++i)
            if (matches.item(i, 0)->isSelected())
                answer << QUrl(matches.item(i, 1)->text());
    }
    return answer;
}
QUrl discovery::choose(QWidget *parent) {
    return findEndpoints(parent, false).value(0);
}
QList<QUrl> discovery::chooseSeveral(QWidget *parent) {
    return findEndpoints(parent, true);
}
