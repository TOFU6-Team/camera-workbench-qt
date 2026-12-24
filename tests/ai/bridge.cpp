#include "ai/Inference.h"

#include <QCoreApplication>
#include <QDebug>
#include <QEventLoop>
#include <QTimer>
#include <functional>

namespace {
bool waitFor(const std::function<bool()> &done, int timeout = 5000) {
    if (done())
        return true;
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (done())
            loop.quit();
    });
    QTimer::singleShot(timeout, &loop, &QEventLoop::quit);
    poll.start(5);
    loop.exec();
    return done();
}

void spin(int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().size() != 3)
        return 2;
    const auto python = app.arguments().at(1);
    const auto worker = app.arguments().at(2);
    QImage rgb(3, 2, QImage::Format_RGB888);
    for (int y = 0, n = 1; y < rgb.height(); ++y)
        for (int x = 0; x < rgb.width(); ++x, n += 3)
            rgb.setPixel(x, y, qRgb(n, n + 1, n + 2));

    ai::Inference bridge;
    int started = 0, failed = 0, received = 0;
    QString error, name;
    ai::Result last;
    QObject::connect(&bridge, &ai::Inference::started, &app, [&] { ++started; });
    QObject::connect(&bridge, &ai::Inference::failed, &app, [&](const QString &message) {
        error = message;
        ++failed;
    });
    QObject::connect(&bridge, &ai::Inference::result, &app, [&](const ai::Result &result) {
        last = result;
        ++received;
    });
    const auto begin = [&](const QString &scenario) {
        started = failed = received = 0;
        error.clear();
        name = scenario;
        bridge.start(python, worker, {{"backend", "custom"}, {"task", "obb"}, {"version", scenario}});
    };
    const auto loaded = [&] {
        return waitFor([&] { return started || failed; }) && started == 1 && !failed && bridge.ready();
    };
    const auto rejected = [&] {
        return waitFor([&] { return failed || received; }) && failed == 1 && !received && !error.isEmpty() &&
               !bridge.running() && !bridge.ready();
    };
    const auto bad = [&](const char *step) {
        qWarning() << "Bridge check failed" << name << step << error;
        return 1;
    };

    begin("good");
    if (rgb.bytesPerLine() <= 9 || !bridge.running() || bridge.submit(rgb) || !loaded())
        return bad("startup");
    if (bridge.submit({}) || bridge.submit(QImage(4097, 1, QImage::Format_Mono)) ||
        bridge.submit(QImage(3500, 3000, QImage::Format_Mono)))
        return bad("input bounds");
    if (!bridge.submit(rgb) || bridge.ready() || bridge.submit(rgb) ||
        !waitFor([&] { return received || failed; }) || failed || !bridge.ready() || received != 1 ||
        last.image != rgb || last.id != 1 || last.ms != 7.5 || last.detections.size() != 1)
        return bad("stride, split reply or in-flight guard");
    const auto detection = last.detections.first();
    if (detection.label != "样本" || detection.classId != 7 || detection.score != 0.75 ||
        detection.points.size() != 4 || detection.points.first() != QPointF(-0.5, 1))
        return bad("rotated corners");
    const auto argb = rgb.convertToFormat(QImage::Format_ARGB32);
    if (!bridge.submit(argb) || !waitFor([&] { return received == 2 || failed; }) || failed ||
        last.image != argb || last.id != 2 || !last.detections.isEmpty())
        return bad("color conversion or empty result");

    begin("good");
    bridge.stop(); // Cancel before the process has acknowledged init.
    if (bridge.running() || bridge.submit(rgb))
        return bad("cancel startup");
    begin("good");
    if (!loaded() || !bridge.submit(rgb))
        return bad("cancel encoder");
    begin("delay"); // Replace the encoder before its queued callback can run.
    if (!loaded() || !bridge.submit(rgb))
        return bad("prepare late reply");
    spin(40);
    begin("good");
    if (!loaded() || !bridge.submit(rgb) || !waitFor([&] { return received || failed; }))
        return bad("restart");
    spin(200);
    if (started != 1 || failed || received != 1 || last.id != 1 || !bridge.ready())
        return bad("stale callback");

    for (const auto *scenario : {"bad_ready", "init_error", "invalid", "oversize"}) {
        begin(scenario);
        if (!rejected() || started || (name == "init_error" && error != "fixture init failure"))
            return bad("invalid init");
    }
    for (const auto *scenario : {"bad_id", "bad_point", "extreme_point", "bad_score", "bad_label", "too_many",
                                 "frame_error", "exit"}) {
        begin(scenario);
        if (!loaded() || !bridge.submit(rgb) || !rejected() ||
            (name == "frame_error" && error != "fixture frame failure"))
            return bad("invalid frame or exit");
    }
    qInfo() << "PASS local inference handshake, RGB packing, frame matching, cancellation and errors";
    return 0;
}
