#include "desk/Access.h"
#include <QtWidgets>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid())
        return 1;
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Access");
    const QByteArray response =
        R"(<Envelope><Header><RelatesTo>urn:uuid:example</RelatesTo></Header><Body><ProbeMatches><ProbeMatch><XAddrs>http://127.0.0.1:8020/onvif/device_service</XAddrs></ProbeMatch></ProbeMatches></Body></Envelope>)";
    auto parse = [](QByteArray packet) {
        return discovery::address(packet, "127.0.0.1", "urn:uuid:example");
    };
    if (parse(response) != QUrl("http://127.0.0.1:8020/onvif/device_service") ||
        !parse(QByteArray(response).replace("127.0.0.1", "127.0.0.2")).isEmpty() ||
        !parse(QByteArray(response).replace("uuid:example", "uuid:other")).isEmpty() ||
        !parse(QByteArray(response).replace("http://", "file://")).isEmpty() ||
        !parse(QByteArray(response).replace("http://", "http://hidden@")).isEmpty() ||
        !parse("<!DOCTYPE request>" + response).isEmpty() || !parse(response.left(150)).isEmpty())
        return 2;
    Store s(dir.filePath("test.sqlite"));
    Access a;
    QTimer::singleShot(5, &app, [] {
        auto *widget = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!widget)
            return;
        widget->findChild<QLineEdit *>("accessIp")->setText("127.0.0.1");
        widget->findChild<QCheckBox *>("accessStartup")->setChecked(true);
        widget->findChild<QCheckBox *>("accessData")->setChecked(false);
        widget->findChild<QCheckBox *>("accessRetry")->setChecked(false);
        widget->findChild<QPushButton *>("accessConnect")->click();
        if (!widget->result())
            widget->reject();
    });
    if (!Access::edit(nullptr, s, a, true) || !a.startup || !a.saved || a.data || a.retry ||
        a.url() != "rtsp://127.0.0.1:554/live/1" || a.device.control != 8888 || a.device.data != 8089)
        return 3;
    Access restored;
    if (!Access::restore(s, restored) || restored.device.id != a.device.id || restored.data ||
        restored.retry || !restored.video || !restored.control || restored.needsLogin())
        return 4;
    restored.sub = true;
    if (restored.url() != "rtsp://127.0.0.1:554/live/2")
        return 5;
    auto p = a.device;
    p.control = 8889;
    if (!s.save(p) || Access::restore(s, restored))
        return 6;
    if (!s.save(a.device) || !Access::restore(s, restored))
        return 7;
    Access::forgetStartup();
    if (Access::restore(s, restored))
        return 8;
    qInfo() << "PASS discovery reply validation, persistent access options, startup endpoint checks, "
               "cancellation";
    return 0;
}
