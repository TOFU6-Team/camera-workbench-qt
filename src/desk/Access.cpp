#include "simulation/Isolation.h"
#include "Access.h"
#include "ConsoleStyle.h"
#include "onvif/ModelProbe.h"
#include "Language.h"
#include "device/DeviceWire.h"
#include <QtWidgets>
#include <QtNetwork>
#include "CredentialStore.h"

QString discovery::templateStream(const QString &ip, bool sub) {
    return QString("rtsp://%1:554/live/%2").arg(ip).arg(sub ? 2 : 1);
}

namespace {
QString pathFor(const Profile &p, bool sub) {
    const QString address = sub ? p.sub : p.main;
    if (!address.isEmpty())
        return address;
    return discovery::templateStream(p.ip, sub);
}

using vault::Action;
bool credential(Action mode, const QString &identity, QString &account, QString &secret) {
    return vault::access(mode, identity, account, secret);
}

// Preserve both legacy SQLite settings and the existing local credential names.
// A server profile ID is unique only inside that database.
QString scope(const Store &store) {
    if (!store.remote())
        return {};
    const auto &db = store.db;
    const QJsonArray source{db.driverName(), db.hostName().toLower(), db.port(), db.databaseName()};
    return "workspace-" +
           QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(source).toJson(QJsonDocument::Compact),
                                                        QCryptographicHash::Sha256)
                                   .toHex()) +
           "/";
}

QString settingsRoot(const QString &workspace) {
    return "access/" + workspace;
}

QString prefix(const QString &workspace, int id) {
    return settingsRoot(workspace) + "profile-" + QString::number(id) + "/";
}
} // namespace

QString Access::url() const {
    return pathFor(device, sub);
}
QString Access::identity() const {
    auto fields = QJsonArray{device.id, device.ip, device.control, device.data, device.main, device.sub,
                             shared,    sub,       control,        data,        video};
    if (!workspace.isEmpty())
        fields.append(workspace);
    return QCryptographicHash::hash(QJsonDocument(fields).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256)
        .toHex();
}
bool Access::needsLogin() const {
    return device.id && QSettings().value(prefix(workspace, device.id) + "auth").toBool();
}
Access Access::from(const Store &store, const Profile &p) {
    Access a;
    a.workspace = scope(store);
    a.device = p;
    if (p.kind == "NVR")
        a.control = a.data = false;
    if (!p.id)
        return a;
    QSettings cfg;
    const QString key = prefix(a.workspace, p.id);
    a.retry = cfg.value(key + "retry", true).toBool();
    a.control = cfg.value(key + "control", a.control).toBool();
    a.video = cfg.value(key + "video", true).toBool();
    a.data = cfg.value(key + "data", a.data).toBool();
    a.shared = cfg.value(key + "shared", true).toBool();
    a.sub = cfg.value(key + "sub", false).toBool();
    a.saved = true;
    a.startup = cfg.value(settingsRoot(a.workspace) + "start").toString() == a.identity();
    return a;
}
bool Access::hasStartup(const Store &store, int id) {
    const auto root = settingsRoot(scope(store));
    QSettings cfg;
    return id ? cfg.value(root + "startId").toInt() == id : !cfg.value(root + "start").toString().isEmpty();
}
void Access::forgetProfile(const Store &store, const Profile &p) {
    if (!p.id)
        return;
    QSettings cfg;
    if (from(store, p).startup || hasStartup(store, p.id))
        forgetStartup(store);
    cfg.remove(prefix(scope(store), p.id).chopped(1));
}
bool Access::forgetStartup(const Store &store) {
    const auto root = settingsRoot(scope(store));
    bool removed = true;
    QSettings cfg;
    const auto key = cfg.value(root + "start").toString();
    cfg.remove(root + "start");
    cfg.remove(root + "startId");
    if (!key.isEmpty() && cfg.value(root + "keychain").toBool()) {
        QString user, secret;
        removed = credential(Action::Remove, key, user, secret);
    }
    cfg.remove(root + "keychain");
    return removed;
}
bool Access::restore(Store &store, Access &a) {
    const auto root = settingsRoot(scope(store));
    if (store.permissions != 127)
        return false;
    const auto key = QSettings().value(root + "start").toString();
    if (key.isEmpty())
        return false;
    for (auto &p : store.profiles()) {
        auto candidate = from(store, p);
        if (!p.enabled || candidate.identity() != key || !p.validate().isEmpty())
            continue;
        a = candidate;
        if (a.needsLogin()) {
            if (!QSettings().value(root + "keychain").toBool() ||
                !credential(Action::Read, key, a.user, a.secret))
                return false;
        }
        return true;
    }
    return false;
}

bool Access::edit(QWidget *parent, Store &store, Access &plan, bool test) {
    const auto workspace = scope(store);
    const auto root = settingsRoot(workspace);
    if (plan.device.id && plan.workspace != workspace)
        return false;
    QDialog dialog(parent);
    dialog.setWindowTitle("设备接入");
    dialog.setObjectName("accessDialog");
    dialog.setMinimumWidth(474);
    auto *body = new QVBoxLayout(&dialog);
    body->setContentsMargins(20, 18, 20, 15);
    body->setSpacing(12);
    auto *fields = new QWidget;
    auto *form = new QFormLayout(fields);
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(9);
    body->addWidget(fields);
    auto field = [&](QString name, QString label, QString value, QString hint) {
        auto *e = new QLineEdit(value);
        e->setObjectName(name);
        e->setPlaceholderText(hint);
        form->addRow(label, e);
        return e;
    };
    auto p = plan.device;
    const bool admin = store.permissions == 127;
    const bool wasStartup = plan.startup;
    const auto operatorName = store.operatorName;
    const bool canSave = admin || ((store.permissions & 16) && !wasStartup);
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
    auto *save = box("accessSave", "保存设备", canSave);
    save->setEnabled(canSave);
    auto *boot = box("accessStartup", "启动时自动接入", admin && plan.startup);
    if (!admin)
        boot->setToolTip("启动自动接入仅限完整权限管理员");
    auto *autoRow = new QHBoxLayout;
    autoRow->addWidget(retry);
    autoRow->addWidget(save);
    autoRow->addWidget(boot);
    form->addRow("连接选项", autoRow);
    auto *remember = box("accessKeychain", "将本台设备的登录信息保存在系统凭据库", false);
    form->addRow("", remember);
    auto refresh = [&] {
        cp->setEnabled(control->isChecked());
        dp->setEnabled(data->isChecked());
        stream->setEnabled(video->isChecked());
        shared->setEnabled(video->isChecked());
        main->setEnabled(video->isChecked());
        sub->setEnabled(video->isChecked());
        boot->setEnabled(admin && save->isChecked());
        if (!save->isChecked())
            boot->setChecked(false);
        if (!admin) {
            remember->hide();
        } else if (vault::supported()) {
            remember->setVisible(!test && boot->isChecked() && !user->text().isEmpty());
        } else {
            remember->hide();
            boot->setToolTip("当前构建仅支持无需账号的设备在启动时自动接入");
            if (!user->text().isEmpty()) {
                boot->setChecked(false);
                boot->setEnabled(false);
            }
        }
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
        a.workspace = workspace;
        a.device = p;
        a.device.ip = CameraWire::canonical(ip->text());
        if (a.device.ip != p.ip)
            a.device.onvifEndpoint.clear();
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
        if (store.operatorName != operatorName || (a.startup && (!admin || store.permissions != 127)) ||
            (a.saved && (!canSave || !(store.permissions & 16) ||
                         (store.permissions != 127 && (wasStartup || (p.id && hasStartup(store, p.id)))))))
            return fail("当前操作员无权保存此接入设置。请取消并重新打开。");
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
            return fail("需要登录时，请授权保存至系统凭据库或取消启动时自动接入");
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
                forgetStartup(store);
            const auto key = prefix(workspace, a.device.id);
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
                        forgetStartup(store);
                    a.startup = false;
                    QMessageBox::warning(&dialog, "启动接入", "系统凭据库保存失败。仅连接本次会话。");
                } else {
                    if (a.user.isEmpty() || cfg.value(root + "start").toString() != a.identity())
                        forgetStartup(store);
                    cfg.setValue(root + "start", a.identity());
                    cfg.setValue(root + "startId", a.device.id);
                    cfg.setValue(root + "keychain", !a.user.isEmpty());
                }
            }
        }
        plan = a;
        dialog.accept();
    });
    refresh();
    // Keep validation messages and both actions outside the scrollable fields.
    const int available = dialog.screen()->availableGeometry().height() - 56;
    if (dialog.sizeHint().height() + remember->sizeHint().height() + form->verticalSpacing() > available) {
        body->removeWidget(fields);
        auto *area = new QScrollArea;
        area->setFrameShape(QFrame::NoFrame);
        area->setWidgetResizable(true);
        area->setWidget(fields);
        body->insertWidget(0, area, 1);
        dialog.resize(500, available);
    }
    if (!p.ip.isEmpty())
        user->setFocus();
    return dialog.exec() == QDialog::Accepted;
}

namespace {
struct DiscoveryMatch {
    QUrl endpoint;
    QString name;
};

bool originalName(const QString &name) {
    return name.contains("Littro", Qt::CaseInsensitive) || name.contains("LSP", Qt::CaseInsensitive);
}

// A name and service must belong to the same ProbeMatch. Parsing never opens an endpoint.
DiscoveryMatch readMatch(const QByteArray &packet, const QString &sender, const QSet<QString> &ids,
                         const QString &mask = {}, bool originalOnly = false) {
    if (packet.size() > 65535 || sender.isEmpty() || CameraWire::canonical(sender) != sender || ids.isEmpty())
        return {};
    QXmlStreamReader xml(packet);
    QString relates;
    DiscoveryMatch result, candidate;
    bool inside = false;
    while (!xml.atEnd()) {
        const auto type = xml.readNext();
        if (type == QXmlStreamReader::DTD || type == QXmlStreamReader::EntityReference)
            return {};
        if (xml.isEndElement() && xml.name().toString() == "ProbeMatch") {
            if (result.endpoint.isEmpty() && !candidate.endpoint.isEmpty() &&
                (!originalOnly || originalName(candidate.name)))
                result = candidate;
            inside = false;
        }
        if (!xml.isStartElement())
            continue;
        const auto name = xml.name().toString();
        if (name == "RelatesTo") {
            if (!relates.isEmpty() || inside)
                return {};
            relates = xml.readElementText().trimmed();
        } else if (name == "ProbeMatch") {
            if (inside)
                return {};
            candidate = {};
            inside = true;
        } else if (inside && name == "XAddrs") {
            for (const auto &s : xml.readElementText().simplified().split(' ', Qt::SkipEmptyParts)) {
                if (!Profile::validOnvif(sender, s))
                    continue;
                // The original :80 preset scans the raw XAddr from offset 8.
                // A literal colon in the path counts, an escaped %3A does not.
                if (mask == ":80" ? s.indexOf(':', 8) >= 0
                                  : !mask.isEmpty() && mask != "none" && !s.contains(mask))
                    continue;
                candidate.endpoint = QUrl(s, QUrl::StrictMode);
                break;
            }
        } else if (inside && name == "Scopes") {
            for (const auto &scope : xml.readElementText().simplified().split(' ', Qt::SkipEmptyParts)) {
                const QUrl url(scope, QUrl::StrictMode);
                if (url.scheme() != "onvif" || !url.path().startsWith("/name/"))
                    continue;
                candidate.name = url.path().mid(6).simplified().left(128);
                break;
            }
        }
    }
    return !xml.hasError() && !relates.isEmpty() && ids.contains(relates) ? result : DiscoveryMatch{};
}
} // namespace

QUrl discovery::address(const QByteArray &packet, const QString &sender, const QString &id) {
    return readMatch(packet, sender, {id}).endpoint;
}

// The last two service templates include an explicit anonymous ReplyTo.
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
        <s:Header><a:MessageID>%1</a:MessageID>%2<a:To%5>urn:schemas-xmlsoap-org:ws:2005:04:discovery</a:To>
        <a:Action%5>http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</a:Action></s:Header>
        <s:Body><d:Probe><d:Types>%3</d:Types>%4</d:Probe></s:Body></s:Envelope>)")
        .arg(id, anonymous, type, reply ? "" : "<d:Scopes/>", reply ? R"( s:mustUnderstand="1")" : "")
        .toUtf8();
}

namespace {
class InterfacePicker final : public QComboBox {
  public:
    std::function<void()> refresh;
    void showPopup() override {
        if (refresh)
            refresh();
        QComboBox::showPopup();
    }
};
class SearchPane final : public QWidget {
    QVBoxLayout layout{this};
    QDialogButtonBox buttons{QDialogButtonBox::Cancel};
    QWidget *settings = new QWidget;
    QSettings prefs;
    InterfacePicker adapters;
    QComboBox filter, target, interval, clean;
    QCheckBox originalOnly{"仅 Littro / LSP"};
    QPushButton scan{"搜索全部"}, one{"搜索单个"}, cancel{"停止搜索"};
    QTableWidget matches;
    QLabel note, counter;
    QTimer countdown;
    QPushButton *pick = nullptr, *marked = nullptr;
    QUdpSocket socket;
    QTimer timer, period;
    QSet<QString> ids, ips;
    QHostAddress destination;
    int sent = 0;
    bool single = false, checkNew = true;
    const bool inlineMode;
    const quint16 fixturePort;
    discovery::Import add;
    onvif::ModelProbe probe;
    QCheckBox classify{"按型号分组"};
    QPushButton *identify = nullptr, *stream = nullptr;
    QCheckBox advanced{"高级搜索"};
    QList<QWidget *> optional;
    bool ipc() const { return property("deviceKind").toString() == "IPC"; }
    void showCount() {
        if (!inlineMode)
            return;
        if (timer.isActive()) {
            const int left = qMax(1, timer.remainingTime() / 1000);
            counter.setText(ui::text("正在搜索，请稍等 %1 秒…").arg(left));
        } else
            counter.setText(ui::text("共搜索到 %1 个设备").arg(matches.rowCount()));
    }
    void updateColumns() {
        if (!inlineMode)
            return;
        for (auto *widget : optional)
            widget->setVisible(advanced.isChecked());
        matches.setColumnHidden(2, !advanced.isChecked());
        matches.setColumnHidden(3, !advanced.isChecked());
        matches.setColumnHidden(6, !ipc());
        stream->setVisible(ipc());
    }
    void showEvent(QShowEvent *event) override {
        updateColumns();
        QWidget::showEvent(event);
    }
    void showStream(int row, const QString &reported = {}) {
        auto *cell = matches.item(row, 6);
        if (!cell || !ipc())
            return;
        const auto address =
            reported.isEmpty() ? discovery::templateStream(matches.item(row, 1)->text()) : reported;
        const auto label = ui::text(reported.isEmpty() ? "原版模板" : "设备上报");
        cell->setData(Qt::UserRole, reported);
        cell->setText(label + "  " + address);
        cell->setToolTip(cell->text().toHtmlEscaped());
    }
    void reloadInterfaces(bool initial) {
        const auto before =
            initial ? prefs.value("discovery/local").toString() : adapters.currentText().trimmed();
        const auto index = initial ? prefs.value("discovery/interfaceIndex").toInt()
                                   : adapters.currentData(Qt::UserRole + 1).toInt();
        const QSignalBlocker silent(adapters);
        adapters.clear();
        if (fixturePort)
            adapters.addItem("127.0.0.1", "127.0.0.1");
        else
            for (auto nic : QNetworkInterface::allInterfaces()) {
                if (!(nic.flags() & QNetworkInterface::IsRunning) ||
                    (nic.flags() & QNetworkInterface::IsLoopBack))
                    continue;
                for (auto entry : nic.addressEntries()) {
                    if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
                        continue;
                    const QString ip = entry.ip().toString();
                    adapters.addItem(ip, ip);
                    adapters.setItemData(adapters.count() - 1, nic.humanReadableName(), Qt::ToolTipRole);
                    adapters.setItemData(adapters.count() - 1, nic.index(), Qt::UserRole + 1);
                }
            }

        int keep = adapters.findData(before);
        for (int i = 0; i < adapters.count(); ++i)
            if (adapters.itemData(i).toString() == before &&
                adapters.itemData(i, Qt::UserRole + 1).toInt() == index)
                keep = i;
        if (keep >= 0)
            adapters.setCurrentIndex(keep);
        else if (!initial && !before.isEmpty())
            adapters.setEditText(before);
    }
    bool completeRow(int row) const {
        return matches.item(row, 0) && matches.item(row, 2) && matches.item(row, 4) && matches.item(row, 5);
    }
    void modelControls() {
        if (!inlineMode)
            return;
        identify->setEnabled(completeRow(matches.currentRow()) && !timer.isActive() && !probe.busy());
        stream->setEnabled(ipc() && identify->isEnabled());
        cancel.setEnabled(timer.isActive() || probe.busy());
        scan.setEnabled(!probe.busy() && adapters.count());
        one.setEnabled(!probe.busy() && (adapters.count() || target.currentText().trimmed().startsWith(
                                                                 "http", Qt::CaseInsensitive)));
    }
    void stopModels() {
        probe.stop();
        if (!inlineMode)
            return;
        for (int row = 0; row < matches.rowCount(); ++row) {
            auto *state = matches.item(row, 5);
            if (state && state->data(Qt::UserRole + 1).toBool()) {
                state->setData(Qt::UserRole + 1, false);
                state->setText(ui::text("已停止"));
                if (auto *check = matches.item(row, 0))
                    check->setCheckState(Qt::Unchecked);
            }
        }
        modelControls();
    }
    void readModel(bool withStream) {
        if (withStream && !ipc())
            return;
        if (probe.busy() || timer.isActive() || !completeRow(matches.currentRow()))
            return;
        const int row = matches.currentRow();
        const QUrl url(matches.item(row, 2)->text());
        const QPersistentModelIndex selected(matches.model()->index(row, 2));
        if (!Profile::validOnvif(url.host(), url.toString(QUrl::FullyEncoded)) ||
            (fixturePort && !QHostAddress(url.host()).isLoopback()))
            return;
        QDialog dialog(this);
        dialog.setObjectName("searchModelDialog");
        dialog.setMinimumWidth(460);
        dialog.setWindowTitle(ui::text(withStream ? "查询当前设备主码流" : "读取当前设备型号"));
        auto *form = new QFormLayout(&dialog);
        auto *service = new QLabel(url.toString(QUrl::FullyEncoded));
        service->setTextFormat(Qt::PlainText);
        service->setWordWrap(true);
        form->addRow("ONVIF 服务", service);
        auto *user = new QLineEdit, *password = new QLineEdit;
        user->setMaxLength(128);
        password->setMaxLength(256);
        user->setObjectName("searchModelUser");
        password->setObjectName("searchModelPassword");
        password->setEchoMode(QLineEdit::Password);
        form->addRow("账号", user);
        form->addRow("密码", password);
        auto *hint = new QLabel(ui::text(
            withStream
                ? "可匿名查询。账号仅用于本次同一设备的型号、媒体服务、配置和主码流查询。不会播放或保存账号。"
                : "可留空匿名读取。请核对服务地址，账号仅用于此次请求。"));
        hint->setWordWrap(true);
        form->addRow(hint);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setObjectName("searchModelConfirm");
        buttons->button(QDialogButtonBox::Ok)->setText(ui::text(withStream ? "查询主码流" : "读取型号"));
        buttons->button(QDialogButtonBox::Cancel)->setObjectName("searchModelCancel");
        buttons->button(QDialogButtonBox::Cancel)->setText(ui::text("取消"));
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
            if (user->text().trimmed().isEmpty() != password->text().isEmpty()) {
                hint->setText(ui::text("请同时填写账号和密码，或全部留空。"));
                return;
            }
            dialog.accept();
        });
        if (dialog.exec() != QDialog::Accepted || !selected.isValid() || !isVisible() ||
            !completeRow(selected.row()) || matches.currentRow() != selected.row() ||
            QUrl(selected.data().toString()) != url || timer.isActive())
            return;
        const bool started = probe.single(url, user->text().trimmed(), password->text(), withStream);
        password->clear();
        if (!started)
            return;
        auto *state = matches.item(selected.row(), 5);
        state->setData(Qt::UserRole + 1, true);
        state->setData(Qt::UserRole, QString());
        state->setText(ui::text("读取中…"));
        matches.item(selected.row(), 4)->setText({});
        showStream(selected.row());
        modelControls();
    }
    void identified(const onvif::DiscoveryInfo &info) {
        const auto &url = info.device;
        const auto &vendor = info.vendor;
        const auto &model = info.model;
        const auto &issue = info.issue;
        for (int row = 0; row < matches.rowCount(); ++row) {
            if (!completeRow(row) || QUrl(matches.item(row, 2)->text()) != url)
                continue;
            auto *state = matches.item(row, 5);
            state->setData(Qt::UserRole + 1, false);
            state->setData(Qt::UserRole, model);
            state->setText(model.isEmpty() ? issue : model);
            matches.item(row, 4)->setText(vendor);
            const auto kind = discovery::Equipment{vendor, model}.kind();
            const auto page = property("deviceKind").toString();
            if (!kind.isEmpty() && !page.isEmpty() && page != kind) {
                matches.removeRow(row);
                updateMarked();
                note.setText(ui::text("设备 %1 属于另一类别，已从当前列表移除。").arg(url.host()));
            } else if (!issue.isEmpty()) {
                matches.item(row, 0)->setCheckState(Qt::Unchecked);
                note.setText(info.withStream ? ui::text("%1 本次未取得主码流，仍显示原版模板。").arg(issue)
                                             : ui::text("未确认型号的设备已取消勾选，请核对后添加。"));
            } else if (info.withStream) {
                showStream(row, info.stream);
                note.setText(ui::text("已读取第一条视频配置的地址，未播放。请核对主码流后添加。"));
            } else if (!timer.isActive())
                note.setText(ui::text("已读取厂商和型号，请核对后添加。"));
            break;
        }
        modelControls();
    }
    static constexpr int historyLimit = 16;
    QStringList history() const {
        QStringList recent;
        auto stored = prefs.value("discovery/history").toStringList();
        stored.prepend(prefs.value("discovery/address").toString());
        for (const auto &address : std::as_const(stored)) {
            if (!address.isEmpty() && CameraWire::canonical(address) == address && !recent.contains(address))
                recent << address;
            if (recent.size() >= historyLimit)
                break;
        }
        return recent;
    }
    void remember(const QString &ip) {
        auto recent = history();
        recent.removeAll(ip);
        recent.prepend(ip);
        if (recent.size() > historyLimit)
            recent.removeLast();
        if (!fixturePort) {
            // Never retain a service path, which can contain opaque tokens.
            prefs.setValue("discovery/address", ip);
            prefs.setValue("discovery/history", recent);
        }
        const auto input = target.currentText();
        target.clear();
        target.addItems(recent);
        target.setEditText(input);
    }
    void append(const QUrl &url, const QString &name, bool discovered = false) {
        const auto ip = url.host();
        if (ips.contains(ip) || ips.size() >= 256)
            return;
        ips.insert(ip);
        int row = matches.rowCount();
        if (inlineMode) {
            const auto numeric = QHostAddress(ip).toIPv4Address();
            while (row > 0 && matches.item(row - 1, 1) &&
                   QHostAddress(matches.item(row - 1, 1)->text()).toIPv4Address() > numeric)
                --row;
        }
        matches.insertRow(row);
        if (inlineMode) {
            auto *check = new QTableWidgetItem;
            check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            check->setCheckState(checkNew ? Qt::Checked : Qt::Unchecked);
            matches.setItem(row, 0, check);
        }
        const int offset = inlineMode ? 1 : 0;
        matches.setItem(row, offset, new QTableWidgetItem(ip));
        auto *service = new QTableWidgetItem(url.toString(QUrl::FullyEncoded));
        service->setToolTip(service->text());
        matches.setItem(row, offset + 1, service);
        matches.setItem(row, offset + 2, new QTableWidgetItem(name));
        if (inlineMode) {
            matches.setItem(row, 4, new QTableWidgetItem);
            auto *state = new QTableWidgetItem;
            matches.setItem(row, 5, state);
            matches.setItem(row, 6, new QTableWidgetItem);
            showStream(row);
            if (discovered && classify.isChecked() && (!fixturePort || QHostAddress(ip).isLoopback())) {
                state->setData(Qt::UserRole + 1, true);
                state->setText(ui::text("读取中…"));
                probe.enqueue(url);
            }
        }
        if (matches.rowCount() == 1)
            matches.setCurrentCell(0, 0);
        showCount();
        modelControls();
    }
    void resetList() {
        stopModels();
        matches.setRowCount(0);
        ips.clear();
        pick->setEnabled(inlineMode);
        if (marked)
            marked->setEnabled(false);
    }
    void beginSingle() {
        // frmConfigIpcSearch::searchDevice(true) changes SearchClear before
        // clearing. An explicit user selection still owns the saved preference.
        if (inlineMode)
            clean.setCurrentIndex(0);
        resetList();
    }
    void updateMarked() {
        for (int row = 0; row < matches.rowCount(); ++row)
            if (matches.item(row, 0)->checkState() == Qt::Checked) {
                marked->setEnabled(true);
                return;
            }
        marked->setEnabled(false);
    }
    void choose(bool checked) {
        if (probe.busy()) {
            note.setText(ui::text("正在读取设备型号，请等待完成或停止搜索。"));
            return;
        }
        QList<QUrl> selected;
        const QPersistentModelIndex focus(matches.model()->index(matches.currentRow(), 0));
        for (int row = 0; row < matches.rowCount(); ++row) {
            const auto *item = matches.item(row, 0);
            if (inlineMode ? (checked ? item->checkState() == Qt::Checked : row == focus.row())
                           : item->isSelected())
                selected << QUrl(matches.item(row, inlineMode ? 2 : 1)->text());
        }
        if (inlineMode && !checked && selected.isEmpty()) {
            note.setText(ui::text("请先选中要添加的设备！"));
            console::information(this, "提示", "请先选中要添加的设备！");
            return;
        }
        if (!selected.isEmpty() && add(selected) && inlineMode && !checked && focus.isValid() &&
            focus.row() + 1 < matches.rowCount())
            matches.setCurrentCell(focus.row() + 1, 1);
    }
    void hideEvent(QHideEvent *event) override {
        if (timer.isActive() || probe.busy())
            finish("已停止搜索，保留本次结果。");
        QWidget::hideEvent(event);
    }
    void finish(const QString &why) {
        period.stop();
        timer.stop();
        countdown.stop();
        showCount();
        socket.close();
        ids.clear();
        settings->setEnabled(true);
        cancel.setEnabled(false);
        if (!why.isEmpty())
            stopModels();
        modelControls();
        note.setText(why.isEmpty()
                         ? (matches.rowCount() == 0
                                ? "没有收到匹配的设备应答。可修改过滤条件或网卡。"
                                : ui::text("列表中共 %1 台设备，选择后核对地址。").arg(matches.rowCount()))
                         : why);
    }
    void send() {
        if (sent >= 4 || !timer.isActive())
            return;
        const QString id = "uuid:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        // OnvifSearch::search selects SearchDevice2 for the single IPv4 branch.
        const auto data = probeMessage(id, single ? 1 : sent);
        ids.insert(id);
        if (socket.writeDatagram(data, destination, fixturePort ? fixturePort : 3702) != data.size()) {
            finish("发送失败，请检查网卡和本地网络权限。");
            return;
        }
        ++sent;
        if (sent == 4)
            period.stop();
        note.setText(single ? "等待指定设备应答…"
                            : ui::text("已发送 %1 / 4 次发现请求，等待应答…").arg(sent));
    }
    void start(bool justOne) {
        if (isolation::simulated())
            return note.setText(isolation::notice());
        if (timer.isActive() || probe.busy())
            return;
        const QString ip = target.currentText().trimmed();
        if (justOne && ip.startsWith("http", Qt::CaseInsensitive)) {
            const QUrl url(ip, QUrl::StrictMode);
            static const QRegularExpression endpoint(R"(^https?://([0-9.]+)(?::[0-9]+)?(?:/.*)?$)",
                                                     QRegularExpression::CaseInsensitiveOption);
            const auto host = endpoint.match(ip).captured(1);
            if (!Profile::validOnvif(host, ip) || (fixturePort && host != "127.0.0.1")) {
                note.setText("请输入含 IPv4 的 HTTP 或 HTTPS 服务地址，不含账号、密码、参数或片段。");
                return;
            }
            beginSingle();
            remember(host);
            append(url, "手工录入");
            note.setText("已列出服务地址，未联网验证。请核对后选择或添加。");
            return;
        }
        if (justOne &&
            (ip.isEmpty() || CameraWire::canonical(ip) != ip || (fixturePort && ip != "127.0.0.1"))) {
            note.setText("请输入单台设备的有效 IPv4 地址。");
            target.setFocus();
            return;
        }
        const int delay = interval.currentText().toInt();
        if (!justOne && (delay < 100 || delay > 3000)) {
            note.setText("发送间隔须为 100 至 3000 毫秒。");
            interval.setFocus();
            return;
        }
        const auto address = adapters.currentText().trimmed();
        const int selected = adapters.currentData().toString() == address ? adapters.currentIndex()
                                                                          : adapters.findData(address);
        if (selected < 0) {
            note.setText("请选择当前可用的本机 IPv4 地址。");
            adapters.setFocus();
            return;
        }
        adapters.setCurrentIndex(selected);
        const QHostAddress local(adapters.itemData(selected).toString());
        const auto nic =
            QNetworkInterface::interfaceFromIndex(adapters.currentData(Qt::UserRole + 1).toInt());
        if (!fixturePort) {
            bool assigned = false;
            for (const auto &entry : nic.addressEntries())
                if (entry.ip() == local)
                    assigned = true;
            if (!nic.isValid() || !(nic.flags() & QNetworkInterface::IsRunning) || !assigned) {
                note.setText(ui::text("网卡已变更，请展开列表重新选择本机地址。"));
                return;
            }
        }
        if (local.isNull() || (fixturePort && !local.isLoopback()) || !socket.bind(local, 0)) {
            finish("无法使用该网络，请检查本地网络权限。");
            return;
        }
        if (!fixturePort && !justOne) {
            if (!nic.isValid() || !(nic.flags() & QNetworkInterface::CanMulticast)) {
                finish("该网卡不支持组播，请选择其他网卡或搜索单个。");
                return;
            }
            socket.setMulticastInterface(nic);
            socket.setSocketOption(QAbstractSocket::MulticastTtlOption, 1);
        }
        if (!fixturePort) {
            prefs.setValue("discovery/local", local.toString());
            prefs.setValue("discovery/interfaceIndex", nic.index());
            prefs.setValue("discovery/filter", filter.currentText().trimmed());
            prefs.setValue("discovery/original", originalOnly.isChecked());
            if (!justOne) {
                prefs.setValue("discovery/interval", delay);
                if (!inlineMode)
                    prefs.setValue("discovery/clear", clean.currentData().toBool());
            }
        }
        ips.clear();
        for (int i = 0; i < matches.rowCount(); ++i)
            if (auto *cell = matches.item(i, inlineMode ? 1 : 0))
                ips.insert(cell->text());
        single = justOne;
        sent = 0;
        if (single) {
            beginSingle();
            remember(ip);
        } else if (clean.currentData().toBool())
            resetList();
        destination = fixturePort ? QHostAddress(QHostAddress::LocalHost)
                                  : QHostAddress(single ? ip : "239.255.255.250");
        settings->setEnabled(false);
        cancel.setEnabled(true);
        timer.start(single ? 1000 : qMax(2000, delay * 4 + 500));
        if (inlineMode) {
            showCount();
            countdown.start(250);
        }
        modelControls();
        if (!single)
            period.start(delay);
        send();
    }

  public:
    SearchPane(QDialog *dialog, bool multiple, quint16 port, discovery::Import onAdd)
        : matches(0, dialog ? 3 : 7), inlineMode(!dialog), fixturePort(port), add(std::move(onAdd)) {
        layout.setContentsMargins(0, 0, 0, 0);
        layout.setSpacing(4);
        socket.setProxy(QNetworkProxy::NoProxy);
        timer.setSingleShot(true);
        auto *head = new QGridLayout(settings);
        head->setContentsMargins(0, 0, 0, 0);
        adapters.setObjectName("searchLocalIP");
        adapters.setEditable(true);
        adapters.setInsertPolicy(QComboBox::NoInsert);
        adapters.setCompleter(nullptr);
        reloadInterfaces(true);
        adapters.refresh = [this] {
            if (fixturePort)
                return;
            reloadInterfaces(false);
            scan.setEnabled(!probe.busy() && adapters.count());
            one.setEnabled(!probe.busy() && (adapters.count() || target.currentText().trimmed().startsWith(
                                                                     "http", Qt::CaseInsensitive)));
        };
        connect(&adapters, &QComboBox::editTextChanged, this, [this](const QString &ip) {
            if (!fixturePort && adapters.findData(ip) >= 0)
                prefs.setValue("discovery/local", ip);
        });
        target.setObjectName("searchDeviceHistory");
        target.setEditable(true);
        target.setInsertPolicy(QComboBox::NoInsert);
        target.setCompleter(nullptr);
        target.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        target.setMinimumContentsLength(13);
        target.lineEdit()->setPlaceholderText("设备 IPv4 或服务地址");
        target.lineEdit()->setObjectName("searchDeviceIP");
        target.addItems(history());
        auto updateAddressMode = [this] {
            const bool manual = target.currentText().trimmed().startsWith("http", Qt::CaseInsensitive);
            one.setText(ui::text(manual ? "手工录入" : inlineMode ? "单播搜索" : "搜索单个"));
            one.setEnabled(!probe.busy() && (manual || adapters.count() > 0));
        };
        connect(&target, &QComboBox::currentTextChanged, this, updateAddressMode);
        updateAddressMode();
        originalOnly.setObjectName("searchOriginal");
        originalOnly.setChecked(prefs.value("discovery/original", false).toBool());
        originalOnly.setToolTip("仅显示发现应答名称含 Littro 或 LSP 的设备。");
        // setCurrentText alone only edits an editable combo's line edit.
        // Restore its actual selection too so the popup highlights the active preset.
        const auto restore = [](QComboBox &box, const QString &value) {
            box.setCurrentIndex(box.findText(value));
            if (box.currentIndex() < 0)
                box.setEditText(value);
        };
        filter.setEditable(true);
        filter.setInsertPolicy(QComboBox::NoInsert);
        filter.setCompleter(nullptr);
        filter.setObjectName("searchFilter");
        filter.addItems({"none", ":80", ":8000", ":2000", ".1."});
        restore(filter, prefs.value("discovery/filter", "none").toString());
        filter.setToolTip(
            "none 不过滤。:80 排除指定端口或路径含冒号的地址。其余按地址片段匹配，区分大小写。");
        interval.setObjectName("searchInterval");
        interval.setEditable(true);
        interval.setInsertPolicy(QComboBox::NoInsert);
        interval.setCompleter(nullptr);
        interval.setValidator(new QIntValidator(100, 3000, &interval));
        interval.addItems({"100", "500", "1000", "2000", "3000"});
        restore(interval, QString::number(qBound(100, prefs.value("discovery/interval", 500).toInt(), 3000)));
        clean.setObjectName("searchClear");
        clean.addItem("搜索前清空", true);
        clean.addItem("保留已有结果", false);
        clean.setCurrentIndex(prefs.value("discovery/clear", true).toBool() ? 0 : 1);
        clean.setToolTip(inlineMode ? "单播搜索和手工录入会清空列表，并将本页的下一轮搜索切回搜索前清空。"
                                    : "仅影响搜索全部。搜索单个和手工录入会清空上次结果。");
        scan.setObjectName("searchAll");
        one.setObjectName("searchOne");
        cancel.setObjectName("searchStop");
        scan.setAutoDefault(false);
        one.setAutoDefault(false);
        cancel.setAutoDefault(false);
        if (inlineMode) {
            head->setVerticalSpacing(3);
            head->setRowStretch(6, 1);
            matches.setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
            scan.setText("广播搜索");
            // Remember deliberate selections, even if no network request follows.
            // Programmatic changes on entry or when clearing for a single address
            // are not edits by the operator.
            connect(&clean, &QComboBox::activated, this,
                    [this] { prefs.setValue("discovery/clear", clean.currentData().toBool()); });
            connect(&filter, &QComboBox::activated, this,
                    [this] { prefs.setValue("discovery/filter", filter.currentText()); });
            connect(&interval, &QComboBox::activated, this,
                    [this] { prefs.setValue("discovery/interval", interval.currentText().toInt()); });
            advanced.setObjectName("searchAdvanced");
            advanced.setChecked(prefs.value("discovery/advanced", false).toBool());
            head->addWidget(&adapters, 0, 0, 1, 2);
            head->addWidget(&scan, 0, 2);
            head->addWidget(&target, 1, 0, 1, 2);
            head->addWidget(&one, 1, 2);
            auto *filterLabel = new QLabel("地址过滤");
            auto *delayLabel = new QLabel("间隔 (ms)");
            head->addWidget(filterLabel, 2, 0);
            head->addWidget(&filter, 2, 1);
            head->addWidget(&originalOnly, 2, 2);
            head->addWidget(delayLabel, 3, 0);
            head->addWidget(&interval, 3, 1);
            head->addWidget(&clean, 3, 2);
            optional = {&target, &one, filterLabel, &filter, &originalOnly, delayLabel, &interval, &clean};
            connect(&advanced, &QCheckBox::toggled, this, [this](bool on) {
                prefs.setValue("discovery/advanced", on);
                updateColumns();
            });
        } else {
            head->addWidget(new QLabel("本地网卡"), 0, 0);
            head->addWidget(&adapters, 0, 1, 1, 2);
            head->addWidget(&originalOnly, 0, 3);
            head->addWidget(&scan, 0, 4);
            head->addWidget(new QLabel("设备地址"), 1, 0);
            head->addWidget(&target, 1, 1, 1, 3);
            head->addWidget(&one, 1, 4);
            head->addWidget(new QLabel("地址过滤"), 2, 0);
            head->addWidget(&filter, 2, 1);
            head->addWidget(new QLabel("间隔 (ms)"), 2, 2);
            head->addWidget(&interval, 2, 3);
            head->addWidget(&clean, 2, 4);
        }
        scan.setEnabled(adapters.count() > 0);
        matches.setObjectName("searchResults");
        matches.setHorizontalHeaderLabels(inlineMode ? QStringList{"选择", "设备地址", "ONVIF 服务",
                                                                   "发现名称", "厂家", "产品代号", "主码流"}
                                                     : QStringList{"设备 IP", "ONVIF 服务", "发现名称"});
        matches.horizontalHeader()->setStretchLastSection(true);
        matches.setColumnWidth(0, inlineMode ? 60 : 150);
        matches.setColumnWidth(inlineMode ? 2 : 1, 320);
        if (inlineMode) {
            auto *header = matches.horizontalHeader();
            header->moveSection(header->visualIndex(4), 1);
            header->moveSection(header->visualIndex(5), 2);
            header->moveSection(header->visualIndex(6), 4);
            matches.setColumnWidth(6, 295);
            matches.setColumnWidth(1, 128);
            matches.setColumnWidth(2, 210);
            matches.setColumnWidth(4, 104);
            matches.setColumnWidth(5, 143);
            matches.setColumnWidth(0, 52);
        }
        matches.setSelectionBehavior(QAbstractItemView::SelectRows);
        // A single endpoint picker may never silently discard additional targets.
        // Batch discovery retains Ctrl/Shift and Select All in either single-row policy.
        const bool toggleRows = multiple && prefs.value("desktop/tablePolicy").toInt() == 2;
        matches.setSelectionMode(!multiple    ? QAbstractItemView::SingleSelection
                                 : toggleRows ? QAbstractItemView::MultiSelection
                                              : QAbstractItemView::ExtendedSelection);
        if (toggleRows)
            matches.setToolTip("单击选择或取消一行，点“添加选中”后核对设备。");
        matches.setEditTriggers(QAbstractItemView::NoEditTriggers);
        if (inlineMode) {
            auto *body = new QHBoxLayout;
            body->addWidget(&matches, 1);
            body->addWidget(settings);
            layout.addLayout(body, 1);
        } else {
            layout.addWidget(settings);
            layout.addWidget(&matches);
        }
        note.setText(!adapters.count() ? "没有可用网卡。可手工录入 HTTP 或 HTTPS 服务地址。"
                     : inlineMode
                         ? "单播搜索仅联系所填地址。广播搜索会在选定网卡发送四次发现请求，不发送账号。"
                         : "搜索单个仅联系所填地址。搜索全部会在选定网卡发送四次发现请求，不发送账号。");
        note.setWordWrap(true);
        note.setObjectName("searchStatus");
        auto *feedback = new QHBoxLayout;
        feedback->addWidget(&note, 1);
        if (inlineMode) {
            counter.setObjectName("searchCount");
            feedback->addWidget(&counter);
            showCount();
            connect(&countdown, &QTimer::timeout, this, &SearchPane::showCount);
        }
        layout.addLayout(feedback);
        buttons.button(QDialogButtonBox::Cancel)->setText("取消");
        buttons.button(QDialogButtonBox::Cancel)->setObjectName("searchCancel");
        buttons.addButton(&cancel, QDialogButtonBox::ActionRole);
        cancel.setEnabled(false);
        pick = buttons.addButton(multiple ? "添加选中" : "选择设备", QDialogButtonBox::AcceptRole);
        pick->setObjectName("searchPick");
        if (inlineMode) {
            buttons.button(QDialogButtonBox::Cancel)->hide();
            classify.setObjectName("searchClassify");
            classify.setToolTip("搜索时匿名读取应答设备的型号，按 48M-Tofu 前缀区分搜索器和摄像机。");
            head->addWidget(&classify, 4, 0, 1, 2);
            identify = new QPushButton("读取型号");
            identify->setObjectName("searchReadModel");
            identify->setEnabled(false);
            head->addWidget(identify, 4, 2);
            head->addWidget(&advanced, 5, 0, 1, 2);
            stream = new QPushButton("查询主码流");
            stream->setObjectName("searchReadStream");
            stream->setEnabled(false);
            head->addWidget(stream, 5, 2);
            connect(identify, &QPushButton::clicked, this, [this] { readModel(false); });
            connect(stream, &QPushButton::clicked, this, [this] { readModel(true); });
            probe.completed = [this](const onvif::DiscoveryInfo &info) { identified(info); };
            updateColumns();
            pick->setText("添加当前");
            pick->setObjectName("searchAddCurrent");
            auto *mark = buttons.addButton("全选", QDialogButtonBox::ActionRole);
            mark->setObjectName("searchMark");
            auto *clear = buttons.addButton("取消全选", QDialogButtonBox::ActionRole);
            clear->setObjectName("searchUnmark");
            marked = buttons.addButton("添加选中", QDialogButtonBox::ActionRole);
            marked->setObjectName("searchAddChecked");
            marked->setEnabled(false);
            auto markRows = [this](Qt::CheckState state) {
                checkNew = state == Qt::Checked;
                for (int i = 0; i < matches.rowCount(); ++i)
                    matches.item(i, 0)->setCheckState(state);
            };
            connect(mark, &QPushButton::clicked, this, [=] { markRows(Qt::Checked); });
            connect(clear, &QPushButton::clicked, this, [=] { markRows(Qt::Unchecked); });
            connect(&matches, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *cell) {
                if (cell->column() == 0)
                    updateMarked();
            });
            connect(marked, &QPushButton::clicked, this, [this] { choose(true); });
            connect(&matches, &QTableWidget::currentCellChanged, this, [this] { modelControls(); });
        } else if (multiple) {
            auto *all = buttons.addButton("全选", QDialogButtonBox::ActionRole);
            all->setObjectName("searchSelectAll");
            QObject::connect(all, &QPushButton::clicked, &matches, &QTableWidget::selectAll);
        }
        pick->setEnabled(inlineMode);
        layout.addWidget(&buttons);
        QObject::connect(&one, &QPushButton::clicked, this, [this] { start(true); });
        QObject::connect(&scan, &QPushButton::clicked, this, [this] { start(false); });
        QObject::connect(&timer, &QTimer::timeout, this, [this] { finish({}); });
        QObject::connect(&period, &QTimer::timeout, this, [this] { send(); });
        QObject::connect(&cancel, &QPushButton::clicked, this,
                         [this] { finish("已停止搜索，保留本次结果。"); });
        QObject::connect(&matches, &QTableWidget::itemSelectionChanged, this,
                         [this] { pick->setEnabled(inlineMode || !matches.selectedItems().isEmpty()); });
        QObject::connect(&socket, &QUdpSocket::readyRead, this, [this] {
            while (socket.hasPendingDatagrams()) {
                const auto datagram = socket.receiveDatagram(65535);
                const auto ip = datagram.senderAddress().toString();
                if (!timer.isActive() || (single && datagram.senderAddress() != destination) ||
                    ips.contains(ip) || ips.size() >= 256)
                    continue;
                const auto match = readMatch(datagram.data(), ip, ids, filter.currentText().trimmed(),
                                             originalOnly.isChecked());
                if (!match.endpoint.isEmpty())
                    append(match.endpoint, match.name, true);
            }
        });

        connect(matches.model(), &QAbstractItemModel::rowsRemoved, this, [this] {
            showCount();
            if (!matches.rowCount()) {
                if (!timer.isActive())
                    ips.clear();
                pick->setEnabled(inlineMode);
                modelControls();
                if (marked)
                    marked->setEnabled(false);
            }
        });
        connect(&buttons, &QDialogButtonBox::accepted, this, [this] { choose(false); });
        if (dialog)
            connect(&buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        connect(&matches, &QTableWidget::cellDoubleClicked, this, [this, toggleRows](int row, int column) {
            if (inlineMode && column == 0)
                return;
            if (toggleRows)
                matches.setCurrentCell(row, column, QItemSelectionModel::Select | QItemSelectionModel::Rows);
            if (matches.item(row, 0)->isSelected())
                choose(false);
        });
    }
};
} // namespace
discovery::Equipment discovery::reported(QWidget *pane, const QUrl &url) {
    auto *rows = pane ? pane->findChild<QTableWidget *>("searchResults") : nullptr;
    if (!rows || rows->columnCount() != 7)
        return {};
    for (int i = 0; i < rows->rowCount(); ++i)
        if (rows->item(i, 2) && rows->item(i, 4) && rows->item(i, 5) &&
            QUrl(rows->item(i, 2)->text()) == url) {
            const auto stream =
                rows->item(i, 6) ? rows->item(i, 6)->data(Qt::UserRole).toString() : QString();
            return {rows->item(i, 4)->text(), rows->item(i, 5)->data(Qt::UserRole).toString(),
                    onvif::validMainStream(url, stream) ? stream : QString()};
        }
    return {};
}
QWidget *discovery::embedded(Import add, quint16 loopbackPort) {
    return new SearchPane(nullptr, false, loopbackPort, std::move(add));
}

static QList<QUrl> findEndpoints(QWidget *parent, bool multiple, quint16 fixturePort = 0) {
    QDialog dialog(parent);
    dialog.setObjectName("discoveryDialog");
    dialog.setWindowTitle("搜索设备 · ONVIF");
    dialog.resize(695, 450);
    QVBoxLayout layout(&dialog);
    QList<QUrl> result;
    layout.addWidget(new SearchPane(&dialog, multiple, fixturePort, [&](const QList<QUrl> &selection) {
        result = selection;
        dialog.accept();
        return true;
    }));
    return dialog.exec() == QDialog::Accepted ? result : QList<QUrl>{};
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
