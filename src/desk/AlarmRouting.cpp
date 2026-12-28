#include "Workbench.h"
#include "AlarmQueue.h"
#include "ClientDefaults.h"
#include "Language.h"
#include "device/DevicePage.h"
#include "onvif/OnvifPage.h"
#include "tofu/Stream.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"

void Workbench::bindAlarmSources() {
    connect(onvif, &OnvifPage::eventAlarm, this, [this](bool active) {
        if (active)
            signalAlarm(true);
        else if (eventAlarmPlaying) {
            alarmRepeat->stop();
            alarmClip.stop();
            alarmSoundsLeft = 0;
            eventAlarmPlaying = false;
        }
    });
    connect(&store, &Store::devicesChanged, onvif, [this] { onvif->checkSubscription(); });
    connect(&store, &Store::deviceRemoved, onvif, [this](const Profile &removed) {
        if (removed.kind == "IPC")
            onvif->checkSubscription(removed.name);
    });
    auto *style = findChild<QComboBox *>("desktop/imageAlarmStyle");
    auto *images = video->findChild<QCheckBox *>("videoAlarmPhoto");
    auto *movies = video->findChild<QCheckBox *>("videoAlarmMovie");
    auto *continuous = video->findChild<QCheckBox *>("videoAutoRecord");
    alarmQueue = new AlarmQueue(alerts, this);
    connect(alarmQueue, &AlarmQueue::prepend, this,
            [this](const QString &message) { report(message, true); });
    connect(alarmQueue, &AlarmQueue::openEvent, this, &Workbench::openAlarmRow);
    connect(video, &VideoPage::showAlarmImage, alarmQueue, &AlarmQueue::showLatest);
#ifdef Q_OS_WIN
    connect(video, &VideoPage::showChannelAlarmImage, alarmQueue, &AlarmQueue::showChannel);
#endif
    connect(style, &QComboBox::currentIndexChanged, alarmQueue, &AlarmQueue::cancelPending);
    connect(findChild<QComboBox *>("desktop/alarmDisplay"), &QComboBox::currentIndexChanged, alarmQueue,
            &AlarmQueue::cancelPending);
    connect(video, &VideoPage::selectedSourceChanged, this,
            [this, previous = video->selectedChannel(),
             source = video->selectedHost()](int channel, const QString &host) mutable {
                if (alarmGap == 0 && (previous != channel || source != host))
                    alarmQueue->cancelPending();
                previous = channel;
                source = host;
            });
    auto subscribe = [=] {
        const bool enabled = images->isChecked() || (movies->isChecked() && !continuous->isChecked());
        tofu->setAlarmUpload(style->currentIndex() == 1 && enabled);
    };
    connect(style, &QComboBox::currentIndexChanged, this, subscribe);
    for (auto *button : {images, movies, continuous})
        connect(button, &QCheckBox::toggled, this, subscribe);
    subscribe();
    connect(device, &DevicePage::alarm, this, [=](const QString &ip) {
        if (style->currentIndex() == 0)
            handleAlarm(ip, 0, {});
    });
    connect(tofu, &TofuPage::alarmImage, this, [=](const QString &ip, int port, const QByteArray &jpeg) {
        if (style->currentIndex() == 1 && !ip.isEmpty() && ip == tofu->currentHost() && port > 0 &&
            port == tofu->connectedPort() && !jpeg.isEmpty())
            handleAlarm(ip, port, jpeg);
    });
}

void Workbench::handleAlarm(const QString &ip, int dataPort, const QByteArray &jpeg) {
    const bool upload = dataPort != 0;
    const int channel = eventChannel(ip, dataPort);
    qint64 id = 0;
    QImage thumb;
    if (upload) {
        tofu::Frame frame;
        frame.jpeg = jpeg;
        frame.size = tofu::imageSize(jpeg);
        if (frame.size.isEmpty())
            return;
        thumb = tofu::preview(frame);
        if (thumb.isNull()) {
            report(ui::text("设备告警图无法解码，未保存"));
            return;
        }
        const bool save = video->findChild<QCheckBox *>("videoAlarmPhoto")->isChecked();
        // Uploaded JPEGs have no minimum interval. Only grabbing from live video has a 200 ms floor.
        const auto gap = 1000 * qBound(0, QSettings().value("desktop/alarmPhotoGap", clientDefaults::photoGap).toInt(), 3600);
        const auto source = ip + "/" + QString::number(dataPort);
        QJsonObject info{{"ControlType", "Alarm8089"},
                         {"Command", "EB 92 04"},
                         {"Port", dataPort},
                         {"Width", frame.size.width()},
                         {"Height", frame.size.height()}};
        if (channel)
            info.insert("Channel", channel);
        if (save && (gap == 0 || source != lastUploadSource || !lastUpload.isValid() ||
                     lastUpload.elapsed() >= gap)) {
            const auto file = video->saveAlarmUpload(channel, jpeg);
            if (file.isEmpty()) {
                report(ui::text("设备告警图保存失败，请检查告警图片目录"));
                info.insert("Saved", false);
            } else {
                lastUploadSource = source;
                lastUpload.start();
                info.insert("Saved", true);
                info.insert("File", QFileInfo(file).fileName());
                report(ui::text("已保存设备告警图  ·  ") + QFileInfo(file).fileName());
            }
        } else {
            // An intentionally skipped image is distinct from a failed disk write.
            info.insert("SnapshotSkipped", save ? "interval" : "disabled");
            if (save)
                info.insert("SnapshotGapSeconds", gap / 1000);
        }
        if (store.ingest(ip, info, &id, channel))
            store.log("告警", "收到 EB 92 04 设备告警图", ip, channel);
    } else
        id = store.alarm(ip, channel);
    // An uploaded picture is already the alarm snapshot. Only recording may need the preview.
    video->alarm(ip, !upload);
    signalAlarm();
    if (alarmGap > 0 && lastAlarm.isValid() && lastAlarm.elapsed() < 1000 * alarmGap)
        return;
    int displayChannel = channel;
    if (!upload && video->findChild<QCheckBox *>("videoAlarmPhoto")->isChecked()) {
        int captured = 0;
        thumb = video->alarmFrame(ip, &captured);
        if (channel && channel != captured)
            thumb = {};
        else if (!thumb.isNull())
            displayChannel = captured;
    }
    if (alarmGap == 0 &&
        (displayChannel ? displayChannel != video->selectedChannel() : video->selectedHost() != ip))
        return;
    lastAlarm.start();
    const auto message = (upload ? QString("设备告警图  ·  ") : QString("设备告警  ·  ")) + ip;
    alarmQueue->append(message, id, displayChannel, ip, thumb);
}
