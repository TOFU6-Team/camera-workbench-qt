#include "simulation/Isolation.h"
#include "FirmwareTransfer.h"
#include "device/DeviceWire.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QtEndian>
#include <limits>
#include <algorithm>

namespace tofu {
namespace {
constexpr int Header = 8, CallbackPort = 5555;

// Firmware download frames use a 32-bit opcode and a 32-bit sequence number,
// both big endian. An exact multiple of the block size requires an empty final DATA.
QByteArray dataFrame(quint32 number, const QByteArray &chunk) {
    QByteArray body(Header, 0);
    qToBigEndian<quint32>(3, body.data());
    qToBigEndian<quint32>(number, body.data() + 4);
    return body + chunk;
}
QByteArray offer(const QByteArray &name, const QByteArray &ip, quint16 port) {
    return char(ip.size()) + ip + char(name.size()) + name + CameraWire::be16(port);
}
} // namespace

QString FirmwareTransfer::check(const File &file) {
    const QFileInfo info(file.path);
    if (!info.isFile() || info.isSymLink())
        return "请选择常规文件";
    if (file.tableKind) {
        if (file.tableKind < 1 || file.tableKind > 5 || info.fileName() != "table.db" ||
            (file.blockSize != 512 && file.blockSize != 1024))
            return "倍率表文件或传输选项无效";
    } else if (info.suffix().compare("dev", Qt::CaseInsensitive) != 0 ||
               (file.blockSize != 1024 && file.blockSize != 512))
        return "请选择常规 .dev 固件文件";
    const auto name = info.fileName().toLatin1();
    if (name.isEmpty() || name.size() > 255 || QString::fromLatin1(name) != info.fileName() ||
        name.contains('\\') || name.contains(':') || name.startsWith('.') || name.contains("..") ||
        std::any_of(name.begin(), name.end(),
                    [](unsigned char c) { return c < 32 || (c >= 127 && c <= 159); }))
        return "原版传输需要 1–255 字节的 Latin-1 文件名，请核对名称";
    if (!info.isReadable() || file.size < 1)
        return "文件为空或不可读";
    if (info.size() != file.size || info.lastModified() != file.modified)
        return "文件在确认期间已变化，请重新选择";
    if (file.size / file.blockSize >= std::numeric_limits<int>::max())
        return "文件超出原版分块序号范围";
    return {};
}

QStringList FirmwareTransfer::interfaces(const QString &ip) {
    const QHostAddress target(ip);
    if (target == QHostAddress::LocalHost)
        return {"127.0.0.1"};
    if (CameraWire::canonical(ip) != ip || target.isNull() || target.isLoopback())
        return {};
    QStringList choices;
    for (const auto &iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack))
            continue;
        for (const auto &entry : iface.addressEntries()) {
            const auto address = entry.ip();
            if (address == target)
                return {};
            if (address.protocol() != QAbstractSocket::IPv4Protocol || address.isLoopback() ||
                address.isNull() || address == QHostAddress::AnyIPv4)
                continue;
            if (entry.prefixLength() > 0 && target.isInSubnet(address, entry.prefixLength()))
                choices.prepend(address.toString());
            else
                choices.append(address.toString());
        }
    }
    choices.removeDuplicates();
    return choices;
}

struct FirmwareTransfer::Run : QObject {
    explicit Run(FirmwareTransfer *owner) : transfer(owner) {
        listener.setProxy(QNetworkProxy::NoProxy);
        receiver.setProxy(QNetworkProxy::NoProxy);
        deadline.setSingleShot(true);
        deadline.setInterval(15000);
        connect(&deadline, &QTimer::timeout, this, [this] {
            fail(waitingEnd ? "未收到设备升级结果，请现场核实" : "等待设备请求超时，已停止文件传输");
        });
        connect(&listener, &QTcpServer::newConnection, this, [this] { accept(); });
        connect(&receiver, &QTcpSocket::connected, this, [this] {
            accept();
            receiver.write("R", 1);
        });
        connect(&receiver, &QTcpSocket::readyRead, this, [this] { receiveData(); });
        connect(&receiver, &QTcpSocket::errorOccurred, this, [this] { fail("模拟设备连接中断"); });
    }
    FirmwareTransfer *transfer;
    QTcpServer listener;
    QTcpSocket receiver;
    QTcpSocket *sender = nullptr;
    QTimer deadline;
    QFile input;
    QCryptographicHash source{QCryptographicHash::Sha256}, received{QCryptographicHash::Sha256};
    qint64 size = 0, bytes = 0, receivedBytes = 0;
    QDateTime modified;
    QHostAddress host, local;
    int sent = 0, blocks = 0, lastProgress = -1;
    int blockSize = 1024, beginCode = 0x0E02, endCode = 0x0E03;
    bool mock = false, started = false, ending = false, waitingEnd = false, stopped = false;

    void fail(const QString &message) {
        if (!stopped)
            transfer->finish(message);
    }
    void close() {
        stopped = true;
        deadline.stop();
        listener.close();
        receiver.abort();
        if (sender)
            sender->abort();
        input.close();
    }

    void start(const File &file, const QString &target, const QString &address, bool simulation) {
        if (isolation::simulated() && !simulation)
            return fail(isolation::notice());
        const auto problem = check(file);
        if (!problem.isEmpty())
            return fail(problem);
        if (!interfaces(target).contains(address))
            return fail("所选本机接口已不可用");
        blockSize = file.blockSize;
        if (file.tableKind) {
            beginCode = 0x0D0F;
            endCode = 0x0D10;
        }
        mock = simulation;
        host.setAddress(target);
        local.setAddress(address);
        modified = file.modified;
        size = file.size;
        input.setFileName(file.path);
        if (!input.open(QIODevice::ReadOnly) || input.isSequential() || input.size() != size ||
            QFileInfo(input).lastModified() != modified)
            return fail("文件已变化或无法读取");
        if (!listener.listen(local, mock ? 0 : CallbackPort))
            return fail("无法在所选接口监听回传端口，请检查端口是否被占用");
        deadline.start();
        const auto name = QFileInfo(input).fileName().toLatin1();
        auto offerBytes = offer(name, address.toLatin1(), listener.serverPort());
        if (file.tableKind)
            offerBytes += char(file.tableKind);
        if (!mock) {
            emit transfer->command(beginCode, offerBytes);
            return;
        }
        // Decode the simulated control offer separately from the DATA stream.
        const auto frame = CameraWire::encode(beginCode, offerBytes);
        const auto body = frame.mid(9, frame.size() - 12);
        if (frame.mid(5, 2) != CameraWire::be16(beginCode) ||
            body.size() != name.size() + (file.tableKind ? 14 : 13) ||
            quint8(body[0]) != 9 || body.mid(1, 9) != "127.0.0.1" || quint8(body[10]) != name.size() ||
            body.mid(11, name.size()) != name ||
            qFromBigEndian<quint16>(body.constData() + 11 + name.size()) != listener.serverPort() ||
            (file.tableKind && quint8(body.back()) != file.tableKind))
            return fail("升级请求格式错误");
        started = true;
        receiver.connectToHost(QHostAddress::LocalHost, listener.serverPort());
    }
    void accept() {
        // On macOS newConnection may precede the client-side connected signal.
        if (stopped || (mock && receiver.state() != QAbstractSocket::ConnectedState))
            return;
        while (auto *client = listener.nextPendingConnection()) {
            if (sender || client->peerAddress() != host || client->localAddress() != local ||
                (mock && client->peerPort() != receiver.localPort())) {
                client->abort();
                client->deleteLater();
                continue;
            }
            sender = client;
            listener.close();
            sender->setReadBufferSize(4097);
            connect(sender, &QTcpSocket::readyRead, this, [this] { sendBlock(); });
            connect(sender, &QTcpSocket::disconnected, this, [this] {
                if (!waitingEnd)
                    fail("设备已中断传输");
            });
            sendBlock();
            return;
        }
    }
    void sendBlock() {
        if (stopped || !started || waitingEnd || !sender || !sender->bytesAvailable())
            return;
        // The original advances on each read, discarding the bytes. The emulator
        // deliberately uses a one-byte local trigger, not an inferred vendor ACK.
        const auto request = sender->readAll();
        if (request.size() > 4096 || (mock && (request != "R" || sent != blocks)) || sender->bytesToWrite())
            return fail("分块请求顺序异常，已停止传输");
        deadline.start();
        if (ending) {
            if (bytes != size || input.size() != size || QFileInfo(input).lastModified() != modified)
                return fail("传输期间文件已变化");
            if (mock && (receivedBytes != bytes || source.result() != received.result()))
                return fail("仿真接收的字节数或摘要与发送端不符");
            if (mock)
                return transfer->finish({});
            waitingEnd = true;
            deadline.start(endCode == 0x0D10 ? 62000 : 180000);
            sender->disconnectFromHost();
            input.close();
            if (endCode == 0x0D10) {
                QTimer::singleShot(200, Qt::PreciseTimer, this, [this] {
                    if (!stopped)
                        emit transfer->command(endCode, {});
                });
            } else
                emit transfer->command(endCode, {});
            return;
        }
        const auto chunk = input.read(blockSize);
        if (input.error() != QFileDevice::NoError || input.size() != size ||
            chunk.size() != qMin<qint64>(blockSize, size - bytes))
            return fail("传输期间文件已变化或读取失败");
        ending = chunk.size() < blockSize;
        source.addData(chunk);
        const auto packet = dataFrame(++sent, chunk);
        if (sender->write(packet) != packet.size())
            return fail("文件写入连接失败");
        bytes += chunk.size();
        const int percent = int(bytes * 100 / size);
        if (percent != lastProgress) {
            lastProgress = percent;
            emit transfer->progress(percent);
        }
    }
    void receiveData() {
        if (stopped)
            return;
        const qint64 count = qMin<qint64>(blockSize, size - receivedBytes);
        if (receiver.bytesAvailable() < Header + count)
            return;
        const auto packet = receiver.read(Header + count);
        if (packet.size() != Header + count || packet.left(4) != QByteArray::fromHex("00000003") ||
            qFromBigEndian<quint32>(packet.constData() + 4) != quint32(blocks + 1))
            return fail("模拟设备拒绝了分块");
        ++blocks;
        received.addData(packet.mid(Header));
        receivedBytes += count;
        receiver.write("R", 1);
    }
};

FirmwareTransfer::FirmwareTransfer(QObject *parent) : QObject(parent) {
}
FirmwareTransfer::~FirmwareTransfer() {
    if (run)
        run->close();
}
bool FirmwareTransfer::active() const {
    return bool(run);
}
bool FirmwareTransfer::awaitingInstall() const {
    return run && run->waitingEnd;
}
void FirmwareTransfer::simulate(const File &file) {
    if (run)
        return;
    run = std::make_unique<Run>(this);
    run->start(file, "127.0.0.1", "127.0.0.1", true);
}
void FirmwareTransfer::start(const File &file, const QString &target, const QString &address) {
    if (run)
        return;
    run = std::make_unique<Run>(this);
    run->start(file, target, address, false);
}
void FirmwareTransfer::result(int code, const QString &issue) {
    if (!run || run->mock || code != (run->waitingEnd ? run->endCode : run->beginCode) ||
        (run->started && !run->waitingEnd))
        return;
    if (!issue.isEmpty())
        return finish(issue);
    if (run->waitingEnd)
        return finish({});
    run->started = true;
    run->sendBlock();
}
void FirmwareTransfer::cancel(const QString &issue) {
    if (run)
        finish(issue);
}
void FirmwareTransfer::finish(const QString &issue) {
    auto *last = run.release();
    last->close();
    last->setParent(this);
    last->deleteLater();
    emit finished(issue, last->bytes, last->sent, last->source.result().toHex());
}
} // namespace tofu
