#include "ai/LocalAIPage.h"
#include "desk/ConsoleStyle.h"
#include "simulation/Isolation.h"
#include "simulation/SimDevice.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"
#include <QtWidgets>

static bool until(const std::function<bool()> &ok, int ms = 35000) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ok() && elapsed.elapsed() < ms) {
        QEventLoop loop;
        QTimer::singleShot(25, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return ok();
}

int main(int argc, char **argv) {
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    if (!tmp.isValid() || argc != 4)
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    app.setApplicationName("LocalAIPageTest");
    app.setOrganizationName("CameraWorkbenchTests");
    QStandardPaths::setTestModeEnabled(true);
    console::theme();
    QDir input(app.arguments().at(2)), output(app.arguments().at(3));
    SimDevice server;
    if (!server.start() || !isolation::enterSimulation(server.devicePort(), server.tofuPort()))
        return 74;
    VideoPage video;
    TofuPage tofu;
    LocalAIPage page(&video, &tofu);
    page.resize(1150, 780);
    page.show();
    auto *source = page.findChild<QComboBox *>("aiSource");
    auto *backend = page.findChild<QComboBox *>("aiBackend");
    auto *start = page.findChild<QPushButton *>("aiStart");
    auto *halt = page.findChild<QPushButton *>("aiStop");
    auto error = [&](int code) {
        qWarning() << code << page.findChild<QLabel *>("aiStatus")->text();
        return code;
    };
    // Space remaining after the window header, navigation and status bar at 1024 × 640.
    auto *status = page.findChild<QLabel *>("aiStatus");
    auto *notice = page.findChild<QLabel *>("aiFrameNotice");
    auto *save = page.findChild<QPushButton *>("aiSave");
    if (!save || !notice || !notice->isHidden() || !status || !status->text().contains("48M") ||
        source->count() != VideoPage::ChannelCount + 3 || save->isEnabled() || halt->isEnabled())
        return 20;
    for (auto size : {QSize(891, 534), QSize(1147, 614)}) {
        page.resize(size);
        const QStringList hints{"本地图片", "48M 管理", "视频回放", "视频监控"};
        for (int index = 0; index < hints.size(); ++index) {
            source->setCurrentIndex(index);
            QApplication::processEvents();
            if (!status->text().contains(hints[index]))
                return error(21);
            for (auto *widget : QList<QWidget *>{start, halt, save, status})
                if (!widget->isVisible() ||
                    !QRect(QPoint(), size).contains(QRect(widget->mapTo(&page, QPoint()), widget->size())))
                    return error(22);
        }
    }
    source->setCurrentIndex(source->count() - 1);
    if (!status->text().contains(QString("通道 %1 ").arg(VideoPage::ChannelCount)) ||
        page.analyzeChannel(0) || page.analyzeChannel(VideoPage::ChannelCount + 1))
        return error(23);
    source->setCurrentIndex(1);
    page.resize(1150, 780);
    auto chooseFile = [&](QPushButton *key, const QString &path) {
        if (!key || !key->isVisible() || !key->isEnabled())
            return false;
        QTimer interact;
        QElapsedTimer elapsed;
        elapsed.start();
        bool attempted = false;
        QObject::connect(&interact, &QTimer::timeout, &page, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog || elapsed.elapsed() > 4000)
                qFatal("File selection failed");
            if (attempted)
                return;
            auto *field = dialog->findChild<QLineEdit *>("fileNameEdit");
            if (!field)
                qFatal("Missing file name field");
            attempted = true;
            if (path.isEmpty())
                return dialog->reject();
            field->setText(QDir::toNativeSeparators(path));
            QMetaObject::invokeMethod(dialog, "accept");
        });
        interact.start(40);
        key->click();
        return attempted;
    };
    auto browse = [&](const QString &name, const QString &path) {
        auto *edit = page.findChild<QLineEdit *>(name);
        edit->clear();
        auto *button = edit->parentWidget()->findChild<QPushButton *>();
        return chooseFile(button, path) && QFileInfo(edit->text()) == QFileInfo(path);
    };
    QPushButton *pause = nullptr;
    for (auto *button : page.findChildren<QPushButton *>())
        if (button->text() == "暂停取帧")
            pause = button;
    if (!pause || pause->isEnabled())
        return error(24);
    page.findChild<QLineEdit *>("aiModel")->clear();
    start->click();
    if (!status->text().contains("请选择本机模型") || !start->isEnabled() || halt->isEnabled())
        return error(25);
    page.findChild<QLineEdit *>("aiPython")->setText(app.arguments().at(1));
    auto *preset = page.findChild<QPushButton *>("aiThree");
    if (!preset)
        return error(15);
    preset->click();
    if (source->currentIndex() != 0 || backend->currentData() != "onnx" ||
        page.findChild<QSpinBox *>("aiSize")->value() != 1280 ||
        !page.findChild<QLineEdit *>("aiModel")->text().endsWith("three-1280.onnx") ||
        !page.findChild<QLineEdit *>("aiPicture")->text().endsWith("sample.jpg") ||
        !start->isEnabled() || !page.currentResult().isEmpty())
        return error(16);
    auto *details = page.findChild<QPushButton *>("aiDetails");
    auto *file = page.findChild<QLineEdit *>("aiModel");
    auto *labels = page.findChild<QLineEdit *>("aiLabels");
    auto *version = page.findChild<QLineEdit *>("aiVersion");
    if (!details || details->isEnabled() || !version->text().isEmpty())
        return error(46);
    start->click();
    if (!until([&] { return start->isEnabled(); }) ||
        page.currentResult()["class_names"].toArray() != QJsonArray({"人", "无人机", "鸟"}) ||
        !page.currentResult()["version"].toString().isEmpty() || !details->isEnabled())
        return error(47);
    page.findChild<QPushButton *>("aiDemo")->click();
    start->click();
    if (!until([&] { return start->isEnabled(); }))
        return error(10);
    auto demoBoxes = page.currentResult()["detections"].toArray();
    if (demoBoxes.size() != 1 ||
        demoBoxes[0].toObject()["points"].toArray().at(0).toArray() != QJsonArray{368, 136})
        return error(11);
    if (!page.grab().save(output.filePath("demo.png")))
        return error(12);
    const auto json = tmp.filePath("检测结果.json");
    if (!chooseFile(save, {}) || !chooseFile(save, json))
        return error(26);
    QFile snapshot(json);
    if (!snapshot.open(QIODevice::ReadOnly) ||
        QJsonDocument::fromJson(snapshot.readAll()).object() != page.currentResult())
        return error(27);
    // Exercise an actual untrained OBB checkpoint through the full Qt-to-PyTorch path.
    auto *task = page.findChild<QComboBox *>("aiTask");
    auto *conf = page.findChild<QDoubleSpinBox *>("aiConfidence");
    page.findChild<QSpinBox *>("aiSize")->setValue(160);
    backend->setCurrentIndex(backend->findData("ultralytics"));
    task->setCurrentIndex(task->findData("obb"));
    conf->setValue(0.0);
    file->setText(input.filePath("旋转框.pt"));
    if (!version->text().isEmpty() || details->isEnabled())
        return error(48);
    start->click();
    if (!until([&] { return start->isEnabled(); }) ||
        page.currentResult()["backend"].toString() != "ultralytics" ||
        page.currentResult()["task"].toString() != "obb" ||
        page.currentResult()["detections"].toArray().isEmpty())
        return error(13);
    if (page.currentResult()["model_info"].toObject()["names"].toArray().isEmpty() ||
        !page.currentResult()["version"].toString().isEmpty() || !details->isEnabled())
        return error(49);
    if (!page.grab().save(output.filePath("yolo-obb.png")))
        return error(14);
    qInfo() << "PASS Qt YOLO OBB integration";
    task->setCurrentIndex(task->findData("detect"));
    conf->setValue(.25);
    source->setCurrentIndex(0);
    backend->setCurrentIndex(backend->findData("custom"));
    if (!browse("aiModel", input.filePath("矩形.onnx")) ||
        !browse("aiPlugin", app.applicationDirPath() + "/adapters/example_custom.py") ||
        !browse("aiLabels", input.filePath("labels.txt")) ||
        !browse("aiPicture", input.filePath("图像.png")) ||
        !browse("aiPython", app.arguments().at(1)) || save->isEnabled() || !page.currentResult().isEmpty())
        return error(28);
    page.findChild<QLineEdit *>("aiVersion")->setText("check-01");
    page.findChild<QSpinBox *>("aiSize")->setValue(32);
    for (const auto &which : QStringList{"onnx", "custom"}) {
        backend->setCurrentIndex(backend->findData(which));
        if (which == "custom") {
            if (!QFile::copy(input.filePath("卷积.pth"), tmp.filePath("卷积.pth")))
                return error(59);
            file->setText(tmp.filePath("卷积.pth"));
            if (!version->text().isEmpty() || !labels->text().isEmpty() || details->isEnabled())
                return error(50);
            labels->setText(input.filePath("labels.txt"));
            version->setText("check-01");
        }
        start->click();
        if (!until([&] { return start->isEnabled(); }) || page.currentResult().isEmpty())
            return error(2);
        if (which == "onnx") {
            bool checked = false;
            QObject scope;
            QTimer::singleShot(60, &scope, [&] {
                auto *dialog = qobject_cast<QDialog *>(app.activeModalWidget());
                if (!dialog)
                    return;
                auto *table = dialog->findChild<QTableWidget *>("aiClassNames");
                auto *summary = dialog->findChild<QPlainTextEdit *>("aiModelSummary");
                checked = table && summary && summary->toPlainText().contains("batch-17") &&
                          summary->toPlainText().contains("tool-9") &&
                          summary->toPlainText().contains("check-01") && table->rowCount() == 1 &&
                          table->item(0, 0)->text() == "0" && table->item(0, 1)->text() == "region" &&
                          table->item(0, 2)->text() == "样例区域" &&
                          dialog->grab().save(output.filePath("model-info.png"));
                dialog->reject();
            });
            details->click();
            if (!checked)
                return error(51);
        }
        QFile file(output.filePath(which + ".json"));
        if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(page.currentResult()).toJson()) < 0)
            return 3;
        if (!page.grab().save(output.filePath(which + ".png")))
            return 4;
    }
    // Replace only a temporary test weight in place; the previous note and aliases no longer apply.
    QFile changed(tmp.filePath("卷积.pth"));
    if (!changed.open(QIODevice::Append) || changed.write("!") != 1)
        return error(52);
    changed.close();
    start->click();
    if (!start->isEnabled() || !status->text().contains("模型文件已更改") || !labels->text().isEmpty() ||
        !version->text().isEmpty() || !page.currentResult().isEmpty())
        return error(53);
    auto *sample = tofu.findChild<QAction *>("tofuDemo");
    if (!sample)
        return error(19);
    sample->trigger();
    source->setCurrentIndex(1);
    page.findChild<QLineEdit *>("aiModel")->setText(input.filePath("矩形.onnx"));
    backend->setCurrentIndex(backend->findData("onnx"));
    start->click();
    if (!until([&] { return !page.currentResult().isEmpty() || start->isEnabled(); }) ||
        page.currentResult().value("width").toInt() != 1440 || !halt->isEnabled())
        return error(5);
    // A static gallery image should be processed only once.
    until([] { return false; }, 550);
    if (page.currentResult().value("id").toInt() != 1 || !notice->isVisible() ||
        !notice->text().contains("离线预览"))
        return error(6);
    halt->click();
    if (halt->isEnabled() || pause->isEnabled() || !start->isEnabled() || !source->isEnabled() ||
        !status->text().contains("已停止"))
        return error(29);
    if (!QStandardPaths::findExecutable("ffmpeg").isEmpty()) {
        auto *mode = video.findChild<QComboBox *>("videoMode");
        mode->setCurrentIndex(3);
        video.findChild<QPushButton *>("videoStart")->click();
        QSettings cfg;
        const auto modelA = input.filePath("矩形.onnx");
        const auto modelB = input.filePath("第二通道.onnx");
        if (!QFile::copy(modelA, modelB))
            return error(34);
        cfg.setValue("localModel/channel1", modelA);
        cfg.setValue("localModel/channel2", modelB);
        auto *size = page.findChild<QSpinBox *>("aiSize");
        if (page.analyzeChannel(1) || file->text() != modelA || source->currentIndex() != 3 ||
            !version->text().isEmpty())
            return error(35);
        size->setValue(32);
        version->setText("Channel A");
        if (!QFile::copy(input.filePath("labels.txt"), tmp.filePath("channel.txt")))
            return error(60);
        labels->setText(tmp.filePath("channel.txt"));
        start->click();
        if (!until([&] { return page.currentResult().value("id").toInt() >= 3 || start->isEnabled(); }) ||
            page.currentResult().value("width").toInt() != 640)
            return error(7);
        if (!page.grab().save(output.filePath("live.png")))
            return 8;
        if (page.runningChannel() != 1 || !pause->isEnabled() || source->isEnabled() ||
            backend->isEnabled() || preset->isEnabled() || start->isEnabled())
            return error(30);
        pause->click();
        if (pause->text() != "继续取帧" || !status->text().contains("已暂停") ||
            !notice->isVisible() || !notice->text().contains("已暂停"))
            return error(31);
        // Allow any frame already submitted to complete before checking the pause.
        until([] { return false; }, 350);
        const int frozen = page.currentResult().value("id").toInt();
        until([] { return false; }, 550);
        if (page.currentResult().value("id").toInt() != frozen)
            return error(32);
        pause->click();
        if (pause->text() != "暂停取帧" || !until([&] {
                return page.currentResult().value("id").toInt() > frozen && notice->isHidden();
            }, 4000))
            return error(33);
        halt->click();
        if (page.analyzeChannel(2) || file->text() != modelB || !version->text().isEmpty() ||
            source->currentIndex() != 4 || size->value() != 640)
            return error(36);
        size->setValue(32);
        version->setText("Channel B");
        start->click();
        if (!until([&] { return pause->isEnabled() || start->isEnabled(); }) || !pause->isEnabled() ||
            page.runningChannel() != 2)
            return error(37);
        halt->click();
        if (!page.analyzeChannel(1) ||
            !until([&] { return !page.currentResult().isEmpty() || start->isEnabled(); }) ||
            page.currentResult()["version"].toString() != "Channel A" ||
            page.currentResult()["model"].toString() != "矩形.onnx" || page.runningChannel() != 1 ||
            size->value() != 32 || backend->currentData() != "onnx")
            return error(38);
        if (!page.grab().save(output.filePath("channel-profile.png")))
            return error(39);
        halt->click();
        QFile updated(tmp.filePath("channel.txt"));
        if (!updated.open(QIODevice::WriteOnly) || updated.write("new\n") != 4)
            return error(54);
        updated.close();
        if (page.analyzeChannel(1) || !status->text().contains("通道类别表") || !start->isEnabled() ||
            !page.currentResult().isEmpty() || !page.grab().save(output.filePath("changed-classes.png")))
            return error(55);
        if (!page.prepareChannel(2) || version->text() != "Channel B" || file->text() != modelB ||
            !labels->text().isEmpty())
            return error(40);
        if (!QFile::remove(modelB) || page.analyzeChannel(2) || file->text() != modelB ||
            !status->text().contains("不可读"))
            return error(41);
        const auto engine = input.filePath("fixture.engine");
        QFile placeholder(engine);
        if (!placeholder.open(QIODevice::WriteOnly))
            return error(42);
        placeholder.close();
        cfg.setValue("localModel/channel2", engine);
        if (page.analyzeChannel(2) || backend->currentData() != "tensorrt" ||
            page.findChild<QComboBox *>("aiDevice")->currentData() != "cuda:0")
            return error(43);
#ifdef Q_OS_MACOS
        start->click();
        if (!status->text().contains("NVIDIA CUDA") || page.runningChannel())
            return error(44);
#endif
        // A wrapped status label is laid out on the next UI cycle.
        QApplication::processEvents();
        if (status->height() < status->heightForWidth(status->width()) ||
            !page.grab().save(output.filePath("engine.png")))
            return error(45);
        qInfo() << "PASS channel-specific ONNX monitor selection, independent settings, missing files and "
                   "TensorRT route";
        video.stopAll();
        if (!start->isEnabled())
            return 9;
        qInfo() << "PASS Qt live FFmpeg sampling";
    }
    // A self-contained custom backend must work without a YOLO checkpoint.
    auto *setup = page.findChild<QAction *>("aiSetupCustom");
    auto *numpy = page.findChild<QAction *>("aiNumpyDemo");
    auto *restore = page.findChild<QAction *>("aiRestoreCustom");
    auto *adapter = page.findChild<QLineEdit *>("aiPlugin");
    auto *edge = page.findChild<QSpinBox *>("aiSize");
    if (!setup || !numpy || !restore || !adapter || !edge)
        return error(60);
    preset->click();
    setup->trigger();
    if (backend->currentData() != "custom" || !file->text().isEmpty() || !adapter->text().isEmpty())
        return error(70);
    numpy->trigger();
    if (backend->currentData() != "custom" || !file->text().endsWith("example.json") ||
        !adapter->text().endsWith("example_numpy.py") || !page.currentResult().isEmpty())
        return error(61);
    edge->setValue(299);
    start->click();
    if (!until([&] { return start->isEnabled(); }))
        return error(62);
    const auto example = page.currentResult();
    const auto boxes = example["detections"].toArray();
    if (example["size"].toInt() != 299 || example["class_names"].toArray() != QJsonArray{"red"} ||
        example["model_info"].toObject()["model_version"] != "demo-1" || boxes.size() != 1 ||
        boxes.first().toObject()["points"].toArray() !=
            QJsonArray{QJsonArray{272, 64}, QJsonArray{448, 64}, QJsonArray{448, 256}, QJsonArray{272, 256}})
        return error(63);
    const auto localWeights = tmp.filePath("自研模型.json");
    const auto localScript = tmp.filePath("自研适配器.py");
    if (!QFile::copy(file->text(), localWeights) || !QFile::copy(adapter->text(), localScript))
        return error(64);
    file->setText(localWeights);
    adapter->setText(localScript);
    version->setText("custom-A");
    start->click();
    if (!until([&] { return start->isEnabled(); }) || !restore->isEnabled() || page.currentResult().isEmpty())
        return error(65);
    preset->click();
    if (backend->currentData() != "onnx")
        return error(66);
    restore->trigger();
    if (backend->currentData() != "custom" || file->text() != localWeights || edge->value() != 299 ||
        adapter->text() != localScript || version->text() != "custom-A" || !start->isEnabled() ||
        !page.currentResult().isEmpty())
        return error(67);
    QFile modified(localScript);
    if (!modified.open(QIODevice::Append) || modified.write("\n# changed\n") < 0)
        return error(68);
    modified.close();
    start->click();
    if (!start->isEnabled() || !status->text().contains("适配脚本已更改") || !page.currentResult().isEmpty())
        return error(69);
    // An adapter that fails only on the first frame must not replace the working profile.
    const auto broken = tmp.filePath("bad.py");
    QFile invalid(broken);
    if (!invalid.open(QIODevice::WriteOnly) || invalid.write("def load(config): return lambda rgb: [1]") < 0)
        return error(71);
    invalid.close();
    adapter->setText(broken);
    start->click();
    if (!until([&] { return start->isEnabled(); }) || !page.currentResult().isEmpty() || !notice->isHidden())
        return error(72);
    restore->trigger();
    if (adapter->text() != localScript)
        return error(73);
    qInfo() << "PASS NumPy custom detector, class metadata, preset switching and changed adapter check";
    // An unusable preset must never fall back to an arbitrary file sharing its basename.
    const auto originalDir = QDir::currentPath();
    QFile empty(tmp.filePath("local/flight-eval/three-1280.onnx"));
    if (!QDir().mkpath(QFileInfo(empty).absolutePath()) ||
        !empty.open(QIODevice::WriteOnly | QIODevice::NewOnly) || !QDir::setCurrent(tmp.path()))
        return error(56);
    empty.close();
    const auto other = tmp.filePath("three-1280.onnx");
    if (!QFile::copy(input.filePath("矩形.onnx"), other))
        return error(57);
    backend->setCurrentIndex(backend->findData("onnx"));
    file->setText(other);
    const bool started = page.analyzeChannel(3);
    if (!QDir::setCurrent(originalDir) || started || page.runningChannel() || !start->isEnabled() ||
        !status->text().contains("未安装或不可读") || !page.currentResult().isEmpty() ||
        !page.grab().save(output.filePath("missing-preset.png")))
        return error(58);
    qInfo() << "PASS offline preset isolation, model revisions, label order, aliases and model replacement";

    // No heartbeat failure or disconnect is needed to expose a frozen input.
    // Restarting the detector must preserve the age of the last camera image.
    page.prepareSimulation();
    tofu.connectDevice("127.0.0.1", server.tofuPort());
    start->click();
    const auto fresh = [&] {
        return tofu.followingLive() && page.currentResult()["id"].toInt() >= 2 && notice->isHidden();
    };
    if (!until(fresh))
        return error(75);
    server.setStreaming(false);
    const auto stalled = [&] {
        return notice->isVisible() && notice->text().contains("画面停更") &&
               notice->text().contains("秒前");
    };
    if (!until(stalled, 6000) || tofu.previewAgeMs() < TofuPage::StaleFrameMs)
        return error(76);
    const auto frozen = page.currentResult();
    const auto message = notice->text();
    if (!until([&] { return notice->text() != message; }, 2500) || page.currentResult() != frozen ||
        !page.grab().save(output.filePath("stalled.png")))
        return error(77);
    halt->click();
    if (!notice->text().contains("识别已停止") || !page.grab().save(output.filePath("stopped.png")))
        return error(78);
    start->click();
    if (!until([&] { return !page.currentResult().isEmpty(); }) || !stalled())
        return error(79);
    server.setStreaming(true);
    if (!until(fresh, 5000))
        return error(80);
    QCheckBox *follow = nullptr;
    for (auto *box : tofu.findChildren<QCheckBox *>())
        if (box->text() == "跟随最新帧")
            follow = box;
    if (!follow || !follow->isChecked())
        return error(81);
    follow->click();
    if (!until([&] { return notice->isVisible() && notice->text().contains("历史回看"); }, 2000) ||
        !page.grab().save(output.filePath("history.png")))
        return error(82);
    follow->click();
    if (!until(fresh, 5000))
        return error(83);
    tofu.stopAll();
    if (!page.currentResult().isEmpty() || !notice->isHidden() || save->isEnabled())
        return error(84);
    halt->click();
    qInfo() << "PASS frozen 48M input, result age across restart, history, recovery and disconnect";
    return 0;
}
