#include "desk/Workbench.h"
#include "desk/Nvr.h"
#include "desk/ConsoleStyle.h"
#include <QtWidgets>
namespace {
void spin(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
bool until(std::function<bool()> ok) {
    for (int i = 0; i < 280; i++) {
        if (ok())
            return true;
        spin(40);
    }
    return ok();
}
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            qCritical() << "NVR failed" << __LINE__ << #x;                                                   \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int check(Nvr *view, int port, int denied, const QString &folder, bool old) {
    auto edit = [&](const QString &id) { return view->findChild<QLineEdit *>("nvr" + id); };
    auto combo = [&](const QString &id) { return view->findChild<QComboBox *>("nvr" + id); };
    auto number = [&](const QString &id) { return view->findChild<QSpinBox *>("nvr" + id); };
    auto button = [&](const QString &id) { return view->findChild<QAbstractButton *>("nvr" + id); };
    auto click = [&](const QString &id) {
        auto *b = button(id);
        if (!b || !b->isEnabled() || !b->isVisible())
            return false;
        b->click();
        spin(30);
        return true;
    };
    auto pane = [&](int i) { return view->findChild<QLabel *>("nvrPane" + QString::number(i)); };
    auto choose = [&](int i) {
        auto *tile = pane(i);
        QMouseEvent e(QEvent::MouseButtonPress, tile->rect().center(),
                      tile->mapToGlobal(tile->rect().center()), Qt::LeftButton, Qt::LeftButton, {});
        QApplication::sendEvent(tile, &e);
    };
    view->resize(995, 585);
    spin(50);
    auto *host = combo("Host"), *vendor = combo("Vendor"), *mode = combo("Type");
    auto *url = edit("Url");
    auto *from = view->findChild<QDateTimeEdit *>("nvrStart"),
         *to = view->findChild<QDateTimeEdit *>("nvrEnd");
    CHECK(host->count() == 1 && host->currentText() == "127.0.0.1");
    CHECK(vendor->currentIndex() == 1);
    number("Port")->setValue(port);
    number("Channel")->setValue(12);
    combo("Stream")->setCurrentIndex(0);
    from->setDateTime(QDateTime(QDate(2026, 1, 3), QTime(4, 5, 6)));
    to->setDateTime(from->dateTime().addSecs(180));
    const QString base = QString("rtsp://127.0.0.1:%1").arg(port);
    for (int v = 0; v < 6; ++v) {
        vendor->setCurrentIndex(v);
        mode->setCurrentIndex(0);
        CHECK(url->text() == base + (v == 0 ? "/Streaming/Channels/1201"
                                     : v == 1
                                         ? "/cam/realmonitor?channel=12&subtype=0&unicast=true&proto=Onvif"
                                         : "/live?channel=12&stream=0"));
        mode->setCurrentIndex(1);
        CHECK(url->text() ==
              base +
                  (v == 0
                       ? QString("/Streaming/tracks/1201?starttime=20260103T040506z&endtime=20260103T040806z")
                   : v == 1 ? QString("/cam/"
                                      "playback?channel=12&subtype=0&starttime=2026_01_03_04_05_06&endtime="
                                      "2026_01_03_04_08_06")
                            : QString("/file?channel=12&start=%1&stop=%2")
                                  .arg(from->dateTime().toSecsSinceEpoch())
                                  .arg(to->dateTime().toSecsSinceEpoch())));
    }
    to->setDateTime(from->dateTime());
    CHECK(url->text().isEmpty() && click("Play") && !button("Stop")->isEnabled());
    to->setDateTime(from->dateTime().addSecs(180));
    vendor->setCurrentIndex(0);
    url->setText("rtsp://127.0.0.2:554/wrong");
    CHECK(click("Play") && !button("Stop")->isEnabled() && click("Reset"));
    CHECK(url->text().startsWith(base));
    if (old)
        mode->setCurrentIndex(0);
    else {
        edit("User")->setText("view@er");
        edit("Password")->setText("stream@check");
    }
    CHECK(!url->text().contains("check") && click("Save") && click("Play"));
    CHECK(until([&] { return button("Pause")->isEnabled(); }));
    spin(2400);
    CHECK(pane(1)->accessibleName().contains("录像"));
    CHECK(view->grab().save(folder + "/nvr.png"));
    CHECK(click("Pause") && !button("Pause")->isEnabled());
    // Compare the picture itself, excluding the status strip as the file finishes flushing.
    const auto field = pane(1)->rect().adjusted(8, 50, -8, -8);
    const auto paused = pane(1)->grab(field).toImage();
    spin(220);
    CHECK(paused == pane(1)->grab(field).toImage());
    CHECK(click("Continue"));
    CHECK(until([&] { return button("Pause")->isEnabled(); }));
    CHECK(click("Save"));
    choose(2);
    CHECK(!button("Stop")->isEnabled());
    number("Channel")->setValue(3);
    combo("Stream")->setCurrentIndex(1);
    mode->setCurrentIndex(0);
    if (!old)
        vendor->setCurrentIndex(1);
    CHECK(click("Play") && until([&] { return button("Pause")->isEnabled(); }));
    CHECK(click("Pause") && click("Continue") && button("Pause")->isEnabled());
    CHECK(view->grab().save(folder + "/nvr-dual.png"));
    for (int i : {3, 4}) {
        choose(i);
        CHECK(!button("Stop")->isEnabled());
    }
    choose(1);
    CHECK(click("Stop") && until([&] { return !button("Stop")->isEnabled(); }));
    choose(2);
    CHECK(button("Pause")->isEnabled() && click("Stop"));
    choose(3);
    number("Port")->setValue(denied);
    CHECK(edit("User")->text().isEmpty() && edit("Password")->text().isEmpty());
    CHECK(click("Play") && until([&] { return !button("Stop")->isEnabled(); }));
    CHECK(!button("Continue")->isEnabled());
    QSettings st;
    for (const auto &key : st.allKeys())
        CHECK(!st.value(key).toString().contains("stream@check"));
    return 0;
}
} // namespace
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    CHECK(argc == 5 && tmp.isValid());
    QStandardPaths::setTestModeEnabled(true);
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Nvr");
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    const auto args = app.arguments();
    QSettings().setValue("video/folder", args[3]);
    Store store(tmp.filePath("local.sqlite"));
    Profile profile;
    profile.name = "本地录像机";
    profile.kind = "NVR";
    profile.ip = "127.0.0.1";
    profile.vendor = "Dahua";
    CHECK(store.save(profile));
    profile.name = "禁用";
    profile.ip = "127.0.0.2";
    profile.enabled = false;
    CHECK(store.save(profile));
    Workbench win(store, 9, true);
    win.resize(1200, 780);
    win.show();
    spin(85);
    auto *entry = win.findChild<QToolButton *>("playbackNvr");
    CHECK(entry && entry->isVisible());
    int result = 1;
    QTimer::singleShot(50, &win, [&] {
        if (auto *view = win.findChild<Nvr *>()) {
            result = check(view, args[1].toInt(), args[2].toInt(), args[3], args[4] == "legacy");
            view->reject();
        } else if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
            d->reject();
    });
    entry->click();
    CHECK(!result && !win.findChild<Nvr *>());
    return 0;
}
