#pragma once
#include "video/SoundButton.h"
#include "desk/ConsoleStyle.h"

#ifdef Q_OS_WIN
static int checkWindowsAlarmDuration() {
    QTemporaryDir folder;
    REQUIRE(folder.isValid());
    const media::Source source{media::Source::Demo, {}, 8};
    REQUIRE(!source.arguments(true).contains("-t") && !source.arguments(true, 60).contains("-t"));
    REQUIRE(source.arguments(true).startsWith("-stdin"));
    REQUIRE(source.arguments(false).startsWith("-nostdin"));
    const media::Source network{media::Source::Http, "http://127.0.0.1:8080/media"};
    const auto args = network.arguments(true);
    REQUIRE(args.startsWith("-nostdin") && args.contains("pipe:0") && !args.contains(network.location));
    REQUIRE(args.value(args.indexOf("-frag_duration") + 1) == "100000");
    REQUIRE(network.arguments(true, 60).join(' ').contains("frag_duration=100000"));
    QString failure;
    media::Channel channel;
    QObject::connect(&channel, &media::Channel::status, &channel, [&](const QString &text, bool warning) {
        if (warning)
            failure = text;
    });
    REQUIRE(channel.start(source, media::tool("ffmpeg")));
    REQUIRE(waitFor([&] { return channel.ready(); }));
    QString previous;
    for (int seconds : {2, 1}) {
        const auto start = channel.react(folder.path(), true, seconds, {}, 60, 0);
        const QString path = channel.writingFile();
        REQUIRE(start.started && !start.extended && channel.automatic() && !channel.continuous());
        REQUIRE(!path.isEmpty() && path != previous);
        REQUIRE(start.photo.isEmpty() == (seconds == 1));
        const auto duplicate = channel.react(folder.path(), true, 10, {}, 60, 0);
        REQUIRE(!duplicate.started && !duplicate.extended && duplicate.photo.isEmpty());
        if (seconds == 2) {
            spin(400);
            const auto later = channel.react(folder.path(), true, 10, {}, 0, 0);
            REQUIRE(!later.started && !later.extended && !later.photo.isEmpty() && later.photo != start.photo);
            REQUIRE(channel.automatic() && channel.writingFile() == path);
        }
        REQUIRE(waitFor([&] { return !channel.recording(); }, seconds * 1000 + 3000));
        REQUIRE(!channel.automatic() && channel.lastMovie() == path && failure.isEmpty());
        QProcess probe;
        probe.start(media::tool("ffprobe"), {"-v", "error", "-show_entries", "format=duration", "-of",
                                             "default=nw=1:nk=1", path});
        REQUIRE(probe.waitForFinished(5000) && probe.exitCode() == 0);
        const double duration = probe.readAllStandardOutput().trimmed().toDouble();
        qInfo() << "Windows alarm clip target" << seconds << "s, measured" << duration << "s";
        REQUIRE(qAbs(duration - seconds) <= 0.04); // One frame at the demo source's 25 fps.
        previous = path;
    }
    REQUIRE(QDir(folder.path()).entryList({"ALARM-*.mp4"}).size() == 2);
    REQUIRE(QDir(folder.path()).entryList({"ALARM-*.jpg"}).size() == 2);
    // Manual stop must leave the preview running, and a pending timeout from
    // the prior recording must never terminate a new one on the same channel.
    for (int take = 0; take < 2; ++take) {
        REQUIRE(channel.record(folder.path()));
        const QString file = channel.writingFile();
        REQUIRE(!file.isEmpty() && file != previous);
        spin(2150);
        REQUIRE(channel.recording() && channel.ready());
        QElapsedTimer stopped;
        stopped.start();
        channel.stopRecording();
        channel.stopRecording();
        REQUIRE(waitFor([&] { return !channel.recording(); }, 1400));
        REQUIRE(channel.ready() && channel.lastMovie() == file && failure.isEmpty());
        qInfo() << "Windows manual recording stop ms" << stopped.elapsed();
        QProcess decode;
        decode.start(media::tool("ffmpeg"), {"-nostdin", "-v", "error", "-xerror", "-i", file,
                                            "-map", "0:v:0", "-f", "null", "-"});
        REQUIRE(decode.waitForFinished(5000) && decode.exitCode() == 0);
        previous = file;
    }
    qInfo() << "PASS Windows consecutive manual stops, preview retained and full decode";
    channel.stop();
    channel.waitForStop(2000);
    qInfo() << "PASS Windows fixed alarm clips (2 s, 1 s), independent snapshots and rearming after close";
    return 0;
}
#endif

static int checkExtensionButtons(const QString &folder, const QString &url, bool fullDuration) {
    console::theme();
    QTemporaryDir media;
    REQUIRE(media.isValid());
    REQUIRE(QDir().mkpath(folder));
    QSettings().setValue("video/folder", media.path());
    QSettings().setValue("video/layout", 4);
    VideoPage page;
    page.resize(940, 580);
    page.show();
    spin(50);
    const auto tool = [&](QString id) { return page.findChild<QToolButton *>(id); };
    const auto click = [&](QString id) { page.findChild<QPushButton *>(id)->click(); };
    const auto check = [&](QString id) { return page.findChild<QCheckBox *>(id); };
    const auto combo = [&](QString id) { return page.findChild<QComboBox *>(id); };
    for (int count : {25, 36, 64})
        page.setLayoutEnabled(count, true);
    tool("videoLayout64")->click();
    spin(70);
    REQUIRE(page.grab().save(folder + "/layout64.png"));
    for (int count : {25, 36, 64})
        page.setLayoutEnabled(count, false);
    auto *segment = combo("videoSegment");
    auto *save = check("videoAutoRecord");
    auto *patrol = tool("videoPatrol");
    auto *sound = tool("videoSound");
    auto *mode = combo("videoMode");
    auto *configure = tool("videoConfigure");
    auto *record = tool("videoRecord");
    configure->click();
    auto *dialog = qobject_cast<QDialog *>(mode->window());
    REQUIRE(dialog && !save->isChecked() && !check("videoAudioDefault")->isChecked());
    REQUIRE(segment->currentData() == 3 && !patrol->isEnabled());
    auto *hardware = combo("videoHardware");
    REQUIRE(hardware->currentData().toString() == "none");
    QProcess capabilities;
    capabilities.start(media::tool("ffmpeg"), {"-hide_banner", "-hwaccels"});
    REQUIRE(capabilities.waitForFinished(3000));
    const auto advertised = capabilities.readAllStandardOutput().split('\n');
    auto *choices = qobject_cast<QStandardItemModel *>(hardware->model());
    REQUIRE(choices);
    REQUIRE(waitFor(
        [&] {
            for (int i = 2; i < hardware->count(); ++i) {
                bool supported = false;
                for (const auto &line : advertised)
                    supported |= line.trimmed() == hardware->itemData(i).toByteArray();
                if (choices->item(i)->isEnabled() != supported)
                    return false;
            }
            return true;
        },
        5000));
    for (int i = 1; i < hardware->count(); ++i) {
        if (!choices->item(i)->isEnabled())
            continue;
        hardware->setCurrentIndex(i);
        const auto selected = media::selectedDecoder();
        REQUIRE(selected == hardware->itemData(i).toString());
        media::Source requested{media::Source::Tcp, "rtsp://127.0.0.1/camera"};
        requested.hardware = selected;
        const auto args = requested.arguments(false);
        REQUIRE(args.contains("-hwaccel") && args.at(args.indexOf("-hwaccel") + 1) == selected);
        REQUIRE(!requested.arguments(true).contains("-hwaccel"));
    }
    hardware->setCurrentIndex(0);
    REQUIRE(media::selectedDecoder() == "none");
    for (int minutes : {3, 5, 10, 2}) {
        segment->setCurrentIndex(segment->findData(minutes));
        REQUIRE(segment->currentData().toInt() == minutes);
    }
    page.findChild<QSpinBox *>("videoPatrolSeconds")->setValue(1);
    save->click();
    REQUIRE(save->isChecked() && !segment->isEnabled() && !check("videoAlarmMovie")->isEnabled());
    spin(60);
    REQUIRE(dialog->grab().save(folder + "/video-options.png"));
    mode->setCurrentIndex(3);
    click("videoStart");
    REQUIRE(waitFor(
        [&] { return record->isChecked() && !record->isEnabled() && !page.previewFrame(1).isNull(); }));
    const auto movies = [&] { return QDir(media.path()).entryList({"*.mp4"}, QDir::Files, QDir::Name); };
    REQUIRE(movies().size() == 1);
    if (fullDuration) {
        REQUIRE(waitFor([&] { return movies().size() == 2; }, 130000));
        qInfo() << "First segment completed at the two-minute boundary";
    }
    spin(1800);
    configure->click();
    save->click();
    REQUIRE(waitFor([&] { return !record->isChecked() && record->isEnabled(); }));
    REQUIRE(check("videoAlarmMovie")->isEnabled());
    dialog->reject();
    REQUIRE(movies().size() == (fullDuration ? 2 : 1));
    for (const auto &file : movies()) {
        QProcess decode;
        decode.start(media::tool("ffmpeg"), {"-nostdin", "-v", "error", "-xerror", "-i", media.filePath(file),
                                             "-map", "0:v:0", "-f", "null", "-"});
        REQUIRE(decode.waitForFinished(30000) && decode.exitCode() == 0);
        QProcess inspect;
        inspect.start(media::tool("ffprobe"), {"-v", "error", "-show_entries", "format=duration", "-of",
                                               "default=nw=1:nk=1", media.filePath(file)});
        REQUIRE(inspect.waitForFinished(5000) && inspect.exitCode() == 0);
        const double seconds = inspect.readAllStandardOutput().trimmed().toDouble();
        qInfo() << "Automatic recording duration" << seconds << "seconds";
        REQUIRE(seconds > 0.7);
        if (fullDuration && file == movies().first())
            REQUIRE(seconds >= 119.8 && seconds < 121.1);
    }
    if (fullDuration)
        return 0;
#ifdef Q_OS_WIN
    // Even if automatic recording cannot open its destination, a ready channel must not
    // fall back to manual recording. Use an existing test file as the invalid directory.
    QSettings().setValue("media/video", media.filePath(movies().first()));
    save->click();
    REQUIRE(save->isChecked() && !record->isChecked() && !record->isEnabled());
    QSettings().remove("media/video");
    REQUIRE(QMetaObject::invokeMethod(record, "clicked", Qt::DirectConnection, Q_ARG(bool, false)));
    REQUIRE(!record->isChecked() && movies().size() == 1);
    save->click();
    REQUIRE(!save->isChecked() && record->isEnabled() && segment->currentData() == 2);
#endif
    REQUIRE(!patrol->isEnabled());
    page.selectChannel(7);
    configure->click();
    mode->setCurrentIndex(3);
    click("videoStart");
    REQUIRE(waitFor([&] { return !page.previewFrame(7).isNull() && patrol->isEnabled(); }));
    int switches = 0;
    QObject::connect(&page, &VideoPage::pollSwitching, &page, [&] { ++switches; });
    patrol->click();
    REQUIRE(patrol->isChecked() && tool("videoLayout1")->isChecked());
    REQUIRE(waitFor([&] { return switches == 1 && page.selectedChannel() == 1; }, 1800));
    REQUIRE(waitFor([&] { return switches == 2 && page.selectedChannel() == 7; }, 1800));
    REQUIRE(page.grab().save(folder + "/patrol.png"));
    patrol->click();
    spin(1100);
    REQUIRE(switches == 2 && !patrol->isChecked());
    REQUIRE(!page.previewFrame(1).isNull() && !page.previewFrame(7).isNull());
    patrol->click();
    tool("videoLayout4")->click();
    REQUIRE(!patrol->isChecked() && tool("videoLayout4")->isChecked());
    patrol->click();
    page.setPlayback(true);
    REQUIRE(!patrol->isChecked());
    page.setPlayback(false);
    auto *first = page.findChild<QWidget *>("videoTile1");
    REQUIRE(context(first, "放大画面") && tool("videoLayout1")->isChecked());
    REQUIRE(context(first, "恢复分屏") && tool("videoLayout4")->isChecked());
    QObject::connect(&page, &VideoPage::fullscreenRequested, &page, &VideoPage::setFullScreenMode);
    REQUIRE(context(first, "全屏监控") && tool("videoFull")->isChecked());
    REQUIRE(context(first, "退出全屏 (Esc)") && !tool("videoFull")->isChecked());
    REQUIRE(context(first, "视频接入与录像设置…") && dialog->isVisible());
    click("videoCloseSettings");
    REQUIRE(!dialog->isVisible());
    QTemporaryDir clips;
    REQUIRE(clips.isValid());
    QSettings().setValue("media/photo", clips.path());
    QSettings().setValue("media/video", clips.path());
    REQUIRE(context(first, "抓图") && context(first, "全部抓图"));
    REQUIRE(QDir(clips.path()).entryList({"CH01-*.jpg"}).size() == 2);
    REQUIRE(QDir(clips.path()).entryList({"CH07-*.jpg"}).size() == 1);
    REQUIRE(context(first, "录像") && record->isChecked());
#ifdef Q_OS_WIN
    auto *alarmMovie = check("videoAlarmMovie");
    alarmMovie->click();
    REQUIRE(alarmMovie->isChecked() && record->isEnabled() && record->isChecked());
#endif
    spin(1400);
    REQUIRE(context(first, "结束录像") && waitFor([&] { return !record->isChecked(); }));
#ifdef Q_OS_WIN
    REQUIRE(!record->isEnabled() && !context(first, record->toolTip()));
    record->click();
    REQUIRE(QMetaObject::invokeMethod(record, "clicked", Qt::DirectConnection, Q_ARG(bool, false)));
    REQUIRE(!record->isChecked());
    page.selectChannel(7);
    REQUIRE(!record->isEnabled() && !record->isChecked());
    alarmMovie->click();
    REQUIRE(!alarmMovie->isChecked() && record->isEnabled() && !record->isChecked());
    page.selectChannel(1);
    REQUIRE(record->isEnabled() && !record->isChecked());
    qInfo() << "PASS Windows manual recording interlock for automatic and alarm modes, including tile menu";
#endif
    REQUIRE(QDir(clips.path()).entryList({"CH01-*.mp4"}).size() == 1);
    REQUIRE(context(first, "停止当前通道") && waitFor([&] { return page.channelIdle(1); }));
    REQUIRE(!page.channelIdle(7));
    REQUIRE(context(first, "全部停止") && page.channelIdle(7));
    page.selectChannel(1);
    configure->click();
    mode->setCurrentIndex(3);
    click("videoStart");
    REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull(); }));
    configure->click();
    REQUIRE(dialog->isVisible());
    click("videoAllPhotos");
    REQUIRE(QDir(clips.path()).entryList({"CH01-*.jpg"}).size() == 3);
    REQUIRE(QDir(clips.path()).entryList({"CH07-*.jpg"}).size() == 1);
    click("videoStop");
    REQUIRE(waitFor([&] { return page.channelIdle(1); }));
    click("videoCloseSettings");
    QSettings().remove("media/photo");
    QSettings().remove("media/video");
    qInfo() << "PASS automatic recording, disabled manual overwrite, timer cycle 7-1-7, manual and page "
               "cancellation";

#ifdef Q_OS_WIN
    REQUIRE(checkWindowsAlarmDuration() == 0);
#endif

    // Accelerated segment boundary checks use the production muxer with a short test interval.
    QTemporaryDir segments;
    REQUIRE(segments.isValid());
    media::Channel split;
    REQUIRE(split.start({media::Source::Demo, {}, 8}, media::tool("ffmpeg")));
    REQUIRE(waitFor([&] { return split.ready(); }));
    REQUIRE(split.record(segments.path(), false, 1));
    REQUIRE(split.continuous());
    REQUIRE(waitFor([&] { return QDir(segments.path()).entryList({"*.mp4"}).size() >= 3; }));
    spin(900);
    split.stop();
    split.waitForStop(2000);
    const auto parts = QDir(segments.path()).entryList({"*.mp4"}, QDir::Files, QDir::Name);
    for (int i = 0; i < 3; ++i) {
        QProcess decode;
        decode.start(media::tool("ffmpeg"),
                     {"-nostdin", "-v", "error", "-xerror", "-i", segments.filePath(parts[i]), "-map",
                      "0:v:0", "-f", "null", "-"});
        REQUIRE(decode.waitForFinished(5000) && decode.exitCode() == 0);
    }
    qInfo() << "PASS decode first three independent MP4 segments";

    REQUIRE(QUrl(url).host() == "127.0.0.1");
    configure->click();
    check("videoDirectPreview")->click();
    check("videoAudioDefault")->click();
    REQUIRE(check("videoAudioDefault")->isChecked());
#ifdef Q_OS_WIN
    auto *showSound = check("videoShowSoundButton");
    REQUIRE(sound && sound->isHidden() && showSound && showSound->isVisible() && !showSound->isChecked());
    showSound->click();
    REQUIRE(sound->isVisible());
#endif
    dialog->reject();
    auto *state = page.findChild<QLabel *>("videoAudioState");
    auto *volume = page.findChild<QSlider *>("videoVolume");
    auto *channelAudio = check("videoChannelAudio");
    auto *mute = page.findChild<QPushButton *>("videoMute");
    auto *popup = page.findChild<QFrame *>("videoSoundPanel");
    QObject::connect(&page, &VideoPage::activity, &page, [](const QString &s) { qInfo() << s; });
    const bool legacy = qEnvironmentVariableIsSet("VIDEO_OLD_FFMPEG");
    configure->click();
    mode->setCurrentIndex(0);
    // Exercise the direct RTSP path with both audio settings and an independent recorder.
    combo("videoImageFlag")->setCurrentIndex(3);
    REQUIRE(media::selectedImageFlag() == 3);
    auto *address = page.findChild<QLineEdit *>("videoLocation");
    address->setText(url);
    bool opened = false;
    QTimer::singleShot(90, &page, [&] {
        auto *prompt = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!prompt)
            return;
        auto *accept = prompt->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        opened = !accept->isEnabled();
        prompt->findChild<QLineEdit *>("videoAuthUser")->setText("local-qa");
        prompt->findChild<QLineEdit *>("videoAuthPassword")->setText("private@local");
        opened = opened && accept->isEnabled();
        if (legacy)
            prompt->reject();
        else
            accept->click();
    });
    click("videoAuth");
    REQUIRE(opened);
    if (legacy)
        click("videoStart");
    REQUIRE(
        waitFor([&] { return !page.previewFrame(1).isNull() && state->text() == "已接收本路音频"; }, 12000));
    REQUIRE(address->text().isEmpty());
    page.findChild<QToolButton *>("videoLayout4")->click();
    auto *rtsp = page.findChild<QWidget *>("videoTile1");
    auto *blank = page.findChild<QWidget *>("videoTile4");
    dragTo(rtsp, centerOf(blank));
    REQUIRE(page.selectedChannel() == 4 && page.selectedHost() == "127.0.0.1" && page.channelIdle(1));
    dragTo(rtsp, centerOf(blank));
    REQUIRE(page.selectedChannel() == 1 && page.selectedHost() == "127.0.0.1" && page.channelIdle(4));
    sound->click();
#ifdef Q_OS_WIN
    REQUIRE(volume->isVisible() && volume->minimum() == 0 && volume->maximum() == 99 &&
            volume->value() == 99 && mute->isChecked() && channelAudio->isChecked());
    REQUIRE(QSettings().value("video/soundValue", 100).toInt() == 100);
    volume->setValue(0);
    REQUIRE(QSettings().value("video/soundValue").toInt() == 0);
    volume->setValue(100);
    REQUIRE(QSettings().value("video/soundValue").toInt() == 99);
    qInfo() << "PASS Windows monitor slider 0..99, unmodified startup gain 100";
#else
    REQUIRE(volume->isVisible() && volume->value() == 100 && mute->isChecked() && channelAudio->isChecked());
#endif
    volume->setValue(37);
    mute->click();
    spin(350);
    REQUIRE(!mute->isChecked() && state->text() == "已接收本路音频");
    REQUIRE(popup->grab().save(folder + "/volume.png"));
    mute->click();
    REQUIRE(mute->isChecked() && volume->value() == 37);
    popup->hide();
    record->click();
    REQUIRE(waitFor([&] { return record->isChecked() && !channelAudio->isEnabled(); }));
    spin(3500);
#ifdef Q_OS_WIN
    QElapsedTimer rtspStop;
    rtspStop.start();
#endif
    record->click();
    REQUIRE(waitFor([&] { return !record->isChecked() && channelAudio->isEnabled(); }));
#ifdef Q_OS_WIN
    qInfo() << "Windows RTSP recording stop ms" << rtspStop.elapsed();
    REQUIRE(rtspStop.elapsed() < 1400);
    REQUIRE(!page.previewFrame(1).isNull());
#endif
    REQUIRE(movies().size() == 2);
    QProcess probe;
    probe.start(media::tool("ffprobe"), {"-v", "error", "-show_entries", "stream=codec_name", "-of",
                                         "default=nw=1:nk=1", media.filePath(movies().last())});
    REQUIRE(probe.waitForFinished(5000) && probe.exitCode() == 0);
    const auto codecs = probe.readAllStandardOutput();
    REQUIRE(codecs.contains("aac") && codecs.contains("h264"));
#ifdef Q_OS_WIN
    QProcess verifyMovie;
    verifyMovie.start(media::tool("ffmpeg"), {"-nostdin", "-v", "error", "-xerror", "-i",
                                             media.filePath(movies().last()), "-map", "0:v:0", "-map",
                                             "0:a:0", "-f", "null", "-"});
    REQUIRE(verifyMovie.waitForFinished(5000) && verifyMovie.exitCode() == 0);
    qInfo() << "PASS Windows RTSP stop, live preview retained and complete H264/AAC decode";
#endif
    sound->click();
    channelAudio->click();
    REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull() && state->text() == "本路未接收音频"; }));
    REQUIRE(!channelAudio->isChecked());
    REQUIRE(page.previewFrame(1).format() == QImage::Format_RGB888);
    popup->hide();
    REQUIRE(context(first, "videoSourceAudio"));
    REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull() && state->text() == "已接收本路音频"; }));
    REQUIRE(channelAudio->isChecked());
    popup->hide();
#ifdef Q_OS_WIN
    configure->click();
    showSound->click();
    dialog->reject();
    REQUIRE(sound->isHidden() && !popup->isVisible() && channelAudio->isChecked());
    REQUIRE(mute->isChecked() && volume->value() == 37 && QSettings().value("video/soundValue").toInt() == 37 &&
            QSettings().value("video/soundMute", false).toBool());
#endif
    tool("videoEnd")->click();
    REQUIRE(waitFor([&] { return page.channelIdle(1); }));
    configure->click();
    check("videoAudioDefault")->click();
    dialog->reject();
    REQUIRE(page.playStream(url, {}, {}, false));
    REQUIRE(waitFor([&] { return !page.previewFrame(1).isNull() && state->text() == "已接收本路音频"; }));
    QTemporaryDir alarms;
    REQUIRE(alarms.isValid());
    QSettings().setValue("media/alarmPhoto", alarms.path());
    QSettings().setValue("media/alarmVideo", alarms.path());
    QSettings().setValue("desktop/alarmPhotoGap", 60);
    QSettings().setValue("desktop/alarmMovieGap", 60);
    configure->click();
    check("videoAlarmPhoto")->click();
    check("videoAlarmMovie")->click();
    auto *alarmSeconds = page.findChild<QSpinBox *>("videoAlarmSeconds");
    REQUIRE(alarmSeconds->isEnabled());
    alarmSeconds->setValue(8);
    const auto countPhotos = [&] { return QDir(alarms.path()).entryList({"ALARM-*.jpg"}).size(); };
    int captured = 0;
    REQUIRE(page.alarmFrame("127.0.0.2", &captured).isNull() && !captured &&
            !page.alarmFrame("127.0.0.1", &captured).isNull() && captured == 1);
    page.alarm("127.0.0.2");
    REQUIRE(!countPhotos() && !record->isChecked());
    page.alarm("127.0.0.1");
    REQUIRE(countPhotos() == 1 && record->isChecked());
    const auto *indicator = page.findChild<QPushButton *>("btnAlarm");
    REQUIRE(indicator && indicator->isHidden() && indicator->styleSheet().isEmpty());
    spin(3000);
    check("videoAlarmMovie")->click();
    REQUIRE(waitFor([&] { return !record->isChecked(); }));
    check("videoAlarmMovie")->click();
    page.alarm("127.0.0.1");
    REQUIRE(countPhotos() == 1 && !record->isChecked());
    QSettings().setValue("desktop/alarmPhotoGap", 0);
    QSettings().setValue("desktop/alarmMovieGap", 0);
    page.alarm("127.0.0.1");
    page.alarm("127.0.0.1");
    REQUIRE(countPhotos() == 2 && record->isChecked());
    spin(300);
    page.alarm("127.0.0.1");
    REQUIRE(countPhotos() == 3);
    spin(2700);
    check("videoAlarmMovie")->click();
    check("videoAlarmPhoto")->click();
    REQUIRE(waitFor([&] { return !record->isChecked(); }));
    REQUIRE(QDir(alarms.path()).entryList({"ALARM-*.mp4"}).size() == 2);
    QSettings().remove("media/alarmPhoto");
    QSettings().remove("media/alarmVideo");
    qInfo() << "PASS paired alarm controls, 60-second suppression, zero interval and 200 ms image floor";
    click("videoStopAll");
    REQUIRE(page.channelIdle(1));
    click("videoCloseSettings");
    for (const auto &key : QSettings().allKeys()) {
        const auto value = QSettings().value(key).toString();
        REQUIRE(!value.contains("local-qa") && !value.contains("private@local") &&
                !value.contains("rtsp://"));
    }
    qInfo()
        << "PASS default mute, 37% volume, per-source audio restarts, persistence and AAC + H264 recording";

    media::Channel audio;
    media::Source file{media::Source::Local, media.filePath(movies().last())};
    file.audio = true;
    file.hardware = "invalid_decoder";
    QString failure;
    QObject::connect(&audio, &media::Channel::status, &page, [&](const QString &status, bool warning) {
        if (warning)
            failure = status;
    });
    REQUIRE(audio.start(file, media::tool("ffmpeg")));
    REQUIRE(waitFor([&] { return !audio.active() && !audio.retryAllowed(); }));
    REQUIRE(failure.contains("软件解码"));
    hardware->setCurrentIndex(1);
    file.hardware = media::selectedDecoder();
    REQUIRE(file.hardware == "auto");
    REQUIRE(audio.start(file, media::tool("ffmpeg")));
    REQUIRE(audio.source().imageFlag == 3 && audio.source().arguments(false).contains("-re"));
    REQUIRE(waitFor([&] { return audio.audioBytes() > 0 && audio.ready(); }));
    REQUIRE(audio.outputBytes() == 0);
    audio.setSound(37);
    REQUIRE(waitFor([&] { return audio.audioAvailable() && audio.outputBytes() > 0; }));
    REQUIRE(audio.soundLevel() == 37);
    audio.setSound(0);
    REQUIRE(!audio.outputBytes() && audio.audioAvailable());
    audio.stop();
    audio.waitForStop(800);
    hardware->setCurrentIndex(0);
    qInfo() << "PASS decoder choices match FFmpeg capabilities, unsupported decoder is terminal, automatic "
               "fallback decodes";

    page.setPlayback(true);
    tool("playbackMovies")->click();
    click("playbackSearch");
    auto *table = page.findChild<QTableWidget *>();
    REQUIRE(table->rowCount() == 2);
    auto *hint = page.findChild<QLabel *>("playbackHint");
    auto *notice = page.findChild<QLabel *>("playbackNotice");
    REQUIRE(hint && hint->isVisible() && hint->text().contains("单击勾选") &&
            hint->text().contains("双击打开") && notice);
    int row = table->item(0, 0)->text() == movies().last() ? 0 : 1;
    spin(60);
    auto *viewport = table->viewport();
    const auto point = viewport->mapToGlobal(table->visualItemRect(table->item(row, 0)).center());
    mouseAt(viewport, QEvent::MouseButtonPress, point);
    mouseAt(viewport, QEvent::MouseButtonRelease, point);
    mouseAt(viewport, QEvent::MouseButtonDblClick, point);
    mouseAt(viewport, QEvent::MouseButtonRelease, point);
    REQUIRE(waitFor([&] { return !page.previewFrame(0).isNull(); }));
    REQUIRE(table->currentRow() == row && table->item(row, 0)->checkState() == Qt::Unchecked);
    auto *playSound = page.findChild<media::SoundButton *>("playbackSound");
    auto *playPanel = page.findChild<QFrame *>("playbackSoundPanel");
    auto *playMute = page.findChild<QPushButton *>("playbackMute");
    auto *playVolume = page.findChild<QSlider *>("playbackVolume");
    REQUIRE(playSound && playSound->isVisible() && !playPanel->isVisible());
    REQUIRE(playVolume && playVolume->maximum() == 100);
    playSound->click();
    REQUIRE(playPanel->isVisible() && playMute->isVisible() && playMute->isChecked());
    auto *playState = page.findChild<QLabel *>("playbackAudioState");
    REQUIRE(waitFor([&] { return playState->text() == "录像包含音轨"; }));
    playVolume->setValue(45);
    REQUIRE(playSound->level() == 0 && QSettings().value("playback/soundValue").toInt() == 45);
    click("playbackMute");
    spin(150);
    REQUIRE(!playMute->isChecked() && !QSettings().value("playback/soundMute", true).toBool());
    REQUIRE(playSound->level() == 45 && playState->text() == "录像包含音轨");
    REQUIRE(mute->isChecked() && volume->value() == 37);
    click("playbackMute");
    REQUIRE(playMute->isChecked() && QSettings().value("playback/soundMute", false).toBool());
    REQUIRE(playSound->level() == 0 && playVolume->value() == 45);
    playPanel->hide();
    REQUIRE(page.grab().save(folder + "/media-review.png"));
    click("playbackToggle");
    auto *toggle = page.findChild<QPushButton *>("playbackToggle");
    REQUIRE(toggle->text() == "播放");
    const auto filename = table->item(row, 0)->text();
    REQUIRE(hint->isVisible() && notice->toolTip().endsWith(filename));
    REQUIRE(notice->text().startsWith("已暂停") && notice->text().endsWith(filename.right(6)));
    REQUIRE(notice->fontMetrics().horizontalAdvance(notice->text()) <= notice->contentsRect().width());
    auto *progress = page.findChild<QSlider *>("playbackProgress");
    REQUIRE(waitFor([&] { return progress->isEnabled(); }));
    auto seek = [&](int x) {
        const auto point = progress->mapToGlobal(QPoint(x, progress->height() / 2));
        mouseAt(progress, QEvent::MouseButtonPress, point);
        mouseAt(progress, QEvent::MouseButtonRelease, point);
    };
    const auto before = page.previewFrame(0);
    const int seekWidth = progress->width();
    REQUIRE(seekWidth >= 120);
    seek(progress->width() / 2);
    REQUIRE(waitFor([&] { return !page.previewFrame(0).isNull() && page.previewFrame(0) != before; }));
    const auto frozen = page.previewFrame(0);
    const int middle = progress->value();
    REQUIRE(middle > 4300 && middle < 5700);
    spin(450);
    REQUIRE(toggle->text() == "播放" && notice->text().startsWith("已暂停"));
    REQUIRE(progress->value() == middle && page.previewFrame(0) == frozen);
    REQUIRE(progress->width() == seekWidth);
    REQUIRE(page.grab().save(folder + "/paused-seek.png"));
    seek(progress->width() - 1);
    REQUIRE(waitFor([&] { return !page.previewFrame(0).isNull() && page.previewFrame(0) != frozen; }));
    REQUIRE(progress->value() == 10000 && toggle->text() == "播放");
    // Supersede a pending preview before it can return. The last click wins.
    seek(progress->width() / 4);
    seek(progress->width() / 2);
    REQUIRE(waitFor([&] { return page.previewFrame(0) == frozen; }));
    REQUIRE(progress->value() == middle && toggle->text() == "播放");
    click("playbackToggle");
    REQUIRE(toggle->text() == "暂停");
    REQUIRE(waitFor([&] { return progress->value() > middle + 100 && toggle->text() == "暂停"; }));
    qInfo() << "PASS playback instructions, file tooltip, paused frame seek, end, rapid seek and resume";
    click("playbackStop");
    REQUIRE(page.previewFrame(0).isNull() && !tool("playbackSound")->isVisible());
    if (!legacy) {
        for (int rate : {0, 2, 1}) {
            combo("playbackRate")->setCurrentIndex(rate);
            table->setCurrentCell(row, 0);
            auto *position = page.findChild<QSlider *>("playbackProgress");
            REQUIRE(waitFor([&] { return position->isEnabled() && !page.previewFrame(0).isNull(); }));
            if (rate == 1) {
                const QPoint at = position->mapToGlobal(position->rect().center());
                mouseAt(position, QEvent::MouseButtonPress, at);
                mouseAt(position, QEvent::MouseButtonRelease, at);
                REQUIRE(position->value() > 4300 && position->value() < 5700);
            } else {
                position->setSliderDown(true);
                position->setValue(1500);
                position->setSliderDown(false);
            }
            const int target = position->value() + 100;
            REQUIRE(waitFor([&] { return position->value() > target && toggle->text() == "暂停"; }, 3000));
            click("playbackStop");
        }
    }
    qInfo() << "PASS silent track reached audio backend, mute flush, local playback audio controls, pause "
               "and stop";
    return 0;
}
