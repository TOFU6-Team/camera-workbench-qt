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
    if (!save || !status || !status->text().contains("48M"))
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
    source->setCurrentIndex(1);
    page.resize(1150, 780);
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
    page.findChild<QLineEdit *>("aiModel")->setText(input.filePath("矩形.onnx"));
    page.findChild<QLineEdit *>("aiPlugin")
        ->setText(app.applicationDirPath() + "/adapters/example_custom.py");
    page.findChild<QLineEdit *>("aiLabels")->setText(input.filePath("labels.txt"));
    page.findChild<QLineEdit *>("aiVersion")->setText("check-01");
    page.findChild<QLineEdit *>("aiPicture")->setText(input.filePath("图像.png"));
    page.findChild<QLineEdit *>("aiPython")->setText(app.arguments().at(1));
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
    if (!QStandardPaths::findExecutable("ffmpeg").isEmpty()) {
        auto *mode = video.findChild<QComboBox *>("videoMode");
        mode->setCurrentIndex(3);
        video.findChild<QPushButton *>("videoStart")->click();
        source->setCurrentIndex(3);
        start->click();
        if (!until([&] { return page.currentResult().value("id").toInt() >= 3 || start->isEnabled(); }) ||
            page.currentResult().value("width").toInt() != 640)
            return error(7);
        if (!page.grab().save(output.filePath("live.png")))
            return 8;
        page.stop();
        video.stopAll();
        if (!start->isEnabled())
            return 9;
        qInfo() << "PASS Qt live FFmpeg sampling";
    }
    return 0;
}
