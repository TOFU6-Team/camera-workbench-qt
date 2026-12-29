#include "desk/Workbench.h"
#include "desk/Nvr.h"
#include "desk/ConsoleStyle.h"
#include <QThread>
#include <QtWidgets>
#include <QtEndian>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <fcntl.h>
#include <io.h>
#endif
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
// The preview and recorder use independent RTSP sessions. Pause closes the
// replay recorder, so wait for its first complete fragment before clicking.
bool hasRecordedFragment(const QString &folder) {
    const QDir dir(folder);
    const auto movies = dir.entryList({"CH12-*.mp4"}, QDir::Files);
    if (movies.size() != 1)
        return false;
    QFile file(dir.filePath(movies.first()));
#ifdef Q_OS_WIN
    // The recorder has DELETE access for empty-file cleanup. A normal QFile
    // open omits FILE_SHARE_DELETE and cannot read the in-progress file.
    const auto path = QDir::toNativeSeparators(file.fileName());
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (fd == -1) {
        CloseHandle(handle);
        return false;
    }
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        _close(fd);
        return false;
    }
#else
    if (!file.open(QIODevice::ReadOnly))
        return false;
#endif
    const auto end = file.size();
    bool initialized = false, fragment = false;
    while (file.pos() + 8 <= end) {
        const auto start = file.pos();
        const auto header = file.read(8);
        if (header.size() != 8)
            return false;
        const auto size = qFromBigEndian<quint32>(header.constData());
        if (size <= 8 || size > end - start)
            return false;
        if (fragment && header.endsWith("mdat"))
            return true;
        if (header.endsWith("moov"))
            initialized = true;
        fragment = initialized && header.endsWith("moof");
        if (!file.seek(start + size))
            return false;
    }
    return false;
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
    auto choose = [&](int i, QEvent::Type type = QEvent::MouseButtonPress) {
        auto *tile = pane(i);
        QMouseEvent e(type, tile->rect().center(), tile->mapToGlobal(tile->rect().center()), Qt::LeftButton,
                      Qt::LeftButton, {});
        QApplication::sendEvent(tile, &e);
        spin(30);
    };
    view->resize(850, 530);
    spin(50);
    CHECK(view->width() <= 850 && view->height() <= 530);
    auto *scroll = view->findChild<QScrollArea *>();
    CHECK(scroll && button("Play")->isVisible());
    scroll->ensureWidgetVisible(button("Play"));
    CHECK(scroll->viewport()->rect().contains(button("Play")->mapTo(scroll->viewport(), QPoint(0, 0))));
    CHECK(view->grab().save(folder + "/nvr-small.png"));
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
        CHECK(combo("Stream")->isEnabled() && !from->isEnabled() && !to->isEnabled());
        CHECK(url->text() == base + (v == 0 ? "/Streaming/Channels/1201"
                                     : v == 1
                                         ? "/cam/realmonitor?channel=12&subtype=0&unicast=true&proto=Onvif"
                                         : "/live?channel=12&stream=0"));
        mode->setCurrentIndex(1);
        CHECK(combo("Stream")->isEnabled() == (v < 2) && from->isEnabled() && to->isEnabled());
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
    auto *status = view->findChild<QLabel *>("nvrStatus");
    CHECK(status && status->text().contains("CH12") && !status->text().contains("等待画面"));
    CHECK(until([&] { return hasRecordedFragment(folder); }));
    CHECK(pane(1)->accessibleName().contains("录像"));
    CHECK(view->grab().save(folder + "/nvr.png"));
    auto frozen = [&](int index, bool waitForSave) -> int {
        auto *tile = pane(index);
        CHECK(button("Pause")->isEnabled() && button("Pause")->isVisible());
        // Capture synchronously, before the event loop dispatches the recorder's saved signal.
        button("Pause")->click();
        view->layout()->activate();
        CHECK(!button("Pause")->isEnabled() && button("Continue")->isEnabled());
        CHECK(tile->accessibleName().contains("已暂停"));
        const auto size = tile->size();
        const auto field = tile->rect().adjusted(8, 50, -8, -8);
        const auto paused = tile->grab(field).toImage();
        CHECK(!paused.isNull());
        if (waitForSave) {
            CHECK(status->toolTip().isEmpty());
            CHECK(until([&] { return !status->toolTip().isEmpty(); }));
            CHECK(QFileInfo(status->toolTip()).size() > 0);
        }
        spin(220);
        const auto after = tile->grab(field).toImage();
        qInfo() << "Paused pane" << index << size << tile->size() << "saved" << waitForSave
                << "same pixels" << (paused == after);
        CHECK(button("Continue")->isEnabled() && tile->accessibleName().contains("已暂停"));
        CHECK(size == tile->size());
        CHECK(paused == after);
        return 0;
    };
    CHECK(!frozen(1, !old));
    CHECK(click("Continue"));
    CHECK(until([&] { return button("Pause")->isEnabled(); }));
    CHECK(status->toolTip().isEmpty());
    CHECK(click("Save"));
    choose(2);
    CHECK(!button("Stop")->isEnabled());
    number("Channel")->setValue(3);
    combo("Stream")->setCurrentIndex(1);
    mode->setCurrentIndex(0);
    if (!old)
        vendor->setCurrentIndex(1);
    CHECK(click("Play") && until([&] { return button("Pause")->isEnabled(); }));
    CHECK(!frozen(2, false));
    CHECK(click("Continue") && button("Pause")->isEnabled());
    CHECK(view->grab().save(folder + "/nvr-dual.png"));
    for (int i : {3, 4}) {
        choose(i);
        CHECK(!button("Stop")->isEnabled());
        number("Channel")->setValue(i + 1);
        if (i == 4)
            CHECK(click("Save") && button("Save")->isChecked());
        CHECK(click("Play") && until([&] { return button("Pause")->isEnabled(); }));
        CHECK(pane(i)->hasFocus());
        CHECK(status->text().contains(QString("CH%1").arg(i + 1)));
    }
    CHECK(click("Save") && !button("Save")->isChecked());
    spin(2600);
    CHECK(pane(4)->accessibleName().contains("录像"));
    CHECK(view->grab().save(folder + "/nvr-four.png"));
    for (int i = 1; i <= 4; ++i) {
        const auto small = pane(i)->size();
        choose(i, QEvent::MouseButtonDblClick);
        CHECK(pane(i)->hasFocus() && pane(i)->width() > small.width() * 1.5 &&
              pane(i)->height() > small.height() * 1.5);
        for (int j = 1; j <= 4; ++j)
            CHECK(pane(j)->isVisible() == (j == i));
        CHECK(button("Pause")->isEnabled());
        if (i == 4)
            CHECK(view->grab().save(folder + "/nvr-large.png"));
        choose(i, QEvent::MouseButtonDblClick);
        for (int j = 1; j <= 4; ++j)
            CHECK(pane(j)->isVisible());
        CHECK(pane(i)->size() == small && pane(1)->accessibleName().contains("录像"));
    }
    CHECK(click("Pause") && button("Continue")->isEnabled());
    QFile signal(folder + "/disconnect");
    CHECK(signal.open(QIODevice::WriteOnly));
    signal.close();
    CHECK(until([&] { return !button("Continue")->isEnabled(); }));
    // A usable partial recording must not hide the selected pane's playback error.
    CHECK(until([&] { return !status->toolTip().isEmpty(); }));
    const QFileInfo interrupted(status->toolTip());
    CHECK(interrupted.fileName().startsWith("CH05-") && interrupted.size() > 0);
    CHECK(!button("Pause")->isEnabled() && !pane(4)->accessibleName().contains("已暂停"));
    CHECK(!status->text().contains("已暂停") && status->text().contains("CH5"));
    CHECK(status->text() == pane(4)->accessibleName() && !status->text().contains("已保存"));
    CHECK(view->grab().save(folder + "/nvr-disconnect.png"));
    CHECK(click("Stop"));
    choose(3);
    CHECK(button("Pause")->isEnabled() && click("Stop"));
    choose(1);
    CHECK(button("Stop")->isVisible() && button("Stop")->isEnabled() &&
          pane(1)->accessibleName().contains("录像"));
    // Switch synchronously before Qt delivers the recorder's finished/saved events.
    button("Stop")->click();
    choose(2);
    CHECK(until([&] { return !pane(1)->accessibleName().contains("录像"); }));
    CHECK(button("Pause")->isEnabled() && status->text() == pane(2)->accessibleName() &&
          status->text().contains("CH3") && status->toolTip().isEmpty());
    choose(1);
    CHECK(until([&] { return !button("Stop")->isEnabled(); }));
    const QFileInfo stopped(status->toolTip());
    CHECK(stopped.fileName().startsWith("CH12-") && stopped.size() > 0);
    qInfo() << "PASS NVR asynchronous saves stay with their pane and preserve playback errors";
    choose(2);
    CHECK(button("Pause")->isEnabled() && click("Stop"));
    choose(3);
    if (!old) {
        vendor->setCurrentIndex(0);
        mode->setCurrentIndex(1);
        number("Channel")->setValue(7);
        combo("Stream")->setCurrentIndex(0);
        to->setDateTime(from->dateTime().addSecs(1));
        CHECK(click("Play") && until([&] { return button("Pause")->isEnabled(); }));
        CHECK(status->text().contains("CH7") && status->text().contains("回放中"));
        // Delay the UI timer while the playback clock runs, then deliver the pause click first.
        QThread::msleep(1100);
        button("Pause")->click();
        CHECK(!button("Continue")->isEnabled() && !button("Pause")->isEnabled());
        CHECK(!pane(3)->accessibleName().contains("已暂停"));
        CHECK(until([&] { return !button("Stop")->isEnabled(); }));
        qInfo() << "PASS NVR pause at the replay endpoint cannot leave an invalid continuation";
        mode->setCurrentIndex(0);
        vendor->setCurrentIndex(1);
        number("Channel")->setValue(5);
        combo("Stream")->setCurrentIndex(1);
    }
    number("Port")->setValue(denied);
    CHECK(edit("User")->text().isEmpty() && edit("Password")->text().isEmpty());
    CHECK(click("Play") && until([&] { return !button("Stop")->isEnabled(); }));
    CHECK(!button("Continue")->isEnabled());
    QSettings st;
    for (const auto &key : st.allKeys())
        CHECK(!st.value(key).toString().contains("stream@check"));
    return 0;
}

int vendorSelection(const Profile &base) {
    struct Example {
        QString vendor, model;
        int index;
    };
    const QList<Example> examples{
        {"DaHuA", {}, 1}, {"TaIjIe", {}, 4}, {"HIKVISION", {}, 0}, {"shenguang", {}, 3},
        {"大华", {}, 1}, {"OTHER", {}, 5}, {"UniView", {}, 2}, {"海康", {}, 0},
        {"未知厂家", "Dahua", 5}, {"宇视", {}, 2}, {"深广", {}, 3}, {"泰杰", {}, 4}, {"其他", {}, 5},
        {{}, "DaHua", 1}, {{}, "Hikvision NVR-1", 5}, {{}, "海康", 0}, {{}, {}, 5},
        {"Hikvision", "大华", 0}, {"Unknown", {}, 5}};
    QList<Profile> profiles;
    for (const auto &e : examples) {
        auto p = base;
        p.ip = QString("127.0.0.%1").arg(profiles.size() + 1);
        p.vendor = e.vendor;
        p.model = e.model;
        profiles << p;
    }
    QSettings settings;
    settings.remove("nvr");
    Nvr view(profiles);
    auto *host = view.findChild<QComboBox *>("nvrHost");
    auto *vendor = view.findChild<QComboBox *>("nvrVendor");
    auto *mode = view.findChild<QComboBox *>("nvrType");
    auto *stream = view.findChild<QComboBox *>("nvrStream");
    auto *url = view.findChild<QLineEdit *>("nvrUrl");
    CHECK(host && vendor && mode && stream && url && host->count() == examples.size());
    for (int i = 0; i < examples.size(); ++i) {
        host->setCurrentIndex(i);
        const int expected = examples.at(i).index;
        CHECK(vendor->currentIndex() == expected);
        for (int replay : {0, 1}) {
            mode->setCurrentIndex(replay);
            const auto path = expected == 0 ? (replay ? "/Streaming/tracks/102" : "/Streaming/Channels/102")
                              : expected == 1 ? (replay ? "/cam/playback" : "/cam/realmonitor")
                                              : (replay ? "/file" : "/live");
            const QUrl address(url->text());
            CHECK(address.host() == profiles.at(i).ip && address.path() == path);
            CHECK(stream->isEnabled() == (!replay || expected < 2));
        }
    }
    vendor->setCurrentIndex(1);
    // Reconfirming the same host must keep a manually chosen template.
    Q_EMIT host->activated(host->currentIndex());
    CHECK(vendor->currentIndex() == 1 && QUrl(url->text()).path() == "/cam/playback");
    Nvr reopened(profiles);
    CHECK(reopened.findChild<QComboBox *>("nvrVendor")->currentIndex() == 1);
    CHECK(reopened.findChild<QComboBox *>("nvrHost")->currentIndex() == host->currentIndex());
    settings.remove("nvr");
    return 0;
}
int preferences(const Profile &enabled, const Profile &disabled) {
    Profile second = enabled;
    second.ip = "127.0.0.3";
    second.vendor = "Hikvision";
    const QList<Profile> profiles = {enabled, disabled, second};
    QSettings settings;
    settings.setValue("nvr/ip", disabled.ip);
    settings.setValue("nvr/port", 9000);
    {
        Nvr view(profiles);
        view.show();
        spin(40);
        auto *host = view.findChild<QComboBox *>("nvrHost");
        auto *vendor = view.findChild<QComboBox *>("nvrVendor");
        auto *user = view.findChild<QLineEdit *>("nvrUser");
        auto *password = view.findChild<QLineEdit *>("nvrPassword");
        CHECK(host->count() == 2 && host->currentText() == enabled.ip && vendor->currentIndex() == 1);
        CHECK(view.findChild<QSpinBox *>("nvrPort")->value() == 554);
        user->setText("temporary");
        password->setText("never-save");
        host->setFocus();
        QKeyEvent next(QEvent::KeyPress, Qt::Key_Down, {});
        QApplication::sendEvent(host, &next);
        CHECK(host->currentText() == second.ip && vendor->currentIndex() == 0);
        CHECK(user->text().isEmpty() && password->text().isEmpty());
        CHECK(settings.value("nvr/ip").toString() == second.ip);
        view.findChild<QComboBox *>("nvrType")->setCurrentIndex(1);
        vendor->setCurrentIndex(2);
        view.findChild<QCheckBox *>("nvrSave")->click();
        user->setText("temporary");
        password->setText("never-save");
        view.reject();
    }
    {
        Nvr view(profiles);
        CHECK(view.findChild<QComboBox *>("nvrHost")->currentText() == second.ip);
        CHECK(view.findChild<QComboBox *>("nvrHost")->currentIndex() == 1);
        CHECK(view.findChild<QComboBox *>("nvrVendor")->currentIndex() == 2);
        CHECK(view.findChild<QComboBox *>("nvrType")->currentIndex() == 1);
        CHECK(view.findChild<QCheckBox *>("nvrSave")->isChecked());
        CHECK(view.findChild<QLineEdit *>("nvrUser")->text().isEmpty());
        CHECK(view.findChild<QLineEdit *>("nvrPassword")->text().isEmpty());
        for (const auto &key : settings.allKeys())
            CHECK(!settings.value(key).toString().contains("never-save") &&
                  !settings.value(key).toString().contains("temporary"));
    }
    settings.remove("nvr");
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
    const Profile active = profile;
    profile.name = "禁用";
    profile.ip = "127.0.0.2";
    profile.enabled = false;
    CHECK(store.save(profile));
    CHECK(!vendorSelection(active));
    CHECK(!preferences(active, profile));
    QSettings().setValue("VideoConfig4/OpenNvrPolicy", 0);
    QSettings().setValue("desktop/showNvr", true);
    Workbench win(store, 9, true);
    win.resize(1200, 780);
    win.show();
    spin(85);
    auto *group = win.findChild<QComboBox *>("cboxOpenNvrPolicy");
    CHECK(group && group->currentIndex() == 0 && !group->isVisible());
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
