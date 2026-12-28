#include "simulation/Isolation.h"
#include "DeviceWire.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QNetworkProxy>
#include <QtEndian>

namespace CameraWire {
const QList<Command> &catalog() {
    static const QList<Command> list = {
        {0x0E05, "设备版本", 51},   {0x0B1E, "模型与波段", 2}, {0x0B09, "AI 模式", 2},
        {0x0B05, "类别掩码", 3},    {0x0B34, "识别阈值", -1},  {0x0B13, "设备网络", -1},
        {0x0B10, "设备时钟", 15},   {0x0B0D, "跟踪参数", 13},  {0x0B11, "云台 PID", 15},
        {0x0B17, "电子围栏", 229},  {0x0B20, "画中画", 2},     {0x0B21, "图像融合", 25},
        {0x0B23, "丢失跟随", 2},    {0x0B25, "光斑", 2},       {0x0B27, "AI 叠加", 2},
        {0x0B29, "串口服务器", -1}, {0x0B31, "测距设备", -1},  {0x0B38, "补光设备", -1},
        {0x0B40, "数字变焦", 2},    {0x0B42, "自动回位", 2},   {0x0B44, "雨刷模式", 2},
        {0x0D08, "串口参数", 7},    {0x0E0E, "视频编码", 19}};
    return list;
}

QString hex(int code, int width) {
    return QString::number(code, 16).rightJustified(width, '0').toUpper();
}

QString commandName(int code) {
    for (const auto &cmd : catalog())
        if (cmd.code == code)
            return QString::fromUtf8(cmd.name);
    switch (code) {
    case 0x0A01:
        return "登录";
    case 0x0A02:
        return "注销";
    case 0x0A03:
        return "心跳";
    case 0x0A04:
        return "修改设备密码";
    case 0x0B32:
        return "更新激光测距 IP 地址";
    case 0x0B39:
        return "更新激光补光 IP 地址";
    case 0x0B33:
        return "屏蔽区";
    case 0x0B36:
        return "基准点校正";
    case 0x0B14:
        return "修改设备网络";
    case 0x0E04:
        return "重启设备";
    case 0x0D0F:
        return "开始传输倍率表";
    case 0x0D10:
        return "结束传输倍率表";
    case 0x0E02:
        return "开始固件升级";
    case 0x0E03:
        return "结束固件升级";
    case 0x0C01:
        return "设备告警";
    case 0x0C02:
        return "距离上报";
    case 0x0C08:
        return "镜头与姿态";
    case 0x0D0C:
        return "云台";
    default:
        return "设置 " + hex(code, 4);
    }
}

QString canonical(const QString &address) {
    const auto parts = address.trimmed().split('.');
    if (parts.size() != 4)
        return {};
    QStringList out;
    static const QRegularExpression octet("^[0-9]{1,3}\\z");
    for (const auto &s : parts) {
        const int n = s.toInt();
        if (!octet.match(s).hasMatch() || n > 255 || (out.isEmpty() && (n == 0 || n >= 224)))
            return {};
        out.append(QString::number(n));
    }
    return out.join('.');
}

QString model(int code) {
    static const QStringList values = {"未知模型",   "红外模型",       "可见光模型", "人车识别",  "船识别",
                                       "无人机识别", "飞机直升机模型", "鸟模型",     "自定义模型"};
    return values.value(code, values.front()) + "  ·  " + hex(code);
}

QStringList labels(int code) {
    switch (code) {
    case 3:
        return {"人", "车"};
    case 4:
        return {"船"};
    case 5:
        return {"无人机", "鸟", "飞机"};
    case 6:
        return {"飞机", "直升机"};
    case 7:
        return {"鸟"};
    case 8:
        return {"人", "车", "船", "无人机"};
    default:
        return {};
    }
}

QString band(int code) {
    return QString("%1  ·  %2").arg(code == 1 ? "红外" : code == 2 ? "可见光或融合" : "未知波段").arg(code);
}

QByteArray be16(int n) {
    quint16 value = qToBigEndian(quint16(n));
    return QByteArray(reinterpret_cast<const char *>(&value), 2);
}

int number(const QByteArray &v, int i) {
    return qFromBigEndian<quint16>(v.constData() + i);
}

QByteArray encode(int code, const QByteArray &p) {
    if (p.size() > 65535)
        return {};
    auto data = QByteArray::fromHex("EB90000000") + be16(code) + be16(int(p.size())) + p;
    quint8 check = 0;
    for (int i = 3; i < data.size(); ++i)
        check ^= quint8(data.at(i));
    return data + char(check) + QByteArray::fromHex("FA90");
}

QByteArray loginPayload(const QString &ip, const QString &user, const QString &password) {
    if (canonical(ip) != ip || ip.isEmpty() || user.isEmpty() || password.isEmpty() || user.size() > 255 ||
        password.size() > 4096)
        return {};
    for (const auto &s : {user, password}) {
        if (s.contains(QChar::Null) || QString::fromLatin1(s.toLatin1()) != s)
            return {};
    }
    QByteArray body;
    for (const auto &s : ip.split('.')) {
        if (!body.isEmpty())
            body.append('.');
        body += s.toLatin1().rightJustified(3, '0');
    }
    // The legacy device uses a fixed ASCII field even when the TCP endpoint was customized.
    body += "8888";
    body += char(user.size());
    body += user.toLatin1();
    return body + QCryptographicHash::hash(password.toLatin1(), QCryptographicHash::Md5).toHex();
}

static QByteArray pelcoPacket(int route, int device, int first, int second, int hi, int lo) {
    const int checksum = device + first + second + hi + lo;
    return QByteArray(1, char(route)) + char(0xff) + char(device) + char(first) + char(second)
           + char(hi) + char(lo) + char(checksum & 255);
}

QByteArray pelco(int id, int direction, int speed) {
    return pelcoPacket(id, id, 0, direction, (direction & 6) ? speed : 0, (direction & 24) ? speed : 0);
}

QByteArray lensCommand(int ptz, int camera, Lens action, int speed) {
    if (ptz < 0 || ptz > 15 || camera < 0 || camera > 15 || speed < 0 || speed > 3)
        return {};
    switch (action) {
    case Lens::ZoomIn: return pelcoPacket(ptz, camera, 0, 0x20, 0, 0);
    case Lens::ZoomOut: return pelcoPacket(ptz, camera, 0, 0x40, 0, 0);
    case Lens::ZoomStop: return pelcoPacket(ptz, camera, 0, 0x60, 0, 0);
    case Lens::FocusIn: return pelcoPacket(ptz, camera, 1, 0, 0, 0);
    case Lens::FocusOut: return pelcoPacket(ptz, camera, 0, 0x80, 0, 0);
    case Lens::FocusStop: return pelcoPacket(ptz, camera, 1, 0x80, 0, 0);
    case Lens::Speed: return pelcoPacket(ptz, camera, 0, 0x25, 0, speed);
    }
    return {};
}

QByteArray podCommand(int ptz, int camera, Pod action, int value, bool reversed) {
    if (ptz < 0 || ptz > 15 || camera < 0 || camera > 15)
        return {};
    switch (action) {
    case Pod::Work:
        if (value == 0 || value == 1)
            return pelcoPacket(ptz, ptz, 0x13, value, 0, 0);
        break;
    case Pod::Color:
        if (value >= 0 && value <= 3)
            return pelcoPacket(camera, camera, 0x15, 0, value, 0);
        break;
    case Pod::Zoom: {
        static constexpr int levels[] = {4, 0, 1, 2, 3};
        if (value >= 0 && value < 5)
            return pelcoPacket(camera, camera, 0x16, 1, levels[value], 0);
        break;
    }
    case Pod::Ratio:
        if (value >= 1 && value <= 65535)
            return pelcoPacket(ptz, ptz, 0, 0x5f, value >> 8, value & 255);
        break;
    case Pod::Heading:
        if (value >= -18000 && value < 36000) {
            if (value >= 0)
                return panoramaHeading(ptz, value, reversed);
            const int data = reversed ? -value : value + 36000;
            return pelcoPacket(ptz, ptz, 0, 0x4b, data >> 8, data & 255);
        }
        break;
    case Pod::Pitch:
        if (value >= -9000 && value <= 9000)
            return scanPosition(ptz, true, value, false);
        break;
    }
    return {};
}

QByteArray wiperCommand(int ptz, bool on) {
    if (ptz < 0 || ptz > 15)
        return {};
    return pelcoPacket(ptz, ptz, 0, on ? 9 : 11, 0, 1);
}

QByteArray presetCommand(int ptz, Preset action, int number) {
    if (ptz < 0 || ptz > 15 || number < 1 || number > 65535)
        return {};
    const int op = action == Preset::Set ? 3 : action == Preset::Remove ? 5 : 7;
    return pelcoPacket(ptz, ptz, 0, op, number >> 8, number & 255);
}

QByteArray panoramaHeading(int ptz, int hundredths, bool reversed) {
    if (ptz < 0 || ptz > 15 || hundredths < 0 || hundredths >= 36000)
        return {};
    const int angle = reversed && hundredths ? 35999 - hundredths : hundredths;
    return pelcoPacket(ptz, ptz, 0, 0x4b, angle >> 8, angle & 255);
}

QByteArray scanPosition(int ptz, bool pitch, int hundredths, bool reversed) {
    if (ptz < 0 || ptz > 15 || hundredths < -17900 || hundredths > 18000)
        return {};
    int angle = hundredths;
    if (pitch)
        angle = hundredths < 0 ? -hundredths : 36000 - hundredths;
    else if (reversed)
        angle = hundredths <= 0 ? -hundredths : 35999 - hundredths;
    else if (angle < 0)
        angle += 36000;
    return pelcoPacket(ptz, ptz, 0, pitch ? 0x4d : 0x4b, angle >> 8, angle & 255);
}

QByteArray fromHex(QString text) {
    if (text.size() > 262144)
        return {};
    QByteArray result;
    int first = -1;
    for (auto c : text) {
        const auto d = c.toLower().unicode();
        if (d == 32 || (d >= 9 && d <= 13)) {
            if (first >= 0)
                return {};
            continue;
        }
        int v = d >= '0' && d <= '9' ? d - '0' : d >= 'a' && d <= 'f' ? d - 'a' + 10 : -1;
        if (v < 0)
            return {};
        if (first < 0)
            first = v;
        else {
            result += char((first << 4) | v);
            first = -1;
        }
    }
    if (first >= 0 || result.size() > 65547)
        return {};
    return result;
}

QByteArray example(int code) {
    if (code == 0x0B1E)
        return encode(code, QByteArray::fromHex("0025"));
    if (code == 0x0E05)
        return encode(code, QByteArray(1, 0) + "1.2.3.4SW_B002ALG0003DEV0004" + QByteArray(22, 'x'));
    return {};
}

static QString display(QByteArray p) {
    const auto end = p.indexOf('\0');
    if (end >= 0)
        p.truncate(end);
    if (p.isEmpty())
        return "（空）";
    const auto text = QString::fromUtf8(p);
    if (text.toUtf8() != p)
        return "UTF-8 无法解码";
    for (auto ch : text)
        if (!ch.isPrint() && !ch.isSurrogate())
            return "含控制字符";
    return text;
}

static QString invalid(const QByteArray &frame) {
    if (frame.size() < 12 || !frame.startsWith(QByteArray::fromHex("EB90")))
        return "不完整的帧头或输入不是成对的十六进制字节";
    if (frame.size() != number(frame, 7) + 12)
        return "回包长度不符";
    if (!frame.endsWith(QByteArray::fromHex("FA90")))
        return "帧尾不符";
    quint8 check = 0;
    for (int i = 3; i < frame.size() - 2; ++i)
        check ^= quint8(frame.at(i));
    if (check)
        return "校验失败";
    return {};
}

static QString error(int code, const QByteArray &p) {
    if (p.isEmpty())
        return "回包缺少状态";
    if (code == 0x0C01 || code == 0x0C02 || code == 0x0C08) {
        if ((code == 0x0C02 && p.size() != 18) || (code == 0x0C08 && p.size() != 14))
            return "上报长度不符";
        return {};
    }
    if (code == 0x0B13 || code == 0x0B29 || code == 0x0B31 || code == 0x0B38) {
        if (p.size() <= 4)
            return "地址长度不符";
        for (int i = 0; i < p.size();) {
            const int size = quint8(p.at(i));
            i += 1 + size;
            if (i > p.size())
                return "地址段长度不符";
        }
        return {};
    }
    if ((code == 0x0E02 || code == 0x0E03 || code == 0x0D0F || code == 0x0D10) && p.size() != 1)
        return "升级应答长度不符";
    if (code == 0x0A04 && p.size() != 1)
        return "改密应答长度不符";
    if (code == 0x0B33 && p.size() != 1)
        return "屏蔽区应答长度不符";
    if (code == 0x0B14 || code == 0x0E04) {
        // 48M accepts either explicit reply. An absent reply is never an FF status.
        if (p.size() != 1)
            return "维护应答长度不符";
        if (quint8(p[0]) == 0xff)
            return {};
    }
    if (code == 0x0B0A && p.at(0) == 7)
        return {};
    if (p.at(0) != 0)
        return "设备状态 0x" + hex(quint8(p.at(0)));
    for (const auto &cmd : catalog()) {
        if (cmd.code != code)
            continue;
        if (cmd.length > 0 && p.size() != cmd.length)
            return "回包长度不符";
        if (code == 0x0B34 && p.size() != 17 && p.size() != 21)
            return "阈值长度不符";
    }
    return {};
}

QJsonObject inspect(const QByteArray &data) {
    QString reason = invalid(data);
    if (!reason.isEmpty())
        return {{"issue", reason}};
    const int code = number(data, 5);
    const auto p = data.mid(9, number(data, 7));
    if (code != 0x0B1E && code != 0x0E05)
        return {{"issue", "仅解析 0B 1E 与 0E 05 回复"}};
    reason = error(code, p);
    if (!reason.isEmpty())
        return {{"issue", reason}};
    QJsonObject result{{"example", data == example(code)},
                       {"title", hex(code, 4) + "  ·  " + commandName(code) + "  ·  XOR 通过"}};
    QJsonArray rows;
    auto field = [&](const QString &name, const QString &value) {
        rows.append(QJsonObject{{"name", name}, {"value", value}});
    };
    if (code == 0x0B1E) {
        const int value = quint8(p.at(1));
        result["combination"] = value;
        result["modelText"] = model(value & 15);
        result["bandText"] = band(value >> 4);
        field("组合字节", hex(value));
        field("模型选项", model(value & 15));
        field("波段", band(value >> 4));
    } else {
        const QStringList names = {"固件版本", "软件版本 / 设备型号", "算法版本", "设备名称"};
        QJsonArray versions;
        for (int i = 0; i < 4; ++i) {
            auto part = p.mid(1 + i * 7, 7);
            versions.append(display(part));
            field(names.at(i), display(part) + "    " + QString::fromLatin1(part.toHex(' ').toUpper()));
        }
        result["versions"] = versions;
        result["algorithmVersion"] = versions.at(2);
        field("未解释的 22 字节", QString::fromLatin1(p.mid(29).toHex(' ').toUpper()));
    }
    result["fields"] = rows;
    result["limit"] = "版本与编号来自回复字段，无法据此确定 YOLO 代际或当前权重。";
    return result;
}

QString pretty(const QJsonObject &r) {
    if (r.contains("issue"))
        return r.value("issue").toString();
    QStringList lines;
    if (r.value("example").toBool())
        lines << "合成示例";
    lines << r.value("title").toString();
    for (const auto &value : r.value("fields").toArray()) {
        auto row = value.toObject();
        lines << row.value("name").toString() + "    " + row.value("value").toString();
    }
    return lines.join('\n') + "\n" + r.value("limit").toString();
}

// One outstanding request at a time. Events and keepalives use a separate path.
Session::Session(QObject *parent) : QObject(parent) {
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.setReadBufferSize(131094);
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, [this] {
        if (!current)
            fail("连接超时", true);
        else {
            buffer.clear();
            resolve({}, "请求超时");
        }
    });
    connect(&heartbeat, &QTimer::timeout, this, [this] {
        if (!active || !persistent || (!authenticated && !initialized))
            return;
        if (current == 0x0E03 || current == 0x0D10)
            return; // The legacy unit may be unavailable to heartbeats during its final upgrade acknowledgement.
        if (missed >= 3) {
            fail("连续三次未收到心跳", true);
            return;
        }
        ++missed;
        const auto pulse = encode(0x0A03, QByteArray::fromHex("000F"));
        if (socket.write(pulse) != pulse.size())
            fail("心跳发送失败", true);
    });
    connect(&socket, &QTcpSocket::connected, this, [this] {
        timeout.stop();
        next();
    });
    connect(&socket, &QTcpSocket::readyRead, this, &Session::consume);
    connect(&socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError err) {
        // On Windows a closed peer can still report ConnectedState during
        // errorOccurred. Prevent response handlers from writing to a dead socket.
        initialized = false;
        switch (err) {
        case QAbstractSocket::ConnectionRefusedError:
            return fail("连接被拒绝，请核对设备地址、控制端口及设备服务", true);
        case QAbstractSocket::RemoteHostClosedError:
            return fail("设备主动断开连接", true);
        case QAbstractSocket::SocketAccessError:
            return fail("网络访问受限，请检查本地网络权限");
        case QAbstractSocket::SocketTimeoutError:
            return fail("连接超时，请检查设备电源和网络", true);
        default:
            return fail("连接中断或无法连接，" + socket.errorString(), err == QAbstractSocket::NetworkError);
        }
    });
    connect(&socket, &QTcpSocket::disconnected, this, [this] { fail("设备已断开", true); });
}

void Session::start(const QString &ip, quint16 port, const QByteArray &login, bool keep) {
    if (active || canonical(ip) != ip || ip.isEmpty() || !port)
        return;
    active = true;
    persistent = keep;
    if (!isolation::controlAllowed(ip, port))
        return fail(isolation::notice());
    identified = false;
    transientFailure = false;
    protocolFault = false;
    missed = 0;
    if (!login.isEmpty())
        queue.enqueue({0x0A01, login});
    queue.enqueue({0x0E05, {}});
    queue.enqueue({0x0B1E, {}});
    timeout.start(8000);
    socket.connectToHost(QHostAddress(ip), port);
}

void Session::next() {
    if (!active || current)
        return;
    if (queue.isEmpty()) {
        if (persistent) {
            if (!initialized) {
                if (!authenticated && !identified) {
                    fail("未取得有效的设备回复，请核对控制端口或使用设备账号登录");
                    return;
                }
                initialized = true;
                if (!heartbeat.isActive())
                    heartbeat.start(5000);
                emit online();
            }
        } else
            close();
        return;
    }
    auto cmd = queue.dequeue();
    current = cmd.first;
    // Frames already buffered (even partial ones) cannot answer this new request.
    bufferedBeforeRequest = buffer.size();
    emit status(current, "发送 " + commandName(current));
    timeout.start(current == 0x0D10 ? 61000 : current == 0x0E03 ? 180000 : current == 0x0A02 ? 500 : 2000);
    const auto packet = encode(current, cmd.second);
    if (socket.write(packet) != packet.size())
        fail("发送失败", true);
}

bool Session::ready() const {
    return active && persistent && initialized && socket.state() == QAbstractSocket::ConnectedState;
}

bool Session::request(int code, const QByteArray &payload) {
    if (current == 0x0A04 || (code == 0x0A04 && (!authenticated || !idle() || payload.isEmpty())))
        return false;
    if (!ready() || queue.size() >= 32 || payload.size() > 65535)
        return false;
    queue.enqueue({code, payload});
    next();
    return true;
}

bool Session::control(const QByteArray &data) {
    if (!ready() || current == 0x0A04 || data.size() != 8)
        return false;
    auto packet = encode(0x0D0C, data);
    if (socket.write(packet) != packet.size())
        return false;
    socket.flush();
    return true;
}

void Session::close() {
    if (!active)
        return;
    queue.clear();
    persistent = false;
    heartbeat.stop();
    if (authenticated && socket.state() == QAbstractSocket::ConnectedState) {
        authenticated = false;
        current = 0;
        queue.enqueue({0x0A02, {}});
        next();
    } else
        cancel();
}

void Session::shutdown() {
    if (!active)
        return;
    close();
    if (socket.bytesToWrite() > 0)
        socket.waitForBytesWritten(250);
    cancel();
}

void Session::cancel() {
    finish(false);
}

void Session::cancelAfterWrite() {
    finish(true);
}

void Session::finish(bool drain) {
    if (!active)
        return;
    active = false;
    heartbeat.stop();
    timeout.stop();
    initialized = false;
    authenticated = false;
    queue.clear();
    buffer.clear();
    current = 0;
    // Drop queued requests as usual. Only drain bytes already handed to Qt.
    // Mark the session inactive first so disconnect cannot start another request.
    if (drain && socket.state() == QAbstractSocket::ConnectedState) {
        socket.disconnectFromHost();
        if (socket.bytesToWrite() > 0)
            socket.waitForBytesWritten(250);
    }
    socket.abort();
    emit ended();
}

void Session::fail(const QString &issue, bool transient) {
    if (!active)
        return;
    const auto code = current;
    // Never replay credentials when the peer closed during authentication.
    transientFailure = transient && !protocolFault && code != 0x0A01 && code != 0x0A02 && code != 0x0A04;
    if (code != 0x0A02)
        emit response(code, {}, issue, {});
    cancel();
}

void Session::resolve(const QByteArray &data, const QString &issue, const QByteArray &frame) {
    const int code = current;
    current = 0;
    timeout.stop();
    if (code == 0x0A02) {
        cancel();
        return;
    }
    if (code == 0x0A01) {
        authenticated = issue.isEmpty();
        if (authenticated && persistent)
            heartbeat.start(5000);
    }
    if ((code == 0x0E05 || code == 0x0B1E) && issue.isEmpty())
        identified = true;
    // Never forward echoed account fields or a malformed password reply to observers.
    if (code == 0x0A04)
        emit response(code, data.size() == 1 && invalid(frame).isEmpty() ? data : QByteArray{}, issue, {});
    else
        emit response(code, data, issue, frame);
    if (code == 0x0A01 && !issue.isEmpty())
        cancel();
    else
        next();
}

void Session::consume() {
    if (!active)
        return;
    buffer += socket.readAll();
    const auto magic = QByteArray::fromHex("EB90");
    while (active) {
        auto pos = buffer.indexOf(magic);
        if (pos < 0) {
            const bool keep = buffer.endsWith(char(0xeb));
            if (buffer.size() > int(keep))
                protocolFault = true;
            bufferedBeforeRequest = keep && bufferedBeforeRequest == buffer.size() ? 1 : 0;
            buffer = keep ? magic.left(1) : QByteArray();
            break;
        }
        if (pos) {
            protocolFault = true;
            bufferedBeforeRequest = qMax<qsizetype>(0, bufferedBeforeRequest - pos);
            buffer.remove(0, pos);
        }
        if (buffer.size() < 9)
            break;
        const int size = number(buffer, 7) + 12;
        if (buffer.size() < size)
            break;
        const bool predatesRequest = bufferedBeforeRequest > 0;
        bufferedBeforeRequest = qMax<qsizetype>(0, bufferedBeforeRequest - size);
        const auto frame = buffer.left(size);
        buffer.remove(0, size);
        const int code = number(frame, 5);
        auto data = frame.mid(9, size - 12);
        QString problem = invalid(frame);
        if (!problem.isEmpty())
            protocolFault = true;
        if (problem.isEmpty())
            problem = error(code, data);
        if (code == 0x0A03) {
            if (problem.isEmpty())
                missed = 0;
            else
                protocolFault = true;
        } else if (code && code == current && !predatesRequest)
            resolve(data, problem, frame);
        else if (persistent && (authenticated || initialized) &&
                 (code == 0x0C01 || code == 0x0C02 || code == 0x0C08 || (code == 0x0D0C && !predatesRequest)))
            emit response(code, data, problem, frame);
    }
}

bool test() {
    if (canonical("127.000.000.001") != "127.0.0.1" || !canonical("10..2.4").isEmpty())
        return false;
    if (example(0x0B1E).toHex() != "eb900000000b1e0002002532fa90")
        return false;
    if (encode(0x0E05).toHex() != "eb900000000e0500000bfa90")
        return false;
    if (encode(0x0A03, QByteArray::fromHex("000f")).toHex() != "eb900000000a030002000f04fa90")
        return false;
    if (inspect(example(0x0E05)).value("algorithmVersion") != "ALG0003")
        return false;
    for (int i = 0; i < 256; ++i) {
        auto d = encode(0x0B1E, QByteArray(1, 0) + char(i));
        if (inspect(d).value("combination").toInt(-1) != i)
            return false;
        for (int n = 0; n < d.size(); ++n) {
            auto bad = d;
            bad[n] = char(bad.at(n) ^ 0x01);
            if (n != 2 && !inspect(bad).contains("issue"))
                return false;
        }
    }
    return pelco(1, 0, 0).toHex() == "01ff010000000001";
}
} // namespace CameraWire
