#include "ReadOnlyProbe.h"
#include "device/DeviceWire.h"
#include "simulation/Isolation.h"

#include <QDateTime>
#include <QJsonArray>
#include <QNetworkProxy>

ReadOnlyProbe::ReadOnlyProbe(std::optional<quint16> loopbackPort) : localPort(loopbackPort) {
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.setReadBufferSize(32768);
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, [this] { finish(State::Timeout); });
    connect(&socket, &QTcpSocket::connected, this, [this] { sendQuery(State::Version); });
    connect(&socket, &QTcpSocket::readyRead, this, &ReadOnlyProbe::consume);
    connect(&socket, &QTcpSocket::errorOccurred, this, [this] { finish(State::Failed); });
    connect(&socket, &QTcpSocket::disconnected, this, [this] { finish(State::Failed); });
}

ReadOnlyProbe::~ReadOnlyProbe() {
    current = State::Idle;
    socket.abort();
}

bool ReadOnlyProbe::running() const {
    return current == State::Connecting || current == State::Version || current == State::Model;
}

bool ReadOnlyProbe::accepts(const QString &ip) const {
    if (!isolation::controlAllowed(ip, localPort.value_or(8888)))
        return false;
    if (localPort)
        return *localPort != 0 && ip == "127.0.0.1";
    // Require an unambiguous dotted decimal address. No DNS, CIDR, ports,
    // leading zeroes, unspecified, multicast, loopback or broadcast inputs.
    return !ip.isEmpty() && CameraWire::canonical(ip) == ip && !ip.startsWith("127.") &&
           !ip.endsWith(".255") && !ip.endsWith(".0");
}

void ReadOnlyProbe::reset() {
    current = State::Idle;
    buffer.clear();
    stale = received = requests = 0;
    fields.clear();
    value = denied = -1;
    when.clear();
}

void ReadOnlyProbe::clear() {
    if (running())
        return;
    reset();
    emit changed();
}

bool ReadOnlyProbe::start(const QString &ip) {
    if (running() || !accepts(ip))
        return false;
    reset();
    current = State::Connecting;
    deadline.start(8000);
    const QHostAddress peer = localPort ? QHostAddress(QHostAddress::LocalHost) : QHostAddress(ip);
    socket.connectToHost(peer, localPort.value_or(8888));
    emit changed();
    return true;
}

void ReadOnlyProbe::cancel() {
    finish(State::Cancelled);
}

void ReadOnlyProbe::finish(State outcome) {
    if (!running())
        return;
    deadline.stop();
    current = outcome;
    when = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    socket.abort();
    buffer.clear();
    emit changed();
}

void ReadOnlyProbe::sendQuery(State step) {
    // This is the only write site. Keep the two complete, empty-body frames
    // independent of mutable device commands and of the general encoder.
    QByteArray frame;
    if (current == State::Connecting && step == State::Version && requests == 0)
        frame = QByteArray::fromHex("eb900000000e0500000bfa90");
    else if (current == State::Version && step == State::Model && requests == 1 && fields.size() == 4)
        frame = QByteArray::fromHex("eb900000000b1e000015fa90");
    else
        return finish(State::Failed);
    if (!isolation::controlAllowed(socket.peerAddress().toString(), socket.peerPort()))
        return finish(State::Failed);
    current = step;
    stale = buffer.size();
    deadline.start(2000);
    if (socket.write(frame) != frame.size())
        return finish(State::Failed);
    ++requests;
    emit changed();
}

void ReadOnlyProbe::consume() {
    if (current != State::Version && current != State::Model)
        return;
    const auto bytes = socket.readAll();
    received += bytes.size();
    if (received > 32768)
        return finish(State::Invalid);
    buffer.append(bytes);
    while (running() && buffer.size() >= 9) {
        if (!buffer.startsWith(QByteArray::fromHex("eb90")))
            return finish(State::Invalid);
        const int code = CameraWire::number(buffer, 5);
        const int size = CameraWire::number(buffer, 7) + 12;
        if (size > 32768)
            return finish(State::Invalid);
        if (buffer.size() < size)
            return;
        const auto frame = buffer.left(size);
        buffer.remove(0, size);
        // A previously buffered reply (including the start of a partial one)
        // cannot confirm a request issued after it. Never answer unsolicited data.
        const bool early = stale > 0;
        stale = qMax<qsizetype>(0, stale - size);
        if (early || code != (current == State::Version ? 0x0E05 : 0x0B1E))
            continue;
        const auto report = CameraWire::inspect(frame);
        if (report.contains("issue")) {
            if (report.value("issue").toString().startsWith("设备状态 0x")) {
                denied = quint8(frame.at(9));
                return finish(State::Denied);
            }
            return finish(State::Invalid);
        }
        if (current == State::Version) {
            for (const auto &item : report.value("versions").toArray())
                fields.append(item.toString());
            sendQuery(State::Model);
        } else {
            value = report.value("combination").toInt(-1);
            return finish(value < 0 ? State::Invalid : State::Complete);
        }
    }
}

QJsonObject ReadOnlyProbe::summary() const {
    if (running() || current == State::Idle)
        return {};
    QString outcome;
    switch (current) {
    case State::Complete: outcome = "complete"; break;
    case State::Cancelled: outcome = "cancelled"; break;
    case State::Timeout: outcome = "timeout"; break;
    case State::Failed: outcome = "connection_error"; break;
    case State::Invalid: outcome = "invalid_reply"; break;
    case State::Denied: outcome = "device_error"; break;
    default: return {};
    }
    // Fixed data schema only. No endpoint, device strings, raw frames, account
    // details, paths, or OS-provided messages are copied into this report.
    QJsonArray commands;
    if (requests > 0)
        commands.append("0E05");
    if (requests > 1)
        commands.append("0B1E");
    QJsonObject result{{"schema", "tofu6.read-only.v1"}, {"simulation", localPort.has_value()},
                       {"finishedUTC", when}, {"outcome", outcome}, {"requests", commands},
                       {"versionReplyValid", fields.size() == 4}, {"modelReplyValid", value >= 0}};
    if (denied >= 0)
        result["deviceStatus"] = denied;
    if (value >= 0) {
        result["combination"] = value;
        result["modelOption"] = value & 15;
        result["band"] = value >> 4;
    }
    return result;
}
