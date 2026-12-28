#include "SimDevice.h"
#include "device/DeviceSettings.h"
#include "device/DeviceWire.h"
#include "device/FactoryDefaults.h"
#include "tofu/Stream.h"

#include <QBuffer>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QPainter>
#include <QSet>
#include <QTcpServer>
#include <QtEndian>
#include <utility>

namespace {
using CameraWire::encode;
using CameraWire::number;
using tofu::request;

// Both virtual channels see the same head. Units are hundredths, rates
// deliberately approximate. No serial endpoint or device commands leave here.
struct Pose {
    int heading = 500, pitch = -100, ratio = 200;
    int dx = 0, dy = 0, dz = 0;
    void stop() { dx = dy = dz = 0; }
    void advance() {
        heading = (heading + dx + 36000) % 36000;
        pitch = qBound(-9000, pitch + dy, 9000);
        ratio = qBound(1, ratio + dz, 65535);
    }
    QByteArray report() const {
        QByteArray bytes(14, 0);
        qToBigEndian<quint16>(ratio, bytes.data());
        qToBigEndian<qint32>(heading, bytes.data() + 2);
        qToBigEndian<qint32>(pitch, bytes.data() + 6);
        return encode(0x0C08, bytes);
    }
};

struct Peer : QObject {
    Peer(QTcpSocket *s, bool main, QObject *owner) : QObject(owner), socket(s), control(main) {
        socket->setParent(this);
        socket->setReadBufferSize(131094);
    }
    QTcpSocket *socket;
    QByteArray input, deferred;
    bool control, subscribed = false, online = false;

    void transmit(const QByteArray &bytes, bool fragment) {
        if (socket->state() != QAbstractSocket::ConnectedState)
            return;
        // Limit memory for a stalled reader. Never interleave two split frames.
        if (socket->bytesToWrite() + deferred.size() + bytes.size() > 1024 * 1024) {
            socket->abort();
        } else if (!deferred.isEmpty()) {
            deferred += bytes;
        } else if (!fragment) {
            socket->write(bytes);
        } else {
            deferred = bytes.mid(4);
            socket->write(bytes.constData(), 4);
            socket->flush();
            QTimer::singleShot(25, this, [this] {
                if (socket->state() == QAbstractSocket::ConnectedState)
                    socket->write(deferred);
                deferred.clear();
            });
        }
    }
};

// The small moving test card is synthetic. Geometry is paired by the packet
// index, never by arrival time. Alarm pictures have a different envelope.
struct Card {
    QByteArray jpeg;
    QRect object;
    explicit Card(quint64 tick, const Pose &pose = {}) {
        QImage image(480, 270, QImage::Format_RGB32);
        image.fill(QColor(19, 49, 65));
        QPainter paint(&image);
        paint.setPen(QColor(34, 69, 84));
        for (int x = 0; x < image.width(); x += 30)
            paint.drawLine(x, 0, x, image.height());
        for (int y = 0; y < image.height(); y += 30)
            paint.drawLine(0, y, image.width(), y);
        const int size = qBound(16, pose.ratio / 5, 48);
        object = QRect(28 + qAbs(int(tick % 96) - 48) * 8, 56 + qAbs(int(tick % 64) - 32) * 4,
                       size, size * 4 / 5);
        paint.setRenderHint(QPainter::Antialiasing);
        paint.setPen(QPen(QColor(248, 82, 66), 4));
        paint.drawEllipse(object.adjusted(3, 3, -3, -3));
        paint.setBrush(QColor(248, 82, 66));
        paint.drawEllipse(object.center(), 4, 4);
        paint.end();
        QBuffer buffer(&jpeg);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "JPEG", 78))
            jpeg.clear();
    }
    QByteArray stream(quint64 index, int mode) const {
        const QJsonObject box{{"Left", object.x()}, {"Top", object.y()},
                              {"Right", object.x() + object.width()}, {"Bottom", object.y() + object.height()}};
        const QJsonObject item{{"Class", 7}, {"Track", int(mode > 1)}, {"Points", box}};
        const QJsonObject objects = mode ? QJsonObject{{"01", item}} : QJsonObject{};
        auto data = request(5, {{"ControlType", "AIInfo"}, {"Index", qint64(index)},
                                {"ObjectCount", int(objects.size())}, {"Object", objects}});
        for (int pos = 0; pos < jpeg.size(); pos += 4096) {
            const auto part = jpeg.mid(pos, 4096);
            QByteArray h(25, 0);
            h.replace(0, 3, QByteArray::fromHex("eb900d"));
            qToLittleEndian<quint64>(index, h.data() + 3);
            qToLittleEndian<quint32>(jpeg.size(), h.data() + 11);
            qToLittleEndian<quint16>((jpeg.size() + 4095) / 4096, h.data() + 15);
            qToLittleEndian<quint16>(part.size(), h.data() + 17);
            qToLittleEndian<quint16>(pos / 4096, h.data() + 19);
            qToLittleEndian<quint32>(pos, h.data() + 21);
            quint8 sum = 0;
            for (int i = 3; i < 13; ++i)
                sum += quint8(h[i]);
            data += h + part + char(sum) + QByteArray::fromHex("eb900a");
        }
        return data;
    }
    QByteArray snapshot() const {
        auto h = QByteArray::fromHex("eb920400000000");
        qToBigEndian<quint32>(jpeg.size(), h.data() + 3);
        quint8 sum = 0;
        for (auto c : h)
            sum += quint8(c);
        return h + QByteArray(8, 0) + jpeg + char(sum) + QByteArray::fromHex("fb92");
    }
};

QByteArray history(const QJsonObject &query) {
    const auto first = QDate::fromString(query.value("StartDate").toString(), "yyyyMMdd");
    const auto last = QDate::fromString(query.value("EndDate").toString(), "yyyyMMdd");
    const auto span = first.daysTo(last);
    QJsonArray rows;
    if (first.isValid() && last.isValid() && span >= 0 && span < 366) {
        for (int day = 0; day <= span; ++day) {
            const auto date = first.addDays(day);
            QJsonArray counts;
            for (int h = 0; h < 24; ++h)
                counts.append(QString("%1,%2,0,1").arg((date.dayOfYear() + h) % 13).arg(h % 3));
            rows.append(QJsonObject{{"date", date.toString("yyyyMMdd")}, {"count", counts}});
        }
    }
    return request(16, {{"ControlType", "TargetCount"}, {"Content", rows}});
}

QByteArray status(int value = 0) {
    return QByteArray(1, char(value));
}

QByteArray ack(bool ok) {
    return QByteArray::fromHex("ec911200000002") + CameraWire::be16(ok ? 0 : 2);
}
} // namespace

struct SimDevice::Impl : QObject {
    explicit Impl(SimDevice *owner) : q(owner) {
        for (auto server : {&device, &tofuServer}) {
            server->setProxy(QNetworkProxy::NoProxy);
            connect(server, &QTcpServer::newConnection, this, [this, server] {
                while (auto socket = server->nextPendingConnection()) {
                    if (socket->peerAddress() != QHostAddress::LocalHost || peers.size() >= 8) {
                        socket->abort();
                        socket->deleteLater();
                        continue;
                    }
                    auto peer = new Peer(socket, server == &device, this);
                    peers.insert(peer);
                    connect(socket, &QTcpSocket::disconnected, this, [this, peer] {
                        if (peer == moving)
                            stop();
                        if (peer == motionOwner) {
                            // Roll back even after a rejected write, silent
                            // peer or abrupt disconnect during a check.
                            pose = savedPose;
                            if (scratchPreset)
                                presets.remove(scratchPreset);
                            scratchPreset = 0;
                            motionOwner = nullptr;
                        }
                        peers.remove(peer);
                        peer->deleteLater();
                    });
                    connect(socket, &QTcpSocket::readyRead, this, [this, peer] { consume(peer); });
                    if (socket->bytesAvailable())
                        consume(peer);
                }
            });
        }
        connect(&timer, &QTimer::timeout, this, [this] { tick(); });
        // Start from the same valid factory examples as the device settings
        // editor. Use its write codes, but derive and validate replies here.
        for (const auto &cmd : CameraWire::catalog()) {
            if (!values.contains(cmd.code) && cmd.length > 0)
                values[cmd.code] = QByteArray(cmd.length, 0);
            const auto code = CameraWire::decode(cmd.code, values[cmd.code], 5).writeCode;
            if (code)
                writes.insert(code, cmd.code);
        }
        writes.insert(0x0B16, 0x0B17);
        mirrorPreset();
        for (QString suffix : QStringList{"", "_IR"})
            for (QString side : QStringList{"Min", "Max"})
                for (QString axis : QStringList{"X", "Y"})
                    settings.insert(side + "ZoomOffset" + axis + suffix, 0.);
    }

    SimDevice *q;
    QTcpServer device, tofuServer;
    QTimer timer;
    QSet<Peer *> peers;
    Pose pose, savedPose;
    QHash<int, Pose> presets;
    int scratchPreset = 0;
    Peer *moving = nullptr;
    Peer *motionOwner = nullptr;
    bool silent = false, fragment = false, reject = false, streaming = true;
    quint64 index = 0;
    QHash<int, int> writes;
    factory::Snapshot values = [] {
        auto data = factory::example();
        data[0x0E05] = CameraWire::example(0x0E05).mid(9, 51);
        data[0x0B09] = QByteArray::fromHex("0002");
        data[0x0B05] = QByteArray::fromHex("000700");
        data[0x0B34] = QByteArray::fromHex("000001001f00210022002300240025004e");
        data[0x0B21] = QByteArray::fromHex("00000000000000000000002710000027100000000001e0010e");
        data[0x0B10] = status() + QDateTime::currentDateTime().toString("yyyyMMddHHmmss").toLatin1();
        for (int code : {0x0B13, 0x0B29, 0x0B31, 0x0B38})
            data[code] = QByteArray(1, 9) + "127.0.0.1";
        data[0x0B13] += QByteArray(1, 9) + "255.0.0.0" + char(9) + "127.0.0.1";
        data[0x0E0E] = QByteArray(19, 0);
        data[0x0E0E][7] = 8;
        return data;
    }();
    // Virtual dual-camera profile only. Translate the named presets here,
    // never infer a live camera's code on one protocol from the other.
    void mirrorPreset() {
        const auto value = quint8(values.value(0x0B1E).at(1));
        const int category = value & 15;
        const int thermal = (value >> 4) == 1 ? 10 : 0;
        // 8888 custom has no verified 8089 category. Show only the band.
        image["Model"] = thermal + (category >= 3 && category <= 7 ? category - 1 : 0);
    }
    QJsonObject image{{"ControlType", "ImageSetting"}, {"WorkMode", 1}, {"PipShow", 4},
                      {"ImageBit", 2048}, {"ImageSize", 0}, {"ImageCode", 0}, {"MaxVisFL", 120}, {"MaxIRFL", 60}};
    QJsonObject settings{{"ControlType", "48MTofu7Getting"}, {"ControlDoubleTofu6", 1},
                         {"ControlOneTofu6Dual", 0}, {"HavePtAngle", true}, {"PtBaudRate", 1},
                         {"Tofu6ExpectedSize", 48}, {"Tofu7PixSize", 2.7}, {"Tofu7MinFocalLength", 6.0},
                         {"Tofu6PixSize", 2.4}, {"Tofu6MinFocalLength", 4.5},
                         {"PTZSerialportServerAddr", "127.0.0.1"}, {"Tofu6IPAddr", "127.0.0.1"},
                         {"Tofu6IPAddr_IR", "127.0.0.1"}};
    QJsonObject zoom{{"ControlType", "ZoomInfo"}, {"ZoomInfoIR", 1},
                     {"PTZInfoHTofu6", 6}, {"PTZInfoVTofu6", -2},
                     {"ZoomInfoTofu6", 2.0}, {"ZoomInfoTofu6IR", 1.5},
                     {"ImageWidthTofu6", 1920}, {"ImageHeightTofu6", 1080},
                     {"ImageWidthTofu6IR", 640}, {"ImageHeightTofu6IR", 512},
                     {"VisOrIr", 1}, {"LaserRange", 123.4}};
    QJsonObject focal{{"ControlType", "GetMinFocalLength"}, {"MinVisFL", 4.5}, {"MinIRFL", 6.0}};
    QJsonArray zones;

    void stop() {
        pose.stop();
        moving = nullptr;
    }

    bool panTilt(Peer *peer, const QByteArray &frame) {
        // Both control and JSON pass-through share this simulated head.
        if (motionOwner && motionOwner != peer)
            return false;
        if (frame.size() != 7 || quint8(frame[0]) != 0xff || frame[2] != 0)
            return false;
        quint8 sum = 0;
        for (int i = 1; i <= 5; ++i)
            sum += quint8(frame[i]);
        if (sum != quint8(frame[6]))
            return false;
        const int op = quint8(frame[3]), n = number(frame, 4);
        if (motionOwner && (op == 3 || op == 5 || op == 7) && n != scratchPreset)
            return false;
        if (!op || op == 0x60) {
            stop();
        } else if (op == 3 && n) {
            presets[n] = pose;
            presets[n].stop();
        } else if (op == 5 && n) {
            presets.remove(n);
        } else if (op == 7 && presets.contains(n)) {
            stop();
            pose = presets.value(n);
        } else if (op == 0x4b && n < 36000) {
            stop();
            pose.heading = n;
        } else if (op == 0x4d && (n <= 9000 || (n >= 27000 && n <= 36000))) {
            stop();
            pose.pitch = n <= 9000 ? -n : 36000 - n;
        } else if (op == 0x5f && n) {
            stop();
            pose.ratio = n;
        } else if (op == 0xa1 || op == 0xa3) {
            moving = peer;
            (op == 0xa1 ? pose.dx : pose.dy) = (op == 0xa1 ? -1 : 1) * qint16(n) / 10;
        } else if (!(op & ~0x1e) || op == 0x20 || op == 0x40) {
            moving = peer;
            pose.dx = ((op & 2) ? 1 : (op & 4) ? -1 : 0) * quint8(frame.at(4)) * 4;
            pose.dy = ((op & 8) ? 1 : (op & 16) ? -1 : 0) * quint8(frame.at(5)) * 4;
            pose.dz = op == 0x20 ? 20 : op == 0x40 ? -20 : 0;
        } else {
            return false;
        }
        return true;
    }

    QJsonObject position() const {
        auto report = zoom;
        report["PTZInfoH"] = pose.heading / 100.;
        report["PTZInfoV"] = pose.pitch / 100.;
        report["ZoomInfo"] = pose.ratio / 100.;
        return report;
    }

    bool modify(int code, const QByteArray &body) {
        const int query = writes.value(code);
        if (!query)
            return false; // In particular, no firmware, passwords, network changes, restart or callbacks.
        auto next = status() + body;
        if (query == 0x0B09) {
            if (body.size() != 9 || !QList<int>{0, 2, 3, 4, 5, 6}.contains(body.at(0)))
                return false;
            next.resize(2);
        } else if (query == 0x0D08) {
            if (body.size() != 5 || body.back() != 1)
                return false;
            next = QByteArray::fromHex("0001") + body.left(4) + char(0);
        } else if (query == 0x0B1E) {
            if (body.size() != 1 || body.front() < 1 || body.front() > 8)
                return false;
            // In this dual-camera profile 01 / 02 switch bands. Other
            // selections leave the high nibble intact.
            const int old = quint8(values.value(query).at(1)), n = body.front();
            next[1] = char(n < 3 ? (n << 4) | (old & 15) : (old & 240) | n);
        }
        if (next.size() != values.value(query).size())
            return false;
        if (query != 0x0B17 && !CameraWire::decode(query, next, 5).writable())
            return false;
        values[query] = next;
        if (query == 0x0B1E)
            mirrorPreset();
        if (query == 0x0B09)
            image["WorkMode"] = QList<int>{0, 0, 1, 2, 3, 4, 3}.at(quint8(next.at(1)));
        if (query == 0x0B20)
            image["PipShow"] = next.at(1) == 16 ? 4 : int(next.at(1));
        return true;
    }

    QByteArray control(Peer *peer, int code, const QByteArray &body) {
        const bool query = values.contains(code);
        if (query) {
            if (body != factory::readBody(code))
                return encode(code, status(3));
            // Version/model-only queries are never sent telemetry.
            if (code != 0x0E05 && code != 0x0B1E)
                peer->online = true;
            emit q->message(QString("8888 · 读取 %1").arg(CameraWire::commandName(code)));
            return encode(code, values.value(code));
        }
        if (code == 0x0A01 || code == 0x0A02 || code == 0x0A03) {
            // This is a simulated acknowledgement, not an identity check.
            peer->online = code != 0x0A02;
            return encode(code, status());
        }
        const bool accepted = !reject && (code == 0x0D0C ? panTilt(peer, body.mid(1)) : modify(code, body));
        if (code == 0x0D0C)
            emit q->motionReceived(body, accepted);
        emit q->message(QString("8888 · %1 %2").arg(CameraWire::hex(code, 4),
                                                     accepted ? "已更新模拟值" : "拒绝写入或不支持"));
        return encode(code, status(accepted ? 0 : 3));
    }

    bool change(Peer *peer, int type, const QJsonObject &obj) {
        const auto kind = obj.value("ControlType").toString();
        if (type == 9 && kind == "ImageUpload") {
            const int option = obj.value("Upload").toInt(-1);
            if (option != 0 && option != 1)
                return false;
            peer->subscribed = option == 1;
        } else if (type == 13 && kind == "48MTofu7Setting") {
            if (obj.size() < 2)
                return false;
            auto next = settings;
            for (auto it = obj.begin(); it != obj.end(); ++it) {
                if (it.key() == "ControlType")
                    continue;
                const auto key = it.key();
                const auto v = it.value();
                if (!settings.contains(key) || settings.value(key).type() != v.type() ||
                    key.startsWith("Control") || key == "HavePtAngle" ||
                    (v.isString() && CameraWire::canonical(v.toString()).isEmpty()) ||
                    (key == "PtBaudRate" && v.toInt(-1) != 0 && v.toInt(-1) != 1) ||
                    (key == "Tofu6ExpectedSize" && v.toInt() <= 0))
                    return false;
                next.insert(key, v);
            }
            settings = next;
        } else if (type == 3 && kind == "SerialControl" && obj.value("SerialType") == "PELCO_D") {
            const auto serial = obj.value("SerialData").toObject();
            const auto hex = serial.value("Data").toString().toLatin1();
            const auto frame = QByteArray::fromHex(hex);
            return serial.value("Lens").toInt() == 7 && frame.toHex().toUpper() == hex && panTilt(peer, frame);
        } else if (type == 3 && kind == "SetWorkMode") {
            const int mode = obj.value("SetWorkMode").toInt(-1);
            if (mode < 0 || mode > 4)
                return false;
            image["WorkMode"] = mode;
            values[0x0B09][1] = char(QList<int>{0, 2, 3, 6, 5}.at(mode));
        } else if (type == 7 && kind == "PipShowSetting") {
            const int pip = obj.value("PipShow").toInt(-1);
            if ((pip < 0 || pip > 3) && pip != 16)
                return false;
            image["PipShow"] = pip == 16 ? 4 : pip;
            values[0x0B20][1] = char(pip);
        } else if (type == 8 && kind == "ModelSetting") {
            const int n = obj.value("Model").toInt(-1);
            if (n < 0 || n > 6)
                return false;
            auto &selection = values[0x0B1E];
            const auto old = quint8(selection.at(1));
            selection[1] = char(n < 2 ? ((n == 0 ? 0x20 : 0x10) | (old & 15)) : ((old & 0xf0) | (n + 1)));
            mirrorPreset();
        } else if (type == 15 && kind == "SetIgnoreArea") {
            const auto area = obj.value("IgnoreArea");
            if (area.isArray() && area.toArray().size() <= 128)
                zones = area.toArray();
            else if (area.toObject().value("AreaItem").toInt(-1) == 0)
                zones = {};
            else
                return false;
        } else if (type == 0x20 && kind == "SetLatlng") {
            for (const auto field : {"Latitude", "Longitude"}) {
                const auto value = obj.value(field).toString();
                if (value.isEmpty() || value.size() > 16)
                    return false;
            }
            for (const auto field : {"Latitude", "Longitude"})
                zoom.insert(field, obj.value(field));
        } else if (type == 0x21 && kind == "SetMinFocalLength") {
            auto next = focal;
            for (const auto field : {"MinVisFL", "MinIRFL"}) {
                if (!obj.contains(field))
                    continue;
                if (obj.value(field).toDouble(-1) < 0)
                    return false;
                next.insert(field, obj.value(field));
            }
            focal = next;
        } else {
            return false;
        }
        return true;
    }

    // Fixtures for the inquiry examples in ProtocolPanel. Responses stay
    // on the requesting loopback peer. A channel ACK alone is not a reply.
    QByteArray demoSerial(const QJsonObject &obj) const {
        if (obj.size() != 3 || obj.value("ControlType") != "SerialControl")
            return {};
        const auto kind = obj.value("SerialType").toString();
        const auto serial = obj.value("SerialData").toObject();
        const auto hex = serial.value("Data").toString().toUpper();
        if (serial.size() != 2 || serial.value("Lens").toInt(-1) * 2LL != hex.size())
            return {};
        QByteArray reply;
        if (kind == "PELCO_D" && (hex == "FF010051000052" || hex == "FF010053000054")) {
            const bool pan = hex == "FF010051000052";
            reply = QByteArray::fromHex(pan ? "ff010059" : "ff01005b");
            reply += CameraWire::be16(pan ? pose.heading : (36000 - pose.pitch) % 36000);
            quint8 sum = 0;
            for (int i = 1; i < reply.size(); ++i)
                sum += quint8(reply[i]);
            reply.append(char(sum));
        } else if ((kind == "VISCA" || kind == "VISCAIR") && hex == "81090447FF") {
            // Distinguishable synthetic lens positions, not calibrated zoom values.
            reply = QByteArray::fromHex(kind == "VISCA" ? "905001020304ff" : "905000050607ff");
        } else {
            return {};
        }
        const QJsonObject bytes{{"Lens", int(reply.size())}, {"Data", QString::fromLatin1(reply.toHex().toUpper())}};
        return request(3, {{"ControlType", "SerialControl"}, {"SerialType", kind}, {"SerialData", bytes}});
    }

    QByteArray data(Peer *peer, int type, const QJsonObject &obj) {
        if (type == 17 && obj.isEmpty())
            return request(18);
        if (obj.isEmpty() || type == 16)
            emit q->message(QString("8089 · 读取 0x%1").arg(CameraWire::hex(type)));
        if (type == 16 && obj.value("ControlType") == "TargetCount")
            return history(obj);
        if (obj.isEmpty()) {
            switch (type) {
            case 5:
                return request(5, image) + request(5, position());
            case 12:
                return request(12, settings);
            case 14:
                return request(14, {{"ControlType", "GetIgnoreArea"}, {"IgnoreArea", zones}});
            case 0x22:
                return request(type, focal);
            default:
                return ack(false);
            }
        }
        if (type == 3) {
            const auto reply = demoSerial(obj);
            if (!reply.isEmpty()) {
                emit q->message("8089 · 串口只读查询 · 模拟回报");
                return ack(true) + reply;
            }
        }
        const bool accepted = !reject && change(peer, type, obj);
        emit q->message(QString("8089 · 0x%1 %2").arg(CameraWire::hex(type),
                                                      accepted ? "已更新模拟值" : "拒绝写入或不支持"));
        return ack(accepted);
    }

    void consume(Peer *peer) {
        auto &input = peer->input;
        input += peer->socket->readAll();
        while (peers.contains(peer) && input.size() >= (peer->control ? 9 : 7)) {
            const int header = peer->control ? 9 : 7;
            const auto length = peer->control ? quint32(number(input, 7)) :
                                                qFromBigEndian<quint32>(input.constData() + 3);
            if (length > 65535 || number(input, 0) != (peer->control ? 0xeb90 : 0xec91))
                return peer->socket->abort();
            const int total = int(length) + (peer->control ? 12 : 7);
            if (input.size() < total)
                return;
            const auto packet = input.left(total);
            input.remove(0, total);
            if (silent)
                continue;
            const auto body = packet.mid(header, length);
            if (peer->control) {
                const int code = number(packet, 5);
                if (encode(code, body) != packet)
                    return peer->socket->abort();
                peer->transmit(control(peer, code, body), fragment);
            } else {
                const auto obj = QJsonDocument::fromJson(body).object();
                if (!body.isEmpty() && obj.isEmpty())
                    return peer->socket->abort();
                peer->transmit(data(peer, quint8(packet.at(2)), obj), fragment);
            }
        }
    }

    void tick() {
        if (silent || peers.isEmpty())
            return;
        ++index;
        pose.advance();
        QByteArray frames;
        const auto clients = peers;
        for (auto peer : clients) {
            if (peer->control) {
                if (peer->online && (moving || index % 2 == 0))
                    peer->transmit(pose.report(), fragment);
            } else if (streaming) {
                if (frames.isEmpty()) {
                    const Card card(index, pose);
                    if (card.jpeg.isEmpty())
                        return;
                    frames = request(5, position()) + card.stream(index, image.value("WorkMode").toInt());
                }
                peer->transmit(frames, fragment);
            }
        }
    }
};

SimDevice::SimDevice(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(this)) {}
SimDevice::~SimDevice() = default;

bool SimDevice::start() {
    if (d->timer.isActive())
        return true;
    if (Card(0).jpeg.isEmpty()) {
        emit message("模拟图像不可用，请检查 Qt JPEG 插件。");
        return false;
    }
    if (!d->device.listen(QHostAddress::LocalHost, 0) || !d->tofuServer.listen(QHostAddress::LocalHost, 0)) {
        d->device.close();
        d->tofuServer.close();
        emit message("无法在本机启动模拟端口。");
        return false;
    }
    d->timer.start(500);
    return true;
}

quint16 SimDevice::devicePort() const { return d->device.serverPort(); }
quint16 SimDevice::tofuPort() const { return d->tofuServer.serverPort(); }
bool SimDevice::motionActive() const {
    return d->moving || d->pose.dx || d->pose.dy || d->pose.dz;
}
bool SimDevice::reserveMotion(quint16 clientPort, int &sparePreset) {
    sparePreset = 0;
    if (!clientPort || d->motionOwner || motionActive())
        return false;
    for (auto *peer : std::as_const(d->peers)) {
        if (peer->control && peer->online && peer->socket->peerPort() == clientPort &&
            peer->socket->state() == QAbstractSocket::ConnectedState) {
            d->motionOwner = peer;
            d->savedPose = d->pose;
            for (int n = 1; n <= 65535; ++n)
                if (!d->presets.contains(n)) {
                    sparePreset = d->scratchPreset = n;
                    break;
                }
            return true;
        }
    }
    return false;
}
void SimDevice::setSilent(bool enabled) {
    if (enabled)
        d->stop();
    d->silent = enabled;
}
void SimDevice::setFragmented(bool enabled) { d->fragment = enabled; }
void SimDevice::setRejectWrites(bool enabled) {
    if (enabled)
        d->stop();
    d->reject = enabled;
}
void SimDevice::setStreaming(bool enabled) { d->streaming = enabled; }

void SimDevice::dropClients() {
    const auto clients = d->peers;
    for (auto peer : clients)
        peer->socket->abort();
}

void SimDevice::sendAlarm() {
    if (d->silent)
        return;
    const auto jpeg = Card(d->index, d->pose).snapshot();
    const auto clients = d->peers;
    int pictures = 0, events = 0;
    for (auto peer : clients) {
        if (peer->control && peer->online) {
            peer->transmit(encode(0x0C01, status()), d->fragment);
            ++events;
        } else if (!peer->control && peer->subscribed) {
            peer->transmit(jpeg, d->fragment);
            ++pictures;
        }
    }
    emit message(QString("模拟告警 · 事件 %1，已订阅告警图的连接 %2").arg(events).arg(pictures));
}
