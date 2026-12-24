#include "desk/Workbench.h"
#include "ai/LocalAIPage.h"
#include <QPushButton>
#include <QLabel>
#include "device/DevicePage.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"
#include "onvif/OnvifPage.h"
#include <QApplication>
#include <QMessageBox>
#include <QStyleFactory>
#include <cstdio>

static void print(const QByteArray &text) {
    std::fwrite(text.constData(), 1, size_t(text.size()), stdout);
    std::fputc('\n', stdout);
}

int main(int argc, char **argv) {
    const QByteArray verb = argc > 1 ? QByteArray(argv[1]) : QByteArray();
    if (verb == "query" || verb == "inspect" || verb == "demo" || verb == "--self-test-device" ||
        verb == "--help" || verb == "-h" || verb == "--version") {
        QCoreApplication app(argc, argv);
        if (verb == "--help" || verb == "-h") {
            print("Camera Workbench " WORKBENCH_VERSION "\n"
                  "camera [--video | --device | --tofu | --ai]\n"
                  "camera query IP [--user NAME --password-stdin] [--json]\n"
                  "camera demo [--json]\ncamera inspect [HEX] [--json]\n"
                  "camera unpack STREAM NEW_DIRECTORY [--json]");
            return 0;
        }
        if (verb == "--version") {
            print(WORKBENCH_VERSION);
            return 0;
        }
        return DevicePage::cli(app.arguments().mid(1));
    }
    const bool checking = verb.startsWith("--check-");
    if ((checking || verb == "unpack") && !qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    app.setApplicationName(checking ? "CameraWorkbenchTests" : "CameraWorkbenchQt");
    app.setOrganizationName("CameraWorkbench");
    app.setApplicationVersion(WORKBENCH_VERSION);
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette palette;
    palette.setColor(QPalette::Window, QColor("#f8fafb"));
    palette.setColor(QPalette::Base, Qt::white);
    palette.setColor(QPalette::AlternateBase, QColor("#eef4f6"));
    palette.setColor(QPalette::Button, QColor("#f1f5f7"));
    palette.setColor(QPalette::Highlight, QColor("#097a70"));
    palette.setColor(QPalette::HighlightedText, Qt::white);
    for (auto r : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText}) {
        palette.setColor(r, QColor("#193344"));
        palette.setColor(QPalette::Disabled, r, QColor("#879aaa"));
    }
    palette.setColor(QPalette::PlaceholderText, QColor("#7c8e9a"));
    app.setPalette(palette);
    auto args = app.arguments().mid(1);
    const auto mode = args.value(0);
    QTemporaryDir sandbox;
    if (checking) {
        if (!sandbox.isValid())
            return 1;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, sandbox.path());
        QStandardPaths::setTestModeEnabled(true);
    }
    if (mode == "--check-preset") {
        VideoPage video;
        TofuPage tofu;
        LocalAIPage page(&video, &tofu);
        page.findChild<QPushButton *>("aiThree")->click();
        auto *start = page.findChild<QPushButton *>("aiStart");
        start->click();
        QElapsedTimer clock;
        clock.start();
        while (!start->isEnabled() && clock.elapsed() < 45000) {
            QEventLoop loop;
            QTimer::singleShot(20, &loop, &QEventLoop::quit);
            loop.exec();
        }
        const auto result = page.currentResult();
        const auto boxes = result["detections"].toArray();
        if (result["origin"] != "local" || result["backend"] != "onnx" || boxes.isEmpty()) {
            qWarning() << page.findChild<QLabel *>("aiStatus")->text();
            return 1;
        }
        print(QJsonDocument(result).toJson(QJsonDocument::Compact));
        return 0;
    }
    if (mode == "--check-onvif")
        return OnvifPage::selfTest();
    if ((mode == "--check-video" || mode == "--check-video16") && args.size() == 2)
        return VideoPage::selfTest(args.at(1), mode == "--check-video16");
    if (mode == "--check-rtsp" && args.size() == 3 && args.at(2).toUShort())
        return VideoPage::rtspTest(args.at(1), args.at(2).toUShort());
    if (mode == "--check-tofu" && args.size() == 2)
        return TofuPage::selfTest(args.at(1));
    if (mode == "unpack") {
        const bool json = args.removeAll("--json") > 0;
        if (args.size() != 3 || args[1].isEmpty() || args[2].isEmpty())
            return 2;
        auto r = TofuPage::unpack(args.at(1), args.at(2));
        if (json)
            print(QJsonDocument(r).toJson(QJsonDocument::Compact));
        else
            print((r.contains("issue") ? r["issue"].toString()
                                       : QString("导出 %1 张 JPEG，%2 个目标框。")
                                             .arg(r["images"].toInt())
                                             .arg(r["boxes"].toInt()))
                      .toUtf8());
        return r.contains("issue") ? 2 : 0;
    }
    int initial = 1;
#ifdef TOFU_START
    initial = 2;
#elif defined(VIDEO_START)
    initial = 0;
#endif
    if (mode == "--video")
        initial = 0;
    else if (mode == "--tofu")
        initial = 2;
    else if (mode == "--ai")
        initial = 8;
    else if (mode == "--device")
        initial = 1;
    else if (!args.isEmpty() && !(mode == "--check-ui" && args.size() == 2)) {
        qWarning() << "Use camera --help";
        return 2;
    }
    const QString location =
        checking ? sandbox.path() : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (location.isEmpty() || !QDir().mkpath(location))
        return 1;
    Store store(QDir(location).filePath("workbench.sqlite"));
    if (!store.error.isEmpty()) {
        if (!checking)
            QMessageBox::critical(nullptr, "本机数据库不可用",
                                  "请检查 Qt SQLite 驱动和目录写入权限。\n" + store.error);
        qWarning() << store.error;
        return 1;
    }
    Workbench window(store, initial, checking);
    if (checking)
        return window.check(args.at(1)) ? 0 : 1;
    window.show();
    return app.exec();
}
