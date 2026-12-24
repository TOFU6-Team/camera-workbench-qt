#include "ai/LocalAIPage.h"
#include "desk/ConsoleStyle.h"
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
    auto *save = page.findChild<QPushButton *>("aiSave");
    if (!save || !status || !status->text().contains("48M") ||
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
    page.findChild<QLineEdit *>("aiModel")->setText(input.filePath("旋转框.pt"));
    start->click();
    if (!until([&] { return start->isEnabled(); }) ||
        page.currentResult()["backend"].toString() != "ultralytics" ||
        page.currentResult()["task"].toString() != "obb" ||
        page.currentResult()["detections"].toArray().isEmpty())
        return error(13);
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
        if (which == "custom")
            page.findChild<QLineEdit *>("aiModel")->setText(input.filePath("卷积.pth"));
        start->click();
        if (!until([&] { return start->isEnabled(); }) || page.currentResult().isEmpty())
            return error(2);
        QFile file(output.filePath(which + ".json"));
        if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(page.currentResult()).toJson()) < 0)
            return 3;
        if (!page.grab().save(output.filePath(which + ".png")))
            return 4;
    }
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
    if (page.currentResult().value("id").toInt() != 1)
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
        auto *file = page.findChild<QLineEdit *>("aiModel");
        auto *version = page.findChild<QLineEdit *>("aiVersion");
        auto *size = page.findChild<QSpinBox *>("aiSize");
        if (page.analyzeChannel(1) || file->text() != modelA || source->currentIndex() != 3 ||
            !version->text().isEmpty())
            return error(35);
        size->setValue(32);
        version->setText("Channel A");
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
        if (pause->text() != "继续取帧" || !status->text().contains("已暂停"))
            return error(31);
        // Allow any frame already submitted to complete before checking the pause.
        until([] { return false; }, 350);
        const int frozen = page.currentResult().value("id").toInt();
        until([] { return false; }, 550);
        if (page.currentResult().value("id").toInt() != frozen)
            return error(32);
        pause->click();
        if (pause->text() != "暂停取帧" || !until([&] {
                return page.currentResult().value("id").toInt() > frozen;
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
        if (!page.prepareChannel(2) || version->text() != "Channel B" || file->text() != modelB)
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
    return 0;
}
