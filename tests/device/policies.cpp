#include "desk/CaptureInput.h"
#include "desk/ConsoleStyle.h"
#include "desk/DeskPolicy.h"
#include "desk/Journal.h"
#include "desk/Workbench.h"
#include "device/DevicePage.h"
#include <QtNetwork>

namespace {
void spin(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
bool waitUntil(std::function<bool()> done, int ms = 2500) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        spin(20);
    return done();
}
#define REQUIRE(expr)                                                                                        \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Failed" << __LINE__ << #expr;                                                    \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int files(QString path) {
    int count = 0;
    QDirIterator it(path, {"*.jpg"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        if (!QImage(it.filePath()).isNull())
            ++count;
    }
    return count;
}
int checkInputs(Store &store, QString root, QString out) {
    QTcpServer io, qr;
    REQUIRE(io.listen(QHostAddress::LocalHost, 0) && qr.listen(QHostAddress::LocalHost, 0));
    auto mirror = root + "/copies", images = root + "/originals";
    REQUIRE(QDir().mkpath(mirror));
    QSettings().setValue("media/photo", images);
    CaptureInput view(
        store,
        [](int ch) {
            if (ch != 1 && ch != 12)
                return QImage();
            QImage frame(128, 96, QImage::Format_RGB32);
            frame.fill(QColor(ch * 12, 150, 80));
            return frame;
        },
        true, nullptr);
    view.resize(550, 220);
    view.show();
    spin(60);
    auto press = [&](QString id) {
        auto *b = view.findChild<QAbstractButton *>(id);
        if (!b || !b->isVisible() || !b->isEnabled())
            return false;
        b->click();
        spin(20);
        return true;
    };
    auto status = [&](QString id) { return view.findChild<QLabel *>(id + "Status")->text(); };
    REQUIRE(press("plcEnabled") && status("plc") == "地址无效");
    QTimer::singleShot(40, &view, [&] {
        if (auto *f = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
            f->setDirectory(root);
            if (auto *line=f->findChild<QLineEdit *>("fileNameEdit"))
                line->setText("copies");
            else f->selectFile(mirror);
            QMetaObject::invokeMethod(f, "accept");
            if (f->isVisible())
                f->reject();
        }
    });
    REQUIRE(press("qrBrowse") && QFileInfo(QSettings().value("capture/mirror").toString()) == QFileInfo(mirror));
    for (QString key : QStringList{"plc", "qr"}) {
        view.findChild<QLineEdit *>(key + "IP")->setText("127.0.0.1");
        view.findChild<QSpinBox *>(key + "Port")->setValue(key == "plc" ? io.serverPort() : qr.serverPort());
        REQUIRE(press(key + "Enabled"));
    }
    REQUIRE(waitUntil([&] { return io.hasPendingConnections() && qr.hasPendingConnections(); }));
    auto *signal = io.nextPendingConnection(), *code = qr.nextPendingConnection();
    auto begin = QByteArray::fromHex("114400000000000000281e"),
         end = QByteArray::fromHex("11440000000000000069ee");
    code->write(QByteArray::fromHex("eb") + "../test-");
    spin(40);
    code->write("77" + QByteArray::fromHex("fa"));
    REQUIRE(waitUntil([&] { return status("capture").contains("test-77"); }));
    signal->write("noise" + begin.left(6));
    spin(60);
    REQUIRE(!QFileInfo::exists(images));
    signal->write(begin.mid(6) + begin);
    REQUIRE(waitUntil(
        [&] { return files(images) == 2 && files(mirror) == 2 && status("capture").contains("失败 0"); }));
    auto day = QDate::currentDate().toString("yyyy-MM-dd");
    REQUIRE(QDir(images + "/" + day + "/Ch12/click").entryList({"test-77_Ch12_*.jpg"}).size() == 1);
    REQUIRE(view.grab().save(out + "/capture.png"));
    signal->write(end + begin + begin);
    REQUIRE(waitUntil([&] { return files(images) == 4 && files(mirror) == 4; }));
    signal->disconnectFromHost();
    REQUIRE(waitUntil([&] { return status("plc") == "等待重连"; }));
    REQUIRE(waitUntil([&] { return io.hasPendingConnections(); }, 5500));
    signal = io.nextPendingConnection();
    REQUIRE(press("qrEnabled") && press("qrClear") && !QSettings().contains("capture/mirror"));
    spin(1050);
    signal->write(begin);
    REQUIRE(waitUntil([&] { return files(images) == 6; }) && files(mirror) == 4);
    REQUIRE(press("plcEnabled") && status("plc") == "已关闭");
    REQUIRE(!QSettings().value("capture/plcEnabled").toBool() &&
            !QSettings().value("capture/qrEnabled").toBool());
    return 0;
}
} // namespace
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QTemporaryDir folder;
    REQUIRE(argc == 2 && folder.isValid() && QDir().mkpath(app.arguments()[1]));
    QStandardPaths::setTestModeEnabled(true);
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Policies");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    Store store(folder.filePath("settings.db"));
    REQUIRE(checkInputs(store, folder.path(), app.arguments()[1]) == 0);
    QSettings().setValue("video/folder", folder.path());
    Workbench w(store, 10, true);
    w.resize(1250, 860);
    w.show();
    spin(70);
    auto press = [&](QString id) {
        auto *b = w.findChild<QAbstractButton *>(id);
        if (!b || !b->isEnabled() || !b->isVisible()) {
            qWarning() << "missing" << id;
            return false;
        }
        b->click();
        spin(30);
        return true;
    };
    auto combo = [&](QString id) { return w.findChild<QComboBox *>(id); };
    auto number = [&](QString id) { return w.findChild<QSpinBox *>(id); };
    auto check = [&](QString id) { return w.findChild<QCheckBox *>(id); };
    auto *primary = w.findChild<QWidget *>("primaryNavigation");
    auto *secondary = w.findChild<QToolButton *>("goto基本设置");
    REQUIRE(primary && secondary);
    auto *globalSpeed = check("ck_lppSp");
    auto *ptz = w.findChild<DevicePage *>();
    auto *sessionSpeed = check("deviceScalePtz");
    REQUIRE(ptz && globalSpeed && globalSpeed->isChecked() && sessionSpeed && !sessionSpeed->isEnabled() &&
            !sessionSpeed->isChecked());
    REQUIRE(press("ck_lppSp") && !globalSpeed->isChecked() && !ptz->proportionalSpeed() &&
            !QSettings().value("desktop/proportionalSpeed", true).toBool());
    ptz->setProportionalSpeed(true);
    REQUIRE(globalSpeed->isChecked() && !sessionSpeed->isChecked() &&
            QSettings().value("desktop/proportionalSpeed", false).toBool());
    qInfo() << "PASS original proportional speed preference and reverse synchronization";
    auto *theme = combo("desktop/style");
    REQUIRE(theme && theme->count() == 18 && theme->currentIndex() == 2);
    const QList<QRgb> surfaces{0x1b3149, 0x444444, 0x44494f, 0x1f2026, 0x0e1a32, 0xebecf0,
                               0x2e2f30, 0xeaf7ff, 0xffffff, 0x616f76, 0xeaf7ff, 0xf0f0f0,
                               0x464646, 0xcfddee, 0xf0f0f0, 0x041f56, 0x23253e, 0xf5f5f5};
    for (int i = 0; i < 18; ++i) {
        theme->setCurrentIndex(i);
        spin(35);
        REQUIRE((qApp->palette().color(QPalette::Window).rgb() & 0xffffff) == surfaces[i] &&
                QSettings().value("desktop/themeIndex").toInt() == i && console::themeIndex() == i);
        REQUIRE(w.grab().save(app.arguments()[1] + QString("/style-%1.png").arg(i)));
    }
    theme->setCurrentIndex(2);
    auto verifyLevels = [&](QString key, const QList<int> &expected) {
        auto *c = combo(key);
        if (!c || c->count() != expected.size())
            return false;
        for (int i = 0; i < c->count(); ++i) {
            c->setCurrentIndex(i);
            if (c->currentData().toInt() != expected[i] ||
                QSettings().value(key, expected[i]).toInt() != expected[i])
                return false;
        }
        return true;
    };
    REQUIRE(verifyLevels("desktop/tipSeconds", {0, 3, 5, 10, 20, 30, 60, 120, 10000}));
    REQUIRE(verifyLevels("desktop/alarmRepeats", {0, 1, 3, 5, 10, 20, 50, 100}));
    REQUIRE(verifyLevels("desktop/alarmDisplay", {0, 1, 5, 10, 30, 60, 300, -1}));
    qInfo()
        << "PASS all 18 palettes, 9 tip durations, 8 repeat counts and original 7 image intervals plus all";
    for (int i : {0, 1, 3, 2}) {
        combo("desktop/navStyle")->setCurrentIndex(i);
        spin(75);
        REQUIRE(QSettings().value("desktop/navStyle").toInt() == i && primary->isVisible() &&
                (primary->parentWidget()->objectName() == "mast") == (i >= 2));
        auto *subrow = qobject_cast<QBoxLayout *>(secondary->parentWidget()->layout());
        REQUIRE(subrow && (subrow->direction() == QBoxLayout::LeftToRight) == ((i & 1) != 0));
        REQUIRE(press("goto视频监控") && press("goto系统设置") && secondary->isVisible());
        REQUIRE(w.grab().save(app.arguments()[1] + QString("/nav-%1.png").arg(i)));
    }
    auto *strip = w.findChild<QWidget *>("videoStrip");
    REQUIRE(strip && !strip->isHidden() && press("desktop/showTools") && strip->isHidden());
    REQUIRE(press("desktop/showTools") && !strip->isHidden());
    const auto picture = folder.filePath("icon.png");
    QImage logo(192, 96, QImage::Format_RGB32);
    logo.fill(QColor(28, 85, 230));
    REQUIRE(logo.save(picture));
    QTimer::singleShot(40, &w, [&] {
        if (auto *f = qobject_cast<QFileDialog *>(app.activeModalWidget())) {
            f->setDirectory(folder.path());
            f->selectFile(picture);
            if (auto *edit = f->findChild<QLineEdit *>("fileNameEdit"))
                edit->setText(picture);
            QMetaObject::invokeMethod(f, "accept");
            if (f->isVisible())
                f->reject();
        }
    });
    REQUIRE(press("logoPick"));
    const auto logoData = QSettings().value("desktop/logo").toByteArray();
    REQUIRE(QImage::fromData(logoData, "PNG").size() == QSize(144, 72));
    REQUIRE(w.findChild<QLabel *>("headerLogo")->pixmap().size() == QSize(48, 24));
    REQUIRE(press("logoReset") && !QSettings().contains("desktop/logo"));
    for (const auto &key : QStringList{"desktop/openPolicy", "desktop/stream"}) {
        REQUIRE(combo(key) && combo(key)->count() == 3);
        for (int i : {2, 1, 0}) {
            combo(key)->setCurrentIndex(i);
            REQUIRE(QSettings().value(key).toInt() == i);
        }
    }
    combo("desktop/tipSeconds")->setCurrentIndex(1);
    REQUIRE(QSettings().value("desktop/tipSeconds").toInt() == 3);
    const QString testLogin = folder.filePath("test-login");
    REQUIRE(press("loginStartup") && QFileInfo::exists(testLogin));
    QFile info(testLogin);
    REQUIRE(info.open(QFile::ReadOnly) && info.readAll().contains("policies"));
    info.close();
    REQUIRE(press("loginStartup") && !QFileInfo::exists(testLogin));
    for (int n : {25, 36, 64}) {
        const auto key = "desktop/layout" + QString::number(n);
        REQUIRE(press(key) && combo("basicSplit")->findData(n) >= 0);
        combo("basicSplit")->setCurrentIndex(combo("basicSplit")->findData(n));
        REQUIRE(combo("videoSplit")->currentData().toInt() == n);
        REQUIRE(press(key) && combo("videoSplit")->currentData().toInt() == 4 &&
                combo("basicSplit")->findData(n) < 0);
    }
    combo("desktop/videoHardware")->setCurrentIndex(1);
    REQUIRE(combo("videoHardware")->currentData() == "auto");
    combo("desktop/videoHardware")->setCurrentIndex(0);
    combo("desktop/videoSegment")->setCurrentIndex(3);
    REQUIRE(combo("videoSegment")->currentData() == 10);
    REQUIRE(press("desktop/videoAudioDefault") && check("videoAudioDefault")->isChecked());
    check("videoAutoRecord")->setEnabled(false);
    REQUIRE(!check("desktop/videoAutoRecord")->isEnabled());
    check("videoAutoRecord")->setEnabled(true);
    REQUIRE(check("desktop/videoAutoRecord")->isEnabled());
    REQUIRE(press("desktop/videoAutoRecord") && check("videoAutoRecord")->isChecked() &&
            !combo("desktop/videoSegment")->isEnabled());
    REQUIRE(press("desktop/videoAutoRecord") && !check("videoAutoRecord")->isChecked());
    number("desktop/videoPatrolSeconds")->setValue(17);
    REQUIRE(number("videoPatrolSeconds")->value() == 17);
    for (auto id : QStringList{"desktop/alarmPhotoGap", "desktop/alarmMovieGap"}) {
        number(id)->setValue(18);
        REQUIRE(QSettings().value(id).toInt() == 18);
    }
    for (int id = 161; id <= 164; ++id) {
        const auto key = "stats/label" + QString::number(id);
        auto *field = w.findChild<QLineEdit *>(key);
        field->setText("别名" + QString::number(id));
        field->editingFinished();
        REQUIRE(desk::classLabel(id).contains(field->text()));
    }
    REQUIRE(
        store.ingest("local", {{"ControlType", "AIInfo"},
                               {"WorkMode", 1},
                               {"ObjectCount", 1},
                               {"Object", QJsonObject{{"0", QJsonObject{{"Class", 161}, {"Count", 6}}}}}}));
    auto *events = w.findChild<Journal *>("journalEvents");
    events->findChild<QComboBox *>("journalCategory")->setCurrentText("统计");
    events->refresh();
    auto *table = events->findChild<QTableWidget *>("journalTable");
    REQUIRE(table->rowCount() == 1 && table->item(0, 3)->text().contains("161 别名161 × 6"));
    int confirmations = 0;
    auto answer = [&](QString id, QMessageBox::StandardButton choice) {
        const int before = confirmations;
        auto *timer = new QTimer(&w);
        QObject::connect(timer, &QTimer::timeout, &w, [&, timer, choice] {
            if (auto *msg = qobject_cast<QMessageBox *>(app.activeModalWidget())) {
                timer->stop();
                ++confirmations;
                msg->button(choice)->click();
            }
        });
        timer->start(25);
        const bool ok = press(id) && waitUntil([&] { return confirmations == before + 1; });
        timer->stop();
        timer->deleteLater();
        return ok;
    };
    REQUIRE(answer("retentionAuto", QMessageBox::No) && !check("retentionAuto")->isChecked());
    REQUIRE(answer("retentionAuto", QMessageBox::Yes) && check("retentionAuto")->isChecked());
    number("retentionDays")->setValue(8);
    REQUIRE(!check("retentionAuto")->isChecked());
    const auto old = QDateTime::currentDateTime().addDays(-10);
    const auto oldname = old.toString("yyyyMMdd-HHmmss-zzz");
    const auto alarm = "ALARM-CH01-" + oldname + "-0123abcd";
    auto create = [&](QString name, QDateTime t) {
        QFile f(folder.filePath(name));
        return f.open(QIODevice::NewOnly | QIODevice::WriteOnly) && f.write("dummy") == 5 && f.flush() &&
               f.setFileTime(t, QFileDevice::FileModificationTime);
    };
    REQUIRE(create(alarm + ".jpg", old) && create(alarm + ".mp4", old) && create("normal.jpg", old));
    REQUIRE(create(alarm.left(alarm.size() - 1) + "e.jpg", QDateTime::currentDateTime()));
    auto text = [&] { return w.findChild<QLabel *>("retentionSummary")->text(); };
    REQUIRE(press("retentionPreview") && waitUntil([&] { return text().contains("2 个过期文件"); }));
    REQUIRE(answer("retentionApply", QMessageBox::No) && QFileInfo::exists(folder.filePath(alarm + ".jpg")));
    REQUIRE(answer("retentionApply", QMessageBox::Yes) &&
            !QFileInfo::exists(folder.filePath(alarm + ".jpg")));
    REQUIRE(!QFileInfo::exists(folder.filePath(alarm + ".mp4")) &&
            QFileInfo::exists(folder.filePath("normal.jpg")));
    REQUIRE(QFileInfo::exists(folder.filePath(alarm.left(alarm.size() - 1) + "e.jpg")));
    REQUIRE(w.grab().save(app.arguments()[1] + "/policies.png"));
    auto *alerts = w.findChild<QTableWidget *>("monitorAlarms");
    auto *controller = w.findChild<DevicePage *>();
    REQUIRE(alerts && controller);
    const int before = alerts->rowCount();
    auto *repeat = w.findChild<QTimer *>("alarmRepeatTimer");
    REQUIRE(repeat && !repeat->isActive());
    int played = 0;
    QObject::connect(repeat, &QTimer::timeout, &w, [&] {
        if (repeat->isActive())
            ++played;
    });
    combo("desktop/alarmRepeats")->setCurrentIndex(2);
    combo("desktop/alarmDisplay")->setCurrentIndex(0);
    controller->alarm("127.0.0.1");
    REQUIRE(alerts->rowCount() == before);
    combo("desktop/alarmDisplay")->setCurrentIndex(2);
    controller->alarm("127.0.0.1");
    controller->alarm("127.0.0.1");
    REQUIRE(alerts->rowCount() == before + 1);
    combo("desktop/alarmDisplay")->setCurrentIndex(7);
    controller->alarm("127.0.0.1");
    REQUIRE(alerts->rowCount() == before + 2);
    REQUIRE(repeat->isActive() && waitUntil([&] { return !repeat->isActive(); }) && played == 3);
    combo("desktop/alarmRepeats")->setCurrentIndex(0);
    QSqlQuery query(store.db);
    REQUIRE(query.exec("SELECT COUNT(*) FROM event WHERE source='127.0.0.1'") && query.next() &&
            query.value(0).toInt() == 4);
    number("desktop/hidePointer")->setValue(1);
    number("idleFull")->setValue(1);
    REQUIRE(press("goto视频监控"));
    w.activateWindow();
    REQUIRE(waitUntil([&] { return w.findChild<QToolButton *>("videoFull")->isChecked(); }, 3300));
    REQUIRE(waitUntil(
        [&] {
            return QApplication::overrideCursor() &&
                   QApplication::overrideCursor()->shape() == Qt::BlankCursor;
        },
        3200));
    QKeyEvent input(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
    QApplication::sendEvent(&w, &input);
    REQUIRE(!QApplication::overrideCursor());
    REQUIRE(press("videoFull") && !w.findChild<QToolButton *>("videoFull")->isChecked());
    w.close();
    qInfo() << "PASS startup preference in temp, layouts, alarm policy, class aliases, idle, loopback IO/QR "
               "capture and reconnect";
    return 0;
}
