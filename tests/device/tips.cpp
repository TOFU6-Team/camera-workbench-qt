// Only isolated settings, a temporary SQLite database, local demo frames and loopback.
#include "desk/CaptureInput.h"
#include "desk/ConsoleStyle.h"
#include "desk/Fleet.h"
#include "desk/Workbench.h"
#include "device/LensTablePage.h"
#include "device/Panorama.h"
#include "video/VideoChannel.h"
#include "video/VideoPage.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QtEndian>

#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        if (!(condition)) {                                                                                  \
            qCritical() << "Tip check failed" << __LINE__ << #condition;                                     \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

namespace {
void spin(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}
bool waitFor(const std::function<bool()> &ready, int timeout = 6000) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < timeout)
        spin(20);
    return ready();
}

static int checkCapture(Store &store, const QDir &output) {
    QTemporaryDir files;
    QTcpServer local;
    CHECK(files.isValid() && local.listen(QHostAddress::LocalHost, 0));
    QSettings().setValue("media/photo", files.path());
    QSettings().setValue("desktop/tipSeconds", 0);
    const auto day = QDate::currentDate().toString("yyyy-MM-dd");
    CHECK(QDir(files.path()).mkdir(day));
    // Prevent channel 2 from writing. The other two images must still be reported accurately.
    QFile blocked(files.filePath(day + "/Ch2"));
    CHECK(blocked.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    blocked.close();
    QImage image(96, 54, QImage::Format_RGB32);
    image.fill(Qt::darkCyan);
    CaptureInput input(store, [&](int channel) { return channel <= 3 ? image : QImage(); }, true, nullptr);
    input.show();
    input.findChild<QLineEdit *>("plcIP")->setText("127.0.0.1");
    input.findChild<QSpinBox *>("plcPort")->setValue(local.serverPort());
    auto *enable = input.findChild<QCheckBox *>("plcEnabled");
    enable->click();
    CHECK(waitFor([&] { return local.hasPendingConnections(); }));
    auto *sender = local.nextPendingConnection();
    const auto start = QByteArray::fromHex("114400000000000000281e");
    const auto end = QByteArray::fromHex("11440000000000000069ee");
    CHECK(sender && sender->write(start) == start.size());
    auto *status = input.findChild<QLabel *>("captureStatus");
    CHECK(waitFor([&] { return status->text().contains("失败 1"); }));
    auto *tip = input.findChild<QDialog *>("videoTip");
    CHECK(tip && tip->isVisible() &&
          tip->findChild<QPlainTextEdit *>("tipBody")->toPlainText() == "Ch1,Ch3 截图已保存到文件夹");
    CHECK(tip->grab().save(output.filePath("io.png")));
    tip->findChild<QToolButton *>("tipClose")->click();
    CHECK(blocked.remove());
    QSettings().setValue("desktop/tipSeconds", 10000);
    sender->write(end + start);
    CHECK(waitFor([&] { return status->text().contains("图片 3 张") && status->text().contains("失败 0"); }));
    CHECK(tip->isHidden());
    enable->click();
    input.stop();
    sender->abort();
    local.close();
    QSettings().remove("media/photo");
    return 0;
}

static bool selectFile(QPushButton *button, QFile &file, bool disappear) {
    if (!button || !button->isVisible() || !button->isEnabled())
        return false;
    bool accepted = false;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, button, [&] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        dialog->setDirectory(QFileInfo(file).absolutePath());
        dialog->selectFile(file.fileName());
        if (auto *edit = dialog->findChild<QLineEdit *>("fileNameEdit"))
            edit->setText(file.fileName());
        QObject::connect(dialog, &QDialog::accepted, &timer, [&] { accepted = !disappear || file.remove(); });
        QMetaObject::invokeMethod(dialog, "accept");
        if (dialog->isVisible())
            dialog->reject();
    });
    timer.start(40);
    button->click();
    return accepted;
}

static int checkLensTable(const QDir &output) {
    QTemporaryDir files;
    CHECK(files.isValid());
    QFile table(files.filePath("table.txt"));
    CHECK(table.open(QIODevice::WriteOnly));
    table.write("20=01\n10=02\n");
    table.close();
    LensTablePage view;
    int requests = 0;
    QObject::connect(&view, &LensTablePage::request, &view, [&] { ++requests; });
    view.show();
    auto *choose = view.findChild<QPushButton *>("lensTableChoose");
    auto *status = view.findChild<QLabel *>("lensTableStatus");
    QSettings().setValue("desktop/tipSeconds", 10000);
    CHECK(selectFile(choose, table, false));
    CHECK(status->text().contains("第 2 行") && !view.findChild<QDialog *>("videoTip"));
    QSettings().setValue("desktop/tipSeconds", 3);
    CHECK(selectFile(choose, table, false));
    auto *tip = view.findChild<QDialog *>("videoTip");
    CHECK(tip && tip->isVisible());
    auto *body = tip->findChild<QPlainTextEdit *>("tipBody");
    CHECK(body->toPlainText() == status->text() && tip->grab().save(output.filePath("table.png")));
    tip->findChild<QToolButton *>("tipClose")->click();
    CHECK(selectFile(choose, table, true));
    CHECK(!table.exists() && tip->isVisible() && body->toPlainText() == "无法读取倍率表文件");
    CHECK(!view.findChild<QPushButton *>("lensTableUpgrade")->isEnabled() && requests == 0);
    return 0;
}

static int checkStitching(const QDir &output) {
    // A standalone dialog. All signals stay inside this test, with no device controller or socket.
    QSettings().setValue("desktop/tipSeconds", 0);
    QLabel thumbnail;
    Panorama scan(nullptr, &thumbnail);
    QImage frame(128, 72, QImage::Format_RGB32);
    frame.fill(Qt::darkGray);
    scan.image = [&] { return frame; };
    scan.show();
    scan.activateWindow();
    spin(100);
    scan.setReady(true);
    scan.findChild<QDoubleSpinBox *>("scanYaw")->setValue(0);
    scan.findChild<QDoubleSpinBox *>("scanPitch")->setValue(0);
    scan.findChild<QDoubleSpinBox *>("scanFov")->setValue(1);
    QByteArray pose(14, 0);
    int steps = 0;
    bool stoppedFirst = false;
    QObject::connect(&scan, &Panorama::packet, &scan, [&] {
        ++steps;
        QTimer::singleShot(0, &scan, &Panorama::acknowledge);
    });
    QObject::connect(&scan, &Panorama::stopped, &scan,
                     [&] { stoppedFirst = !scan.running() && !scan.findChild<QDialog *>("videoTip"); });
    QTimer telemetry;
    QObject::connect(&telemetry, &QTimer::timeout, &scan, [&] { scan.telemetry(pose); });
    telemetry.start(100);
    scan.telemetry(pose);
    CHECK(scan.canBegin());
    scan.begin(1);
    CHECK(waitFor([&] { return steps >= 3; }));
    spin(580);
    qToBigEndian<qint32>(200, pose.data() + 2); // Second frame lies outside the first frame.
    CHECK(waitFor([&] { return !scan.running(); }) && stoppedFirst);
    auto *tip = scan.findChild<QDialog *>("videoTip");
    CHECK(tip && tip->isVisible() &&
          tip->findChild<QPlainTextEdit *>("tipBody")->toPlainText().contains("重叠不足"));
    CHECK(tip->grab().save(output.filePath("overlap.png")));
    tip->findChild<QToolButton *>("tipClose")->click();
    QSettings().setValue("desktop/tipSeconds", 10000);
    scan.activateWindow();
    spin(120);
    pose.fill(0);
    scan.telemetry(pose);
    scan.begin(1);
    CHECK(waitFor([&] { return !scan.running(); }));
    qInfo() << "Stationary panorama" << scan.findChild<QLabel *>("scanStatus")->text();
    CHECK(tip->isHidden() && scan.findChild<QLabel *>("scanStatus")->text().contains("未继续转动"));
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir temp;
    CHECK(argc == 2 && temp.isValid());
    const QDir output(app.arguments().at(1));
    CHECK(output.mkpath("."));
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Tips");
    app.setStyle(QStyleFactory::create("Fusion"));
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, temp.filePath("system"));
    QSettings().setValue("video/folder", temp.path());
    console::theme();
    Store store(temp.filePath("tips.sqlite"));
    Profile record;
    record.name = "模拟相机";
    record.kind = "IPC";
    record.ip = "127.0.0.1";
    CHECK(store.error.isEmpty() && store.save(record));
    Workbench window(store, 0, true);
    window.show();
    app.processEvents();
    auto click = [&](const char *id) {
        auto *button = window.findChild<QAbstractButton *>(id);
        if (!button || !button->isEnabled() || !button->isVisible()) {
            qCritical() << "Button unavailable" << id;
            return false;
        }
        button->click();
        app.processEvents();
        return true;
    };
    auto *video = window.findChild<VideoPage *>();
    auto *duration = window.findChild<QComboBox *>("desktop/tipSeconds");
    CHECK(video && duration && duration->currentData().toInt() == 3 && duration->count() == 9);
    auto setTime = [&](int n) {
        duration->setCurrentIndex(duration->findData(n));
        app.processEvents();
        return duration->currentIndex() >= 0 && QSettings().value("desktop/tipSeconds", -1).toInt() == n;
    };
    CHECK(click("goto系统设置") && click("goto基本设置") && duration->isVisible());
    for (int seconds : {0, 3, 5, 10, 20, 30, 60, 120, 10000})
        CHECK(setTime(seconds));
    CHECK(click("goto视频监控"));
    console::information(&window, "提示", "已禁用");
    emit video->tipRequested("已禁用");
    CHECK(!window.findChild<QDialog *>("videoTip") && !window.findChild<QDialog *>("infoMessage"));
    auto *fleet = window.findChild<Fleet *>();
    CHECK(fleet);
    const auto previous = store.permissions;
    store.permissions = 1;
    emit fleet->selected(record, 4);
    CHECK(video->isVisible() && window.statusBar()->currentMessage() == "当前操作员无此页面权限");
    store.permissions = previous;
    CHECK(setTime(3));
    QElapsedTimer clock;
    clock.start();
    console::information(&window, "提示", "<b>按纯文本显示</b>");
    auto *info = window.findChild<QDialog *>("infoMessage");
    CHECK(info && info->isVisible() && !info->isModal() && !app.activeModalWidget());
    auto *remaining = info->findChild<QLabel *>("tipCountdown");
    auto *text = info->findChild<QPlainTextEdit *>("tipBody");
    CHECK(remaining && remaining->text() == "关闭倒计时 3 s" && text &&
          text->toPlainText() == "<b>按纯文本显示</b>");
    console::information(&window, "提示", "没有空闲通道，请先停止一路视频");
    CHECK(info->grab().save(output.filePath("info.png")));
    CHECK(waitFor([&] { return remaining->text() == "关闭倒计时 2 s"; }, 1800));
    CHECK(waitFor([&] { return remaining->text() == "关闭倒计时 1 s"; }, 1800));
    CHECK(waitFor([&] { return !info->isVisible(); }, 1800) && clock.elapsed() >= 2950);
    CHECK(setTime(0));
    console::information(&window, "提示", "手动关闭");
    CHECK(info->isVisible() && !remaining->isVisible());
    spin(1050);
    CHECK(info->isVisible() && click("infoOk") && info->isHidden());
    console::information(&window, "提示", "手动关闭");
    CHECK(click("infoClose") && info->isHidden());
    CHECK(click("monitorPanorama"));
    auto *load = window.findChild<QPushButton *>("monitorLoad");
    auto *mosaic = window.findChild<QLabel *>("monitorMosaic");
    QFile missing(temp.filePath("panorama.png"));
    for (int seconds : {3, 10000}) {
        CHECK(setTime(seconds) && missing.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        missing.close();
        CHECK(selectFile(load, missing, true) && !missing.exists());
        CHECK(mosaic && mosaic->text().contains("找不到所选") && info->isVisible() == (seconds == 3));
    }
    CHECK(click("monitorMotion"));
    CHECK(setTime(3));
    emit video->tipRequested("第一次提示");
    auto *tip = window.findChild<QDialog *>("videoTip");
    CHECK(tip && tip->isVisible() && !tip->isModal());
    auto *counter = tip->findChild<QLabel *>("tipCountdown");
    auto *body = tip->findChild<QPlainTextEdit *>("tipBody");
    CHECK(body && counter && waitFor([&] { return counter->text() == "关闭倒计时 2 s"; }, 1700));
    CHECK(window.screen()->availableGeometry().contains(tip->frameGeometry()));
    emit video->tipRequested("第二次提示");
    CHECK(window.findChildren<QDialog *>("videoTip").size() == 1 && body->toPlainText() == "第二次提示");
    CHECK(counter->text() == "关闭倒计时 3 s");
    spin(2150);
    CHECK(tip->isVisible() && waitFor([&] { return tip->isHidden(); }, 1700));
    CHECK(setTime(0));
    emit video->tipRequested("无倒计时");
    CHECK(tip->isVisible() && !counter->isVisible() && click("tipClose") && tip->isHidden());
    emit video->tipRequested("切换时关闭");
    CHECK(setTime(10000) && tip->isHidden());

    // The same duration selector must not answer or suppress a destructive confirmation.
    CHECK(click("goto系统设置") && click("goto摄像机管理"));
    auto *ip = window.findChild<QLineEdit *>("fleetIp");
    CHECK(ip);
    ip->setText("invalid");
    CHECK(click("fleetAction4") && !info->isVisible());
    CHECK(setTime(3) && click("fleetAction4") && info->isVisible() && remaining->isVisible());
    CHECK(info->windowTitle() == "设备档案" && !text->toPlainText().isEmpty());
    CHECK(info->grab().save(output.filePath("validation.png")) && click("infoOk") && click("fleetUndo"));
    for (int value : {3, 10000}) {
        CHECK(setTime(value));
        bool answered = false;
        QTimer delay;
        delay.setTimerType(Qt::PreciseTimer);
        delay.setSingleShot(true);
        QObject::connect(&delay, &QTimer::timeout, &window, [&] {
            auto *box = qobject_cast<QMessageBox *>(app.activeModalWidget());
            if (box && box->button(QMessageBox::No)) {
                answered = box->icon() == QMessageBox::Question &&
                           box->defaultButton() == box->button(QMessageBox::No);
                box->button(QMessageBox::No)->click();
            } else if (auto *d = qobject_cast<QDialog *>(app.activeModalWidget()))
                d->reject();
        });
        if (value == 3) {
            console::showTip(&window, "等待确认");
            CHECK(tip->isVisible());
        }
        delay.start(value == 3 ? 3200 : 75);
        CHECK(click("fleetClear") && answered && store.profiles().size() == 1 && tip->isHidden());
    }
    CHECK(click("goto视频监控"));
    if (!media::tool("ffmpeg").isEmpty()) {
        CHECK(click("videoConfigure"));
        window.findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
        CHECK(click("videoStart") && waitFor([&] { return !video->previewFrame(1).isNull(); }));
        auto photos = [&] { return QDir(temp.path()).entryList({"CH01-*.jpg"}).size(); };
        CHECK(click("videoSnapshot") && photos() == 1 && tip->isHidden());
        CHECK(setTime(0));
        CHECK(click("videoSnapshot") && photos() == 2 && tip->isVisible());
        CHECK(QFileInfo::exists(body->toPlainText().section('\n', -1)));
        spin(550);
        CHECK(tip->grab().save(output.filePath("snapshot.png")));
        CHECK(click("tipClose") && click("videoConfigure") && click("videoAllPhotos"));
        CHECK(photos() == 3 && body->toPlainText().contains("1 / 1") && click("videoCloseSettings"));
        CHECK(click("tipClose"));
        QTimer::singleShot(20, video, [&] { click("videoAcquisitionStart"); });
        CHECK(video->toggleAcquisition());
        CHECK(waitFor([&] { return tip->isVisible(); }));
        const auto destination = body->toPlainText().section('\n', -1);
        CHECK(destination.endsWith("collect") && QDir(destination).entryList({"*.jpg"}).size() == 1);
        CHECK(click("tipClose"));
        CHECK(waitFor([&] { return QDir(destination).entryList({"*.jpg"}).size() >= 2; }));
        CHECK(tip->isHidden());
        video->stopAll();

        // Verify duplicate notices without preventing a second view or leaking URL parameters.
        QTcpServer local;
        CHECK(local.listen(QHostAddress::LocalHost, 0));
        const auto url = QString("http://127.0.0.1:%1/demo?session=private").arg(local.serverPort());
        video->selectChannel(1);
        CHECK(video->playStream(url, {}, {}, false));
        video->selectChannel(2);
        CHECK(video->playStream(url + "2", {}, {}, false) && !info->isVisible());
        video->selectChannel(3);
        CHECK(video->playStream(url, {}, {}, false));
        CHECK(info->isVisible() && text->toPlainText().contains("通道 1") &&
              !text->toPlainText().contains("private"));
        CHECK(!video->channelIdle(1) && !video->channelIdle(2) && !video->channelIdle(3));
        video->stopAll();
        CHECK(click("infoOk"));
    } else
        qInfo() << "FFmpeg absent, media paths skipped";
    window.close();
    CHECK(checkCapture(store, output) == 0);
    CHECK(checkLensTable(output) == 0);
    CHECK(checkStitching(output) == 0);
    qInfo() << "PASS timed and disabled notices, manual dismissal, confirmation isolation";
    return 0;
}
