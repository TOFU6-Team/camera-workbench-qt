// Only isolated settings, a temporary SQLite database, local demo frames and loopback.
#include "desk/CaptureInput.h"
#include "desk/ConsoleStyle.h"
#include "desk/Fleet.h"
#include "desk/Workbench.h"
#include "device/DevicePage.h"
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

int eventChecks(Workbench &window, Store &store, Fleet &fleet, const QDir &out) {
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    auto profile = store.profiles().first();
    QString origin = QString("http://127.0.0.1:%1").arg(server.serverPort());
    profile.onvifEndpoint = origin + "/onvif/device_service";
    emit fleet.selected(profile, 5);
    auto *button = window.findChild<QPushButton *>("onvifSubscribe");
    auto *status = window.findChild<QLabel *>("onvifStatus");
    auto *notice = window.findChild<QDialog *>("videoTip");
    CHECK(button && button->isVisible() && status && notice);
    int requests = 0;
    bool wrongHost = false, invalid = false;
    QByteArray simple, grant, remaining, currentPoint;
    int created = 0, pulls = 0;
    bool hold = false;
    std::function<void()> oldPull, renewal;
    QPointer<QTcpSocket> heldPoll, heldCreation;
    auto *timer = window.findChild<QTimer *>("alarmRepeatTimer");
    auto *repeat = window.findChild<QComboBox *>("desktop/alarmRepeats");
    auto *controller = window.findChild<DevicePage *>();
    auto *clear = window.findChild<QAbstractButton *>("onvifClear");
    CHECK(timer && repeat && controller && clear && repeat->currentData().toInt() == 0);
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
            auto req = socket->peek(65536);
            const int sep = req.indexOf("\r\n\r\n");
            if (sep < 0)
                return;
            const auto length =
                req.mid(req.toLower().indexOf("content-length:") + 15).split('\r').first().toInt();
            if (req.size() < sep + 4 + length)
                return;
            socket->readAll();
            ++requests;
            QByteArray payload;
            if (req.startsWith("POST /onvif/device_service ") && req.contains(">Events<"))
                payload = "<d:GetCapabilitiesResponse><d:Capabilities><t:Events><t:XAddr>" + origin.toUtf8() +
                          "/events</t:XAddr></t:Events></d:Capabilities></d:GetCapabilitiesResponse>";
            else if (req.startsWith("POST /events ") && req.contains("CreatePullPointSubscriptionRequest") &&
                     req.contains("PT600S") && req.contains(origin.toUtf8() + "/events</a:To>")) {
                ++created;
                currentPoint = "/pull?id=" + QByteArray::number(created);
                payload = "<e:CreatePullPointSubscriptionResponse><e:SubscriptionReference><a:Address>" +
                          (wrongHost ? QByteArray("http://127.0.0.2:1") : origin.toUtf8()) + currentPoint +
                          "</a:Address></e:SubscriptionReference>" + grant +
                          "</e:CreatePullPointSubscriptionResponse>";
            } else if (req.startsWith("POST " + currentPoint + " ") && req.contains("PullMessagesRequest") &&
                       req.contains(origin.toUtf8() + currentPoint + "</a:To>") &&
                       (req.contains(grant.isEmpty() ? "PT1M" : "PT1S") ||
                        (!remaining.isEmpty() && req.contains("PT1S")))) {
                ++pulls;
                payload =
                    "<e:PullMessagesResponse>" + remaining +
                    "<n:NotificationMessage><n:Message><t:Message>"
                    "<t:Source><t:SimpleItem Name=\"IsMotion\" Value=\"true\"/></t:Source>"
                    "<t:Data><t:SimpleItem Name=\"Unknown\" Value=\"true\"/>"
                    "<t:SimpleItem Name=\"IsMotion\" Value=\"invalid\"/>" +
                    simple +
                    "</t:Data></t:Message></n:Message></n:NotificationMessage></e:PullMessagesResponse>";
            } else
                invalid = true;
            const auto body = "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
                              "xmlns:e=\"http://www.onvif.org/ver10/events/wsdl\" "
                              "xmlns:t=\"http://www.onvif.org/ver10/schema\" "
                              "xmlns:n=\"http://docs.oasis-open.org/wsn/b-2\" "
                              "xmlns:a=\"http://www.w3.org/2005/08/addressing\" "
                              "xmlns:d=\"http://www.onvif.org/ver10/device/wsdl\"><s:Body>" +
                              payload + "</s:Body></s:Envelope>";
            auto reply = [socket, body] {
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            };
            if (hold && req.startsWith("POST /pull?")) {
                heldPoll = socket;
                oldPull = reply;
            } else if (hold && req.startsWith("POST /events ")) {
                heldCreation = socket;
                renewal = reply;
            } else
                reply();
        });
    });
    button->click();
    CHECK(status->text().contains("档案") && requests == 0 && store.save(profile));
    const auto count = [&] {
        QSqlQuery q(store.db);
        if (!q.exec("SELECT count(*) FROM diary WHERE module='告警' AND source='127.0.0.1'") || !q.next())
            return -1;
        return q.value(0).toInt();
    };
    const int baseline = count();
    CHECK(baseline >= 0);
    wrongHost = true;
    button->click();
    CHECK(waitFor([&] { return status->text().contains("同一设备"); }) && requests == 2);
    wrongHost = false;
    int received = 0;
    for (const auto &event : QStringList{"移动侦测", "移动结束", "触发报警", "报警恢复"}) {
        const bool motion = received < 2;
        const bool active = received % 2 == 0;
        const int seconds = received == 0 ? 3 : received == 1 ? 0 : 10000;
        QSettings().setValue("desktop/tipSeconds", seconds);
        simple = "<t:SimpleItem Name=\"" + QByteArray(motion ? "IsMotion" : "LogicalState") + "\" Value=\"" +
                 (active ? "true" : "false") + "\"/>";
        button->click();
        CHECK(waitFor([&] { return status->text().contains(event); }));
        CHECK(count() == baseline + ++received && !invalid && !timer->isActive());
        CHECK(notice->isVisible() == (seconds != 10000));
        if (seconds != 10000) {
            CHECK(notice->findChild<QLabel *>("tipCountdown")->isVisible() == (seconds == 3));
            CHECK(notice->findChild<QPlainTextEdit *>("tipBody")->toPlainText() == profile.name + event);
            CHECK(notice->grab().save(out.filePath("onvif-" + QString::number(seconds) + ".png")));
            console::dismissTips(&window);
        }
        CHECK(button->isEnabled() && button->text() == "停止订阅");
        if (received == 4) {
            CHECK(window.grab().save(out.filePath("onvif-disabled.png")));
            window.findChild<QAbstractButton *>("goto视频监控")->click();
            CHECK(!button->isVisible());
        } else {
            button->click();
        }
        CHECK(button->text() == "订阅事件（自动续订）");
    }
    const auto total = requests;
    spin(650);
    CHECK(total == requests && total == 14 && count() == baseline + 4);
    qInfo() << "PASS ONVIF loopback four transitions, filter, matching profile, stop and 10000 logs";

    // Workbench checking mode runs the alarm timer but never opens audio or beeps.
    const QByteArray motionOn = "<t:SimpleItem Name=\"IsMotion\" Value=\"1\"/>";
    const QByteArray motionOff = "<t:SimpleItem Name=\"IsMotion\" Value=\"0\"/>";
    const QByteArray inputOn = "<t:SimpleItem Name=\"LogicalState\" Value=\"true\"/>";
    const QByteArray inputOff = "<t:SimpleItem Name=\"LogicalState\" Value=\"false\"/>";
    const QByteArray shortLease = "<n:CurrentTime>2011-01-01T00:00:00Z</n:CurrentTime>"
                                  "<n:TerminationTime>2011-01-01T00:00:02Z</n:TerminationTime>";
    repeat->setCurrentIndex(repeat->findData(100));
    emit fleet.selected(profile, 5);
    CHECK(button->isVisible() && requests == total);
    grant = shortLease;
    simple = motionOn;
    const int before = created;
    button->click();
    CHECK(waitFor([&] { return status->text().contains("移动侦测"); }) && timer->isActive());
    CHECK(!notice->isVisible() && created == before + 1);
    // Deliver a final notification in the original long poll during renewal.
    hold = true;
    simple = motionOff;
    CHECK(window.grab().save(out.filePath("onvif-active.png")));
    CHECK(waitFor([&] { return oldPull && renewal; }, 4000));
    CHECK(created == before + 2 && !invalid && timer->isActive());
    oldPull();
    CHECK(waitFor([&] { return status->text().contains("移动结束"); }) && !timer->isActive());
    hold = false;
    simple = motionOn + inputOn;
    renewal();
    CHECK(waitFor([&] { return status->text().contains("触发报警"); }) && timer->isActive());
    CHECK(count() == baseline + 8 && !invalid);
    simple = motionOff;
    CHECK(waitFor([&] { return status->text().contains("移动结束"); }) && timer->isActive());
    // An ordinary alarm takes over a playing sound. Neither recovery nor Stop may silence it.
    controller->alarm("127.0.0.1");
    simple = inputOff;
    CHECK(waitFor([&] { return status->text().contains("报警恢复"); }) && timer->isActive());
    button->click();
    CHECK(timer->isActive());
    // The other order also keeps an ordinary alarm running when the operator clears ONVIF.
    simple = inputOn;
    button->click();
    CHECK(waitFor([&] { return status->text().contains("触发报警"); }) && timer->isActive());
    clear->click();
    CHECK(timer->isActive() && status->text().contains("已清除"));
    repeat->setCurrentIndex(repeat->findData(0));
    CHECK(!timer->isActive());
    repeat->setCurrentIndex(repeat->findData(100));
    button->click();
    CHECK(waitFor([&] { return timer->isActive(); }));
    window.findChild<QAbstractButton *>("goto视频监控")->click();
    CHECK(!button->isVisible() && !timer->isActive());
    const int afterLeave = requests;
    spin(2100);
    CHECK(requests == afterLeave && !invalid);
    qInfo() << "PASS ONVIF short lease, last old poll, new same-origin address, two sources, recovery,"
               " ordinary alarms in both orders, clear and leave";

    // Shortening announced by a PullMessages reply must also advance the refresh.
    emit fleet.selected(profile, 5);
    grant.clear();
    remaining = "<e:CurrentTime>2011-01-01T00:00:00Z</e:CurrentTime>"
                "<e:TerminationTime>2011-01-01T00:00:01Z</e:TerminationTime>";
    simple = motionOn;
    const int prior = pulls;
    button->click();
    CHECK(waitFor([&] { return timer->isActive(); }));
    wrongHost = true;
    CHECK(waitFor([&] { return status->text().contains("同一设备"); }, 3000));
    const int beforeBadLease = pulls;
    CHECK(!timer->isActive() && pulls > prior && pulls <= prior + 2 && !invalid);
    wrongHost = false;
    remaining.clear();
    // An invalid lease cannot start a rapid re-subscription loop.
    grant = "<n:CurrentTime>2011-01-01T00:00:00Z</n:CurrentTime>"
            "<n:TerminationTime>2011-01-01T00:00:00Z</n:TerminationTime>";
    button->click();
    CHECK(waitFor([&] { return status->text().contains("订阅时间无效"); }));
    CHECK(pulls == beforeBadLease && !timer->isActive());

    // Stop both outstanding requests. No late reply may resume the session.
    for (int operation = 0; operation < 4; ++operation) {
        grant = shortLease;
        hold = false;
        oldPull = renewal = {};
        button->click();
        CHECK(waitFor([&] { return timer->isActive(); }));
        hold = true;
        CHECK(waitFor([&] { return oldPull && renewal; }, 4000));
        const int expected = requests, logged = count();
        if (operation == 0)
            button->click();
        else if (operation == 1)
            clear->click();
        else if (operation == 2) {
            window.findChild<QAbstractButton *>("goto视频监控")->click();
            CHECK(!button->isVisible());
            emit fleet.selected(profile, 5);
            CHECK(button->isVisible());
        } else {
            profile.enabled = false;
            CHECK(store.save(profile));
            CHECK(status->text().contains("档案已变化"));
        }
        CHECK(!timer->isActive() && button->text() == "订阅事件（自动续订）");
        CHECK(waitFor(
            [&] {
                return (!heldPoll || heldPoll->state() == QAbstractSocket::UnconnectedState) &&
                       (!heldCreation || heldCreation->state() == QAbstractSocket::UnconnectedState);
            },
            2000));
        spin(700);
        CHECK(!invalid && requests == expected && count() == logged);
    }
    qInfo() << "PASS ONVIF shortened pull, changed origin, invalid time, manual stop, clear and"
               " disabled profile during renewal";
    return 0;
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
    CHECK(setTime(3) && click("monitorArchive"));
    CHECK(info->isVisible() && text->toPlainText().contains("没有此通道") && click("infoOk"));
    CHECK(setTime(10000) && click("monitorArchive") && info->isHidden());
    const QDir archive(temp.filePath("原版/masaic"));
    auto *archiveButton = window.findChild<QToolButton *>("monitorArchive");
    auto *choose = window.findChild<QAction *>("monitorArchiveDirectory");
    CHECK(archiveButton && choose && archiveButton->menu()->actions().contains(choose));
    for (auto *area : window.findChildren<QScrollArea *>())
        if (area->isAncestorOf(archiveButton))
            area->ensureWidgetVisible(archiveButton);
    video->selectChannel(2);
    CHECK(video->selectedChannel() == 2 && archive.mkpath("Ch2"));
    QFile metadata(archive.filePath("Ch2/show.ini"));
    CHECK(metadata.open(QIODevice::WriteOnly));
    metadata.write("[mosaic1]\nstart=0\nimagePathStart=../untrusted.jpg\n[mosaic5]\nstart=180\n");
    metadata.close();
    QImage sample(96, 32, QImage::Format_RGB32);
    sample.fill(Qt::red);
    CHECK(sample.save(archive.filePath("Ch2/mosaic1.jpg")));
    sample.fill(Qt::green);
    CHECK(sample.save(archive.filePath("Ch2/mosaic5.jpg")));
    bool chose = false;
    QTimer::singleShot(45, &window, [&] {
        auto *pick = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!pick)
            return;
        pick->setDirectory(archive.absolutePath());
        pick->selectFile(archive.absolutePath());
        QMetaObject::invokeMethod(pick, "accept");
        chose = !pick->isVisible();
        if (!chose)
            pick->reject();
    });
    choose->trigger();
    CHECK(chose && QSettings().value("video/masaicDirectory").toString() == archive.absolutePath());
    CHECK(click("monitorArchive") && !mosaic->pixmap().isNull() && mosaic->toolTip().contains("Ch2") &&
          mosaic->toolTip().contains("mosaic5.jpg"));
    const auto preview = mosaic->pixmap().toImage();
    CHECK(preview.pixelColor(preview.width() / 2, preview.height() / 4).red() > 200);
    CHECK(preview.pixelColor(preview.width() / 2, 3 * preview.height() / 4).green() > 200);
    CHECK(window.grab().save(output.filePath("archive.png")));
    CHECK(QFile::remove(archive.filePath("Ch2/mosaic1.jpg")));
    CHECK(QFile::remove(archive.filePath("Ch2/mosaic5.jpg")));
    CHECK(click("monitorArchive") && mosaic->pixmap().isNull() && mosaic->text().contains("读取失败"));
    video->selectChannel(1);
    CHECK(click("monitorArchive") && mosaic->pixmap().isNull() && mosaic->text().contains("没有此通道"));
    CHECK(info->isHidden());
    qInfo() << "PASS channel-specific show.ini, mosaic1/5 JPEG, missing file and disabled tip";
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
    CHECK(eventChecks(window, store, *fleet, output) == 0);
    window.close();
    CHECK(checkCapture(store, output) == 0);
    CHECK(checkLensTable(output) == 0);
    CHECK(checkStitching(output) == 0);
    qInfo() << "PASS timed and disabled notices, manual dismissal, confirmation isolation";
    return 0;
}
