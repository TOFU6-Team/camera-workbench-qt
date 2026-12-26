#include "NetworkSettings.h"
#include "DeviceWire.h"
#include "desk/Language.h"
#include "RangingDialog.h"
#include <QGridLayout>
#include <QGroupBox>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace {
// The original external-network flag came from a local device record. This app also accepts
// a bare IP, so require a directly attached IPv4 network when changing a network endpoint.
bool directlyAttached(const QString &address) {
    const QHostAddress target(address);
    if (target.protocol() != QAbstractSocket::IPv4Protocol)
        return false;
    if (target.isLoopback())
        return true;
    for (const auto &device : QNetworkInterface::allInterfaces()) {
        if (!device.flags().testFlag(QNetworkInterface::IsUp))
            continue;
        for (const auto &entry : device.addressEntries())
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && entry.prefixLength() > 0 &&
                target.isInSubnet(entry.ip(), entry.prefixLength()))
                return true;
    }
    return false;
}

QString dotted(const QString &raw) {
    const auto parts = raw.trimmed().split('.');
    if (parts.size() != 4)
        return {};
    QStringList output;
    for (const auto &part : parts) {
        if (part.isEmpty() || part.size() > 3 || part.toInt() > 255)
            return {};
        for (const auto ch : part)
            if (ch < '0' || ch > '9')
                return {};
        output << QString::number(part.toInt());
    }
    return output.join('.');
}

QStringList segments(const QByteArray &data) {
    QStringList parts;
    for (int offset = 0; offset < data.size();) {
        const int length = quint8(data.at(offset++));
        if (length < 7 || length > 15 || offset + length > data.size() || parts.size() == 4)
            return {};
        const auto ip = dotted(QString::fromLatin1(data.mid(offset, length)));
        if (ip.isEmpty())
            return {};
        parts << ip;
        offset += length;
    }
    return parts;
}

// All four fixed-width address setters retain the fourth field read with 0B13.
// Unlike the 48M panel, all four addresses have zero-padded decimal octets.
QByteArray complete(const QStringList &parts) {
    QByteArray output;
    for (const auto &address : parts) {
        QStringList bytes;
        for (const auto &octet : address.split('.'))
            bytes << octet.rightJustified(3, '0');
        output += bytes.join('.').toLatin1();
    }
    return output;
}

QString validate(const QStringList &parts, bool loopback) {
    if (parts.size() != 4 || parts.contains(QString()))
        return "请输入完整的 IPv4 地址和子网掩码。";
    auto number = [&](int index) { return QHostAddress(parts[index]).toIPv4Address(); };
    const quint32 ip = number(0), mask = number(1), gw = number(2), hosts = ~mask;
    if (!mask || hosts < 3 || (hosts & (hosts + 1)))
        return "子网掩码应连续，并保留可用的主机地址。";
    const auto valid = [&](quint32 value) {
        return (value >> 24) > 0 && (value >> 24) < 224 && (loopback || (value >> 24) != 127) &&
               (value & hosts) && (value & hosts) != hosts;
    };
    if (!valid(ip))
        return "地址必须是可用的单台主机地址。";
    if (gw && (!valid(gw) || gw == ip || (ip & mask) != (gw & mask)))
        return "默认网关应在同一子网内，且不能等于主机地址。无网关请填 0.0.0.0。";
    return {};
}

QLabel *message(const QString &text) {
    auto *label = new QLabel(text);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}
} // namespace

int NetworkSettings::readbackCode(int code) {
    switch (code) {
    case 0x0B30:
        return 0x0B29;
    case 0x0B32:
        return 0x0B31;
    case 0x0B39:
        return 0x0B38;
    default:
        return 0;
    }
}
QString NetworkSettings::peripheralName(int query) {
    switch (query) {
    case 0x0B29:
        return "串口服务器地址";
    case 0x0B31:
        return "激光测距 IP 地址";
    case 0x0B38:
        return "激光补光 IP 地址";
    default:
        return {};
    }
}
QString NetworkSettings::addressFor(int query) const {
    switch (query) {
    case 0x0B29:
        return serialAddress;
    case 0x0B31:
        return rangeAddress;
    case 0x0B38:
        return lightAddress;
    default:
        return {};
    }
}

NetworkSettings::NetworkSettings(QWidget *parent) : QWidget(parent) {
    setObjectName("networkSettings");
    auto *body = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    auto button = [&](const QString &title, const QString &key, int code) {
        auto *b = new QPushButton(title);
        b->setObjectName("network" + key);
        connect(b, &QPushButton::clicked, this, [this, code] {
            if (code)
                apply(code);
            else if (available && dispatch) {
                result("正在读取设备、串口服务器、测距和补光地址…");
                dispatch(0, {});
            }
        });
        return b;
    };
    auto edit = [](const QString &key) {
        auto *e = new QLineEdit;
        e->setObjectName("network" + key);
        e->setPlaceholderText("等待设备读取");
        return e;
    };
    top->addWidget(access = message({}), 1);
    top->addWidget(read = button("读取网络参数", "Read", 0));
    body->addLayout(top);
    auto *address = new QGroupBox("设备网络");
    auto *grid = new QGridLayout(address);
    grid->addWidget(new QLabel("设备 IP"), 0, 0);
    grid->addWidget(ip = edit("Address"), 0, 1);
    grid->addWidget(new QLabel("子网掩码"), 0, 2);
    grid->addWidget(mask = edit("Mask"), 0, 3);
    grid->addWidget(new QLabel("默认网关"), 1, 0);
    grid->addWidget(gateway = edit("Gateway"), 1, 1);
    grid->addWidget(extra = message({}), 1, 2, 1, 2);
    grid->addWidget(writeDevice = button("更新设备地址…", "WriteDevice", 0x0B14), 0, 4, 2, 1);
    body->addWidget(address);
    auto *serial = new QGroupBox("串口服务器");
    auto *row = new QHBoxLayout(serial);
    row->addWidget(new QLabel("服务器 IP"));
    row->addWidget(server = edit("Server"), 1);
    row->addWidget(writeServer = button("更新串口服务器…", "WriteServer", 0x0B30));
    body->addWidget(serial);
    auto *accessories = new QGroupBox("外设网络");
    auto *fields = new QGridLayout(accessories);
    lightUpdate = button("更新…", "UpdateLight", 0x0B39);
    lightUpdate->setObjectName("btnLaserFillLight");
    lightUpdate->setAccessibleName("更新激光补光 IP 地址");
    rangeUpdate = button("更新…", "UpdateRange", 0x0B32);
    rangeUpdate->setObjectName("btnAI_LaserRanging");
    rangeUpdate->setAccessibleName("更新激光测距 IP 地址");
    fields->addWidget(new QLabel(peripheralName(0x0B38)), 0, 0);
    fields->addWidget(lightIp = edit("LightIp"), 0, 1);
    fields->addWidget(lightUpdate, 0, 2);
    fields->addWidget(new QLabel(peripheralName(0x0B31)), 1, 0);
    fields->addWidget(rangeIp = edit("RangeIp"), 1, 1);
    fields->addWidget(rangeUpdate, 1, 2);
    openRanging = new QPushButton("激光测距…");
    openRanging->setObjectName("btnAILaserRangingTest");
    openRanging->setToolTip("使用设备读回的地址查看测距数据。打开窗口不会自动连接。");
    auto *offline = new QPushButton(ui::text("测距离线演练…"));
    offline->setObjectName("rangingOffline");
    fields->addWidget(offline, 1, 4);
    connect(offline, &QPushButton::clicked, this, [this] {
        RangingDialog dialog({}, {}, this);
        dialog.exec();
    });
    fields->addWidget(openRanging, 1, 3);
    fields->setColumnStretch(1, 1);
    connect(openRanging, &QPushButton::clicked, this, [this] {
        if (!isVisible() || !available || !signedIn || target.isEmpty() || addresses.value(0) != target)
            return;
        if (rangeAddress.isEmpty() || rangeAddress == "0.0.0.0" || rangeAddress == target ||
            rangeAddress != dotted(rangeIp->text()))
            return result("请先读取并核对测距地址。尚未提交的地址不会用于连接。");
        RangingDialog dialog(target, rangeAddress, this);
        dialog.exec();
    });
    body->addWidget(accessories);
    auto *video = new QGroupBox("设备拉流地址");
    auto *form = new QGridLayout(video);
    form->addWidget(stream = edit("Stream"), 0, 0);
    stream->setPlaceholderText("rtsp://媒体服务器IP:554/路径");
    form->addWidget(writeStream = button("更新拉流地址…", "WriteStream", 0x0B18), 0, 1);
    form->addWidget(message("只填写有权使用的媒体源。目前未确认设备端拉流地址的读取命令。"), 1, 0, 1, 2);
    body->addWidget(video);
    body->addWidget(reply = message({}));
    reply->setObjectName("networkResult");
    for (auto *field : {ip, mask, gateway, server, stream, rangeIp, lightIp})
        connect(field, &QLineEdit::textChanged, this, [this] { ++revision; });
    body->addStretch();
    reset();
}

void NetworkSettings::reset() {
    ++revision;
    signedIn = available = direct = false;
    addresses.clear();
    serialAddress.clear();
    rangeAddress.clear();
    lightAddress.clear();
    if (auto *dialog = findChild<RangingDialog *>())
        dialog->reject();
    target.clear();
    for (auto *field : {ip, mask, gateway, server, stream, rangeIp, lightIp})
        field->clear();
    result({});
    refresh();
}

void NetworkSettings::updateAccess(const QString &host, bool authenticated, bool idle) {
    if (host != target || authenticated != signedIn) {
        ++revision;
        if (auto *dialog = findChild<RangingDialog *>())
            dialog->reject();
    }
    if (host != target) {
        direct = directlyAttached(host);
        stream->clear();
    }
    target = host;
    signedIn = authenticated;
    available = idle;
    refresh();
}

void NetworkSettings::updateReading(int code, const QByteArray &data) {
    ++revision;
    const auto fields = segments(data);
    if (code == 0x0B13) {
        addresses = fields;
        ip->setText(fields.value(0));
        mask->setText(fields.value(1));
        gateway->setText(fields.value(2));
    } else if (code == 0x0B29) {
        serialAddress = fields.size() == 1 ? fields.first() : QString();
        server->setText(serialAddress);
        result(serialAddress.isEmpty() ? "未取得有效的串口服务器地址，请重新读取。"
                                       : "已读取串口服务器地址。");
    } else if (code == 0x0B31 || code == 0x0B38) {
        auto &saved = code == 0x0B31 ? rangeAddress : lightAddress;
        saved = fields.size() == 1 ? fields.first() : QString();
        (code == 0x0B31 ? rangeIp : lightIp)->setText(saved);
        if (code == 0x0B31) {
            if (auto *dialog = findChild<RangingDialog *>())
                dialog->reject();
        }
        QStringList missing;
        for (int query : {0x0B29, 0x0B31, 0x0B38})
            if (addressFor(query).isEmpty())
                missing << peripheralName(query);
        result(missing.isEmpty() ? "已读取串口服务器、测距和补光地址。"
                                 : "未取得有效读数　" + missing.join("、"));
    }
    refresh();
}

void NetworkSettings::result(const QString &message) {
    reply->setText(message);
}

void NetworkSettings::refresh() {
    const bool matched = !target.isEmpty() && addresses.value(0) == target;
    const bool editable = available && signedIn && matched;
    const bool complete = editable && direct && addresses.size() == 4;
    read->setEnabled(available);
    writeDevice->setEnabled(complete);
    writeServer->setEnabled(complete && !serialAddress.isEmpty());
    writeStream->setEnabled(editable);
    rangeUpdate->setEnabled(complete && !rangeAddress.isEmpty());
    lightUpdate->setEnabled(complete && !lightAddress.isEmpty());
    rangeIp->setReadOnly(!rangeUpdate->isEnabled());
    lightIp->setReadOnly(!lightUpdate->isEnabled());
    openRanging->setEnabled(editable && !rangeAddress.isEmpty() && rangeAddress != "0.0.0.0" &&
                            rangeAddress != target);
    for (auto *field : {ip, mask, gateway})
        field->setReadOnly(!complete);
    server->setReadOnly(!writeServer->isEnabled());
    stream->setEnabled(editable);
    extra->setText(ui::text("保留第四段  ") + addresses.value(3, "—"));
    if (target.isEmpty())
        access->setText("请先登录设备并建立持续会话。");
    else if (!signedIn)
        access->setText("匿名会话仅可读取，修改网络参数需要登录设备。");
    else if (!matched)
        access->setText("网络回包缺失或与当前 IP 不符，禁止修改。先读取网络参数。");
    else if (!direct)
        access->setText("设备不在本机直连子网，不能更新设备或外设地址。");
    else if (addresses.size() != 4)
        access->setText("设备未返回完整的四段网络参数，不能更新设备或外设地址。");
    else
        access->setText("当前设备   " + target +
                        (serialAddress.isEmpty() ? "    请读取串口服务器地址。" : ""));
}

void NetworkSettings::apply(int code) {
    if (!dispatch || !available || !signedIn || target.isEmpty() || addresses.value(0) != target)
        return;
    const int query = readbackCode(code);
    const bool loopback = QHostAddress(target).isLoopback();
    QByteArray payload;
    QString detail;
    if (code == 0x0B18) {
        const auto text = stream->text().trimmed();
        QUrl url(text, QUrl::StrictMode);
        if (!url.isValid() || url.scheme() != "rtsp" || CameraWire::canonical(url.host()).isEmpty() ||
            url.authority().contains('@') || url.hasFragment() || url.port(554) < 1 ||
            (!loopback && QHostAddress(url.host()).isLoopback()) || text.contains('\\') ||
            text.toUtf8().size() > 2048)
            return result("请输入完整的 RTSP 地址，使用 IPv4，不含账号、密码或片段，最多 2048 字节。");
        payload = text.toUtf8();
        detail = "设备将从以下地址拉流\n" + url.toString(QUrl::RemoveQuery) +
                 (url.hasQuery() ? "\n查询参数已隐藏，将按原文一并发送。" : "") +
                 "\n更新会中断当前连接和预览，无法通过此协议读回地址。";
    } else {
        if (addresses.size() != 4 || !direct)
            return;
        QStringList parts = addresses;
        if (code == 0x0B14) {
            parts[0] = dotted(ip->text());
            parts[1] = dotted(mask->text());
            parts[2] = dotted(gateway->text());
            detail =
                QString(
                    "新设备地址   %1\n子网掩码   %2\n默认网关   %3\n更新后连接将断开，请按新地址重新连接。")
                    .arg(parts[0], parts[1], parts[2]);
        } else if (query && !addressFor(query).isEmpty()) {
            auto *field = query == 0x0B29 ? server : query == 0x0B31 ? rangeIp : lightIp;
            parts[0] = dotted(field->text());
            detail = peripheralName(query) + "   " + addressFor(query) + " → " + parts[0] +
                     "\n将保留设备返回的掩码、网关和第四段。";
        } else
            return;
        const auto issue = validate(parts, loopback);
        if (!issue.isEmpty())
            return result(issue);
        if (query) {
            const quint32 subnet = QHostAddress(parts.at(1)).toIPv4Address();
            if ((QHostAddress(target).toIPv4Address() & subnet) !=
                    (QHostAddress(parts[0]).toIPv4Address() & subnet) ||
                parts[0] == target)
                return result(query == 0x0B29 ? "串口服务器应与当前设备同子网，并使用不同的 IP。"
                                              : "外设应与当前设备同子网，并使用不同的 IP。");
        }
        if ((query && addressFor(query) == parts[0]) || (code == 0x0B14 && addresses == parts))
            return result("参数没有变化。");
        payload = complete(parts);
    }
    const auto version = revision;
    QMessageBox box(QMessageBox::Question, "确认修改网络参数", "当前设备   " + target + "\n\n" + detail,
                    QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return result("已取消，未发送修改。");
    if (version != revision || !available || !signedIn || !isVisible())
        return result("设备会话或读数已变化，未提交修改。");
    if (code != 0x0B18 && !directlyAttached(target))
        return result("本机网络连接已变化，未提交修改。");
    if (code == 0x0B18)
        stream->clear();
    dispatch(code, payload);
}
