// Exercise both services via the production codecs. No external peers, files, or fixed ports.
#include "simulation/SimDevice.h"
#include "device/DeviceSettings.h"
#include "device/DeviceWire.h"
#include "tofu/Stream.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QNetworkProxy>
#include <QUuid>

#define CHECK(expr) do { if (!(expr)) { qCritical() << "FAIL line" << __LINE__ << #expr; return 1; } } while (0)

namespace {
template <class Check> bool waitFor(Check done, int ms = 3500) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!done() && elapsed.elapsed() < ms) {
        QEventLoop loop;
        QTimer::singleShot(5, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return done();
}
}

int main(int argc, char **argv) {
    using namespace CameraWire;
    using tofu::request;
    QCoreApplication app(argc, argv);
    SimDevice server;
    CHECK(server.start());
    const auto ctrl = server.devicePort(), aux = server.tofuPort();
    CHECK(ctrl && aux && ctrl != aux && server.start() && ctrl == server.devicePort() && aux == server.tofuPort());
    const QString host = "127.0.0.1";
    server.setFragmented(true);
    {
        QTcpSocket socket;
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost(QHostAddress::LocalHost, ctrl);
        CHECK(waitFor([&] { return socket.state() == QAbstractSocket::ConnectedState; }));
        const auto q = encode(0x0E05) + encode(0x0B1E);
        const auto reply = example(0x0E05) + example(0x0B1E);
        socket.write(q.left(4));
        CHECK(!waitFor([&] { return socket.bytesAvailable() > 0; }, 60));
        socket.write(q.mid(4));
        CHECK(waitFor([&] { return socket.bytesAvailable() >= reply.size(); }) && socket.readAll() == reply);
        auto bad = encode(0x0B0A, pack(0x0B09, {}, {0, 0, 0, 0, 0}));
        bad[bad.size() - 3] ^= 1;
        socket.write(bad);
        CHECK(waitFor([&] { return socket.state() == QAbstractSocket::UnconnectedState; }));
    }
    Session session;
    int alarm = 0;
    QHash<int, QByteArray> responses;
    QHash<int, QString> failures;
    QObject::connect(&session, &Session::response, &session,
                     [&](int code, const QByteArray &payload, const QString &why, const QByteArray &) {
        if (code == 0x0C01)
            ++alarm;
        if (!why.isEmpty())
            failures.insert(code, why);
        responses.insert(code, payload);
    });
    session.start(host, ctrl, loginPayload(host, "demo", QUuid::createUuid().toString()), true);
    CHECK(waitFor([&] { return session.idle(); }) && failures.isEmpty());
    for (auto cmd : catalog())
        CHECK(session.request(cmd.code, cmd.code == 0x0D08 ? QByteArray(1, 1) : QByteArray{}));
    CHECK(waitFor([&] { return session.idle(); }) && failures.isEmpty());
    for (auto cmd : catalog()) {
        const auto p = responses.value(cmd.code);
        CHECK(!p.isEmpty() && (cmd.length <= 0 || p.size() == cmd.length));
    }
    CHECK(responses.value(0x0B09) == QByteArray::fromHex("0002"));
    const auto switchMode = [&](int mode) {
        return session.request(0x0B0A, pack(0x0B09, {}, {mode, 0, 0, 0, 0})) &&
               session.request(0x0B09) && waitFor([&] { return session.idle(); });
    };
    CHECK(switchMode(3) && responses.value(0x0B09) == QByteArray::fromHex("0003"));
    server.setRejectWrites(true);
    CHECK(switchMode(0) && failures.contains(0x0B0A) && responses.value(0x0B09) == QByteArray::fromHex("0003"));
    failures.clear();
    server.setRejectWrites(false);
    CHECK(session.request(0x0B1F, QByteArray(1, 1)) && session.request(0x0B1E));
    CHECK(waitFor([&] { return session.idle(); }) && responses.value(0x0B1E) == QByteArray::fromHex("0015"));

    QTcpSocket data;
    data.setProxy(QNetworkProxy::NoProxy);
    data.connectToHost(QHostAddress::LocalHost, aux);
    CHECK(waitFor([&] { return data.state() == QAbstractSocket::ConnectedState; }));
    tofu::Decoder decoder;
    QHash<QString, QJsonObject> reports;
    QList<int> acks;
    int snapshots = 0, pictures = 0;
    bool valid = true;
    decoder.message = [&](const QString &, const QJsonObject &o) {
        reports.insert(o.value("ControlType").toString(), o);
    };
    decoder.ack = [&](int result) { acks.append(result); };
    decoder.picture = [&](const QString &id, const QByteArray &jpeg) {
        const auto ai = reports.value("AIInfo");
        QList<tofu::Target> targets;
        valid &= ai.value("Index").toInteger() == id.toLongLong() && tofu::parseInfo(ai, targets) &&
                 targets.size() == 1 && targets.first().tracked && tofu::inside(tofu::imageSize(jpeg), targets);
        if (valid) {
            const auto color = QImage::fromData(jpeg).pixelColor(targets.first().bounds.center());
            // The example NumPy adapter should detect the target even after JPEG compression.
            valid &= color.red() >= 180 && color.red() - qMax(color.green(), color.blue()) >= 80;
        }
        ++pictures;
    };
    decoder.snapshot = [&](const QByteArray &jpeg) {
        valid &= tofu::imageSize(jpeg) == QSize(480, 270);
        ++snapshots;
    };
    QObject::connect(&data, &QTcpSocket::readyRead, &data, [&] { valid &= decoder.feed(data.readAll()); });
    data.write(request(5) + request(12) + request(14) + request(17));
    CHECK(waitFor([&] { return reports.contains("GetIgnoreArea") && pictures >= 2; }) && valid);
    CHECK(reports.value("ImageSetting").value("WorkMode") == 2);
    CHECK(reports.value("ImageSetting").value("Model") == 14); // thermal, drone
    CHECK(reports.value("48MTofu7Getting").value("Tofu6ExpectedSize") == 48);
    CHECK(session.request(0x0D0C, panoramaHeading(7, 1234, false)) &&
          session.request(0x0D0C, presetCommand(7, Preset::Set, 2)) &&
          session.request(0x0D0C, panoramaHeading(7, 4256, false)));
    CHECK(waitFor([&] { return reports.value("ZoomInfo").value("PTZInfoH") == 42.56; }));
    CHECK(session.request(0x0D0C, presetCommand(7, Preset::Go, 2)));
    CHECK(waitFor([&] { return reports.value("ZoomInfo").value("PTZInfoH") == 12.34; }));
    CHECK(reports.value("ZoomInfo").value("ImageWidthTofu6") == 1920 &&
          reports.value("ZoomInfo").value("ImageHeightTofu6IR") == 512);
    auto serialQuery = [&](const QString &kind, const QString &hex, int size, const QString &expected) {
        acks.clear();
        reports.remove("SerialControl");
        const QJsonObject block{{"Lens", size}, {"Data", hex}};
        data.write(request(3, {{"ControlType", "SerialControl"}, {"SerialType", kind}, {"SerialData", block}}));
        if (expected.isEmpty())
            return waitFor([&] { return !acks.isEmpty(); }) && acks == QList<int>{2} && !reports.contains("SerialControl");
        if (!waitFor([&] { return reports.contains("SerialControl"); }))
            return false;
        const auto reply = reports.value("SerialControl");
        const auto serial = reply.value("SerialData").toObject();
        return acks == QList<int>{0} && reply.value("SerialType") == kind &&
               serial.value("Lens") == 7 && serial.value("Data") == expected;
    };
    CHECK(serialQuery("PELCO_D", "FF010051000052", 7, "FF01005904D230"));
    CHECK(serialQuery("VISCA", "81090447FF", 5, "905001020304FF"));
    CHECK(serialQuery("VISCAIR", "81090447FF", 5, "905000050607FF"));
    CHECK(serialQuery("VISCA", "81090447FF", 4, {}));
    CHECK(serialQuery("VISCA", "81090447FF81090447FF", 10, {}));
    acks.clear();
    CHECK(session.request(0x0D0C, pelco(7, 2, 8)) &&
          waitFor([&] { return reports.value("ZoomInfo").value("PTZInfoH").toDouble() > 12.34; }));
    CHECK(session.request(0x0D0C, pelco(7, 0, 0)) && waitFor([&] { return session.idle(); }));
    CHECK(failures.isEmpty());
    server.setStreaming(false);
    auto change = [](int n) {
        return request(13, {{"ControlType", "48MTofu7Setting"}, {"Tofu6ExpectedSize", n}}) + request(12);
    };
    const auto update = change(49);
    reports.remove("48MTofu7Getting");
    data.write(update.left(12));
    CHECK(!waitFor([&] { return !acks.isEmpty(); }, 60));
    data.write(update.mid(12));
    CHECK(waitFor([&] { return reports.contains("48MTofu7Getting"); }) && acks == QList<int>{0});
    acks.clear();
    CHECK(reports.value("48MTofu7Getting").value("Tofu6ExpectedSize") == 49);
    server.setRejectWrites(true);
    reports.remove("48MTofu7Getting");
    data.write(change(50));
    CHECK(waitFor([&] { return reports.contains("48MTofu7Getting"); }) && acks == QList<int>{2});
    acks.clear();
    CHECK(reports.value("48MTofu7Getting").value("Tofu6ExpectedSize") == 49);
    server.setRejectWrites(false);
    data.write(request(7, {{"ControlType", "PipShowSetting"}, {"PipShow", 2}}) + request(5));
    CHECK(waitFor([&] { return reports.value("ImageSetting").value("PipShow") == 2; }));
    CHECK(acks == QList<int>{0});
    acks.clear();
    data.write(request(7, {{"ControlType", "PipShowSetting"}, {"PipShow", 16}}) +
               request(8, {{"ControlType", "ModelSetting"}, {"Model", 6}}) + request(5));
    CHECK(waitFor([&] { return reports.value("ImageSetting").value("Model") == 16; }));
    CHECK(reports.value("ImageSetting").value("PipShow") == 4 && acks == QList<int>({0, 0}));
    acks.clear();
    auto checkModel = [&](int expected) {
        responses.remove(0x0B1E);
        return session.request(0x0B1E) && waitFor([&] { return session.idle(); }) &&
               responses.value(0x0B1E) == QByteArray(1, 0) + char(expected);
    };
    CHECK(checkModel(0x17)); // 8089 bird preserves thermal band.
    auto choosePreset = [&](int preset, int expected, int ack = 0) {
        reports.remove("ImageSetting");
        data.write(request(8, {{"ControlType", "ModelSetting"}, {"Model", preset}}) + request(5));
        return waitFor([&] { return reports.value("ImageSetting").value("Model") == expected; }) &&
               acks.size() == 1 && acks.takeFirst() == ack;
    };
    CHECK(choosePreset(0, 6) && checkModel(0x27));
    server.setRejectWrites(true);
    CHECK(choosePreset(4, 6, 2) && checkModel(0x27));
    server.setRejectWrites(false);
    for (int n = 2; n <= 6; ++n)
        CHECK(choosePreset(n, n) && checkModel(0x20 + n + 1));
    CHECK(session.request(0x0B1F, QByteArray(1, 3)) && checkModel(0x23));
    reports.remove("ImageSetting");
    data.write(request(5));
    CHECK(waitFor([&] { return reports.value("ImageSetting").value("Model") == 2; }));
    data.write(request(0x21, {{"ControlType", "SetMinFocalLength"}, {"MinVisFL", 3.5}}) +
               request(0x22) + request(0x20, {{"ControlType", "SetLatlng"}, {"Latitude", "23.7654321S"},
                                              {"Longitude", "72.1234567W"}}) + request(5));
    CHECK(waitFor([&] { return reports.value("ZoomInfo").value("Longitude") == "72.1234567W"; }));
    CHECK(reports.value("GetMinFocalLength").value("MinVisFL") == 3.5 && acks == QList<int>({0, 0}));
    acks.clear();
    data.write(request(16, {{"ControlType", "TargetCount"}, {"StartDate", "20260228"}, {"EndDate", "20260301"}}));
    CHECK(waitFor([&] { return reports.contains("TargetCount"); }));
    const auto days = reports.value("TargetCount").value("Content").toArray();
    CHECK(days.size() == 2 && days.first().toObject().value("count").toArray().size() == 24);
    server.sendAlarm();
    CHECK(waitFor([&] { return alarm == 1; }) && !snapshots);
    data.write(request(9, {{"ControlType", "ImageUpload"}, {"Upload", 1}}));
    CHECK(waitFor([&] { return !acks.isEmpty(); }) && acks.takeFirst() == 0);
    server.sendAlarm();
    CHECK(waitFor([&] { return alarm == 2 && snapshots == 1; }) && valid);
    server.setSilent(true);
    CHECK(session.request(0x0B09) && waitFor([&] { return failures.contains(0x0B09); }));
    CHECK(failures.value(0x0B09).contains("超时"));
    server.setSilent(false);
    CHECK(session.idle());
    {
        bool blocked = false;
        int errors = 0, ended = 0;
        QObject observer;
        QObject::connect(&session, &Session::response, &observer,
                         [&](int, const QByteArray &, const QString &issue, const QByteArray &) {
            if (!issue.isEmpty()) {
                ++errors;
                blocked = !session.ready() && !session.idle() && !session.request(0x0E05) &&
                          !session.control(pelco(7, 0, 0));
            }
        });
        QObject::connect(&session, &Session::ended, &observer, [&] { ++ended; });
        server.dropClients();
        CHECK(waitFor([&] { return !session.ready() && data.state() == QAbstractSocket::UnconnectedState; }));
        CHECK(blocked && errors == 1 && ended == 1 && session.retryable());
        qInfo("PASS disconnected session refuses requests during the error callback");
    }
    server.setFragmented(false);
    reports.clear();
    data.connectToHost(QHostAddress::LocalHost, aux);
    CHECK(waitFor([&] { return data.state() == QAbstractSocket::ConnectedState; }));
    data.write(request(12));
    CHECK(waitFor([&] { return reports.contains("48MTofu7Getting"); }));
    CHECK(reports.value("48MTofu7Getting").value("Tofu6ExpectedSize") == 49);
    session.start(host, ctrl, {}, true);
    CHECK(waitFor([&] { return session.idle(); }) && session.request(0x0B09));
    CHECK(waitFor([&] { return session.idle(); }) && responses.value(0x0B09) == QByteArray::fromHex("0003"));
    server.sendAlarm();
    CHECK(waitFor([&] { return alarm == 3; }) && snapshots == 1 && valid && decoder.complete());
    session.close();
    data.abort();
    qInfo() << "PASS virtual camera, both loopback protocols, catalog reads, settings, paired JPEG, alarms,"
               " history, fragmented packets, timeout, rejection and reconnect";
}
