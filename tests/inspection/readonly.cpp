#include "desk/ConsoleStyle.h"
#include "device/DeviceWire.h"
#include "inspection/ReadOnlyWindow.h"
#include "simulation/Isolation.h"
#include <QNetworkProxy>
#include <QTcpServer>
#include <QtWidgets>

#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr; return 1; } } while (false)

namespace {
template<class Check> bool waitFor(Check check) {
    QElapsedTimer clock;
    clock.start();
    while (!check() && clock.elapsed() < 6000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
    return check();
}

bool request(QTcpSocket *peer, int code) {
    return peer && peer->peerAddress() == QHostAddress::LocalHost &&
           waitFor([&] { return peer->bytesAvailable() >= 12; }) &&
           peer->readAll() == CameraWire::encode(code);
}

bool ended(QTcpSocket *peer, QTcpServer &server) {
    return waitFor([&] { return peer->state() == QAbstractSocket::UnconnectedState; }) &&
           !peer->bytesAvailable() && !server.hasPendingConnections();
}

bool exportReport(QPushButton *save, QFile &file) {
    QTimer poll;
    QElapsedTimer clock;
    clock.start();
    bool chosen = false;
    QObject::connect(&poll, &QTimer::timeout, &poll, [&] {
        if (clock.elapsed() > 6000)
            qFatal("Timed out saving inspection report");
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!dialog || !dialog->isVisible() || chosen)
            return;
        auto *field = dialog->findChild<QLineEdit *>("fileNameEdit");
        if (!field || dialog->acceptMode() != QFileDialog::AcceptSave)
            qFatal("Missing save field");
        field->setText(QDir::toNativeSeparators(file.fileName()));
        chosen = true;
        QMetaObject::invokeMethod(dialog, "accept");
    });
    poll.start(25);
    save->click();
    poll.stop();
    return chosen && file.open(QIODevice::ReadOnly);
}
} // namespace

int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir temp;
    CHECK(temp.isValid());
    app.setOrganizationName("TofuTests");
    app.setApplicationName("FirstInspection");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();

    using State = ReadOnlyProbe::State;
    ReadOnlyProbe device;
    // Validate only. Never call start() with a non-loopback destination.
    CHECK(device.accepts("192.0.2.37"));
    for (const auto *bad : {"", "localhost", "::1", "127.0.0.1", "0.0.0.0", "1.2.3.4:8888", "1.2.3.4/24",
                            "01.2.3.4", " 1.2.3.4", "1.2.3.256", "224.0.0.1", "255.255.255.255"})
        CHECK(!device.accepts(bad));
    CHECK(!ReadOnlyProbe(quint16(0)).accepts("127.0.0.1"));
    {
        ReadOnlyWindow untouched;
        untouched.show();
        QApplication::processEvents();
        auto *address = untouched.findChild<QLineEdit *>("readOnlyIp");
        auto *query = untouched.findChild<QPushButton *>("readOnlyStart");
        auto *cancel = untouched.findChild<QPushButton *>("readOnlyCancel");
        CHECK(address && query && cancel && address->text().isEmpty() && !address->isReadOnly());
        CHECK(!query->isEnabled() && !cancel->isEnabled());
        address->setText("localhost");
        CHECK(!query->isEnabled() && !cancel->isEnabled());
        untouched.close();
    }

    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    const quint16 port = server.serverPort();
    const quint16 other = port == 10000 ? 10001 : 10000;
    CHECK(isolation::enterSimulation(port, other));
    CHECK(!device.accepts("192.0.2.37") && !ReadOnlyProbe(other).accepts("127.0.0.1"));

    ReadOnlyWindow window(port);
    window.show();
    QApplication::processEvents();
    auto *address = window.findChild<QLineEdit *>("readOnlyIp");
    auto *start = window.findChild<QPushButton *>("readOnlyStart");
    auto *stop = window.findChild<QPushButton *>("readOnlyCancel");
    auto *save = window.findChild<QPushButton *>("readOnlyExport");
    auto value = [&](int index) {
        return window.findChild<QLabel *>("readOnlyValue" + QString::number(index))->text();
    };
    auto accept = [&]() -> QTcpSocket * {
        return waitFor([&] { return server.hasPendingConnections(); }) ? server.nextPendingConnection() : nullptr;
    };
    CHECK(address && start && stop && save && address->isReadOnly() && address->text() == "127.0.0.1");
    CHECK(start->isEnabled() && !stop->isEnabled() && !save->isEnabled() && !server.hasPendingConnections());
    start->click();
    CHECK(!start->isEnabled() && stop->isEnabled());
    auto *peer = accept();
    CHECK(request(peer, 0x0E05));
    const auto version = CameraWire::example(0x0E05);
    const auto model = CameraWire::example(0x0B1E);
    const auto event = CameraWire::encode(0x0A03, QByteArray::fromHex("000F"));
    // An unsolicited heartbeat, a fragmented response and a stale partial model
    // frame must not produce extra requests or be counted as a model response.
    peer->write(event + version.left(5));
    CHECK(waitFor([&] { return peer->bytesToWrite() == 0; }));
    peer->write(version.mid(5) + CameraWire::encode(0x0B1E, QByteArray::fromHex("0011")).left(8));
    CHECK(request(peer, 0x0B1E));
    CHECK(value(2) == "ALG0003" && value(6) == "—");
    peer->write(CameraWire::encode(0x0B1E, QByteArray::fromHex("0011")).mid(8) + event + model);
    CHECK(ended(peer, server) && start->isEnabled() && !stop->isEnabled() && save->isEnabled());
    CHECK(value(6) == "0x25" && value(3) == "DEV0004");
    const auto image = qEnvironmentVariable("TOFU_INSPECTION_CAPTURE");
    if (!image.isEmpty())
        CHECK(window.grab().save(image, "PNG"));
    QFile file(temp.filePath("summary.json"));
    CHECK(exportReport(save, file));
    const auto bytes = file.readAll();
    CHECK(!bytes.contains("127.0.0.1") && !bytes.contains("ALG0003") && !bytes.contains("DEV0004") &&
          !bytes.contains("SW_B002") && !bytes.contains("1.2.3.4") && !bytes.contains("xxxx"));
    const auto report = QJsonDocument::fromJson(bytes).object();
    const QJsonArray expected{"0E05", "0B1E"};
    CHECK(report.value("simulation").toBool() && report.value("outcome") == "complete" &&
          report.value("modelOption").toInt() == 5 && report.value("band").toInt() == 2 &&
          report.value("requests").toArray() == expected);
    for (bool close : {false, true}) {
        start->click();
        peer = accept();
        CHECK(request(peer, 0x0E05));
        CHECK(value(2) == "—" && value(6) == "—" && !save->isEnabled());
        if (close)
            window.close();
        else
            stop->click();
        CHECK(ended(peer, server));
    }

    ReadOnlyProbe probe(port);
    CHECK(!probe.accepts("127.0.0.2") && !probe.accepts("192.0.2.37"));
    const auto begin = [&]() -> QTcpSocket * {
        if (!probe.start("127.0.0.1") || probe.start("127.0.0.1"))
            return nullptr;
        auto *socket = accept();
        return request(socket, 0x0E05) ? socket : nullptr;
    };
    const auto done = [&](State state) {
        return waitFor([&] { return !probe.running(); }) && probe.state() == state && ended(peer, server);
    };

    peer = begin();
    CHECK(peer);
    auto damaged = version;
    damaged[9] ^= 1;
    peer->write(damaged + model);
    CHECK(done(State::Invalid) && probe.versions().isEmpty() && probe.combination() == -1);
    peer = begin();
    CHECK(peer);
    peer->write(CameraWire::encode(0x0E05, QByteArray(1, 3)));
    CHECK(done(State::Denied) && probe.denialCode() == 3);
    peer = begin();
    CHECK(peer);
    peer->write(QByteArray::fromHex("EB900000000E05FFFF"));
    CHECK(done(State::Invalid));
    peer = begin();
    CHECK(peer);
    peer->disconnectFromHost();
    CHECK(done(State::Failed));
    peer = begin();
    CHECK(peer && done(State::Timeout));
    peer = begin();
    CHECK(peer);
    peer->write(version);
    CHECK(request(peer, 0x0B1E));
    probe.cancel();
    CHECK(done(State::Cancelled) && probe.versions().size() == 4 && probe.combination() == -1);
    peer = begin();
    CHECK(peer);
    peer->write(version);
    CHECK(request(peer, 0x0B1E));
    peer->write(CameraWire::encode(0x0B1E, QByteArray(1, 0)));
    CHECK(done(State::Invalid) && probe.versions().size() == 4 && probe.combination() == -1);
    peer = begin();
    CHECK(peer);
    peer->write(version);
    CHECK(request(peer, 0x0B1E));
    peer->write(CameraWire::encode(0x0B1E, QByteArray(1, 7)));
    CHECK(done(State::Denied) && probe.versions().size() == 4 && probe.combination() == -1);
    peer = begin();
    CHECK(peer);
    peer->write(version);
    CHECK(request(peer, 0x0B1E));
    peer->write(CameraWire::encode(0x0B1E, QByteArray::fromHex("00FE")));
    CHECK(done(State::Complete) && probe.combination() == 254);
    qInfo() << "PASS first inspection, fixed read requests, no login/control/retry, malformed or partial replies,"
               " timeout, cancellation, disconnect, stale data, UI and redacted report";
    return 0;
}
