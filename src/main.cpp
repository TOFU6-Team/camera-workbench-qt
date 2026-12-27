#include "desk/Startup.h"
#include "desk/AlarmDefaults.h"
#include "inspection/ReadOnlyWindow.h"
#include "simulation/Isolation.h"
#include "simulation/SimDevice.h"
#include "lab/FrameLab.h"
#include "desk/Language.h"
#include "desk/SqlWorkspace.h"
#include "desk/Operators.h"
#include "desk/Workbench.h"
#include "desk/Fleet.h"
#include "desk/ConsoleStyle.h"
#include "ai/LocalAIPage.h"
#include <QPushButton>
#include <QLabel>
#include "device/DevicePage.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"
#include "onvif/OnvifPage.h"
#include <QApplication>
#include <QFileInfo>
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
            print("TOFU6指挥系统 " WORKBENCH_VERSION "\n"
                  "camera [--simulate | --read-only | --video | --device | --tofu | --ai | --lab]\n"
                  "camera --map LONGITUDE LATITUDE ZOOM\n"
                  "camera query IP [--cancel-on-eof] [--user NAME --password-stdin] [--json]\n"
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
#ifdef Q_OS_WIN
    // The offscreen plugin does not use DirectWrite to discover installed fonts.
    if (checking && qgetenv("QT_QPA_PLATFORM") == "offscreen" &&
        !qEnvironmentVariableIsSet("QT_QPA_FONTDIR")) {
        const auto fonts = QStandardPaths::writableLocation(QStandardPaths::FontsLocation);
        if (!fonts.isEmpty() && QDir(fonts).exists())
            qputenv("QT_QPA_FONTDIR", fonts.toLocal8Bit());
    }
#endif
    QApplication app(argc, argv);
#ifdef Q_OS_WIN
    if (checking && app.platformName() == "offscreen" &&
        QFontDatabase::families().contains("Microsoft YaHei UI")) {
        auto font = app.font();
        font.setFamily("Microsoft YaHei UI");
        app.setFont(font);
    }
#endif
    app.setApplicationName(checking ? "CameraWorkbenchTests" : "CameraWorkbenchQt");
    app.setOrganizationName("CameraWorkbench");
    app.setApplicationVersion(WORKBENCH_VERSION);
    app.setStyle(QStyleFactory::create("Fusion"));
    app.setApplicationDisplayName("TOFU6指挥系统");
    // Read only the display preference before the chooser and the isolated
    // sessions switch to temporary settings. Self-checks keep their own defaults.
    if (!checking)
        ui::installLanguage();
    auto args = app.arguments().mid(1);
    if (args.isEmpty()) {
        switch (startup::choose()) {
        case startup::Cancel: return 0;
        case startup::Simulate: args << "--simulate"; break;
        case startup::Inspect: args << "--read-only"; break;
        case startup::Live: break;
        default: return 1;
        }
    }
    const auto mode = args.value(0);
    const bool simulate = mode == "--simulate";
    const bool inspect = mode == "--read-only";
    if ((simulate || inspect) && args.size() != 1)
        return 2;
    auto directoryError = [checking](const QString &message) {
        std::fprintf(stderr, "%s\n", qUtf8Printable(message));
        if (!checking)
            QMessageBox::critical(nullptr, "无法创建工作目录", message);
        return 1;
    };
    QTemporaryDir sandbox;
    if (checking || simulate || inspect) {
        if (!sandbox.isValid())
            return directoryError(
                QStringLiteral("无法创建临时目录。请检查 TEMP/TMP 路径、写入权限及磁盘空间。\n%1\n%2")
                    .arg(QDir::toNativeSeparators(QDir::tempPath()), sandbox.errorString()));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, sandbox.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, sandbox.path());
        QStandardPaths::setTestModeEnabled(true);
        if (ui::english())
            QSettings().setValue("desktop/language", 1);
    }
    console::theme();
    if (inspect) {
        ReadOnlyWindow window;
        window.show();
        return app.exec();
    }
    if (simulate) {
        SimDevice server;
        if (!server.start() || !isolation::enterSimulation(server.devicePort(), server.tofuPort())) {
            QMessageBox::critical(nullptr, "离线演练", "本机虚拟设备启动失败。请检查回环接口。");
            return 1;
        }
        QSettings().setValue("video/folder", sandbox.filePath("media"));
        Store store(sandbox.filePath("practice.sqlite"));
        if (!store.error.isEmpty()) {
            QMessageBox::critical(nullptr, "无法初始化临时演练库", store.error);
            return 1;
        }
        store.operatorName = ui::text("离线演练");
#if defined(Q_OS_WIN) && defined(VIDEO_START)
        Workbench window(store, 0);
#else
        Workbench window(store, 2);
#endif
        if (!window.attachSimulation(server)) {
            QMessageBox::critical(nullptr, "离线演练", "虚拟设备档案初始化失败。");
            return 1;
        }
        window.show();
        return app.exec();
    }
    if (mode == "--lab" && args.size() == 1) {
        lab::FrameLab labWindow;
        labWindow.show();
        return app.exec();
    }
    if (mode == "--check-sql") {
        QJsonObject result;
        for (const auto &driver : QSqlDatabase::drivers()) {
            const auto id = QUuid::createUuid().toString();
            {
                auto db = QSqlDatabase::addDatabase(driver, id);
                result[driver] = db.isValid();
            }
            QSqlDatabase::removeDatabase(id);
        }
        print(QJsonDocument(result).toJson(QJsonDocument::Compact));
        return result.value("QSQLITE").toBool() ? 0 : 1;
    }
    if (mode == "--check-monitor") {
        Store store(sandbox.filePath("monitor.sqlite"));
        Workbench window(store, 0, true);
        window.show();
        auto *video = window.findChild<VideoPage *>();
        auto *ai = window.findChild<LocalAIPage *>();
        auto *start = window.findChild<QPushButton *>("analyzeLive");
        auto wait = [](auto ready, int ms) {
            QElapsedTimer timer;
            timer.start();
            while (!ready() && timer.elapsed() < ms) {
                QEventLoop loop;
                QTimer::singleShot(25, &loop, &QEventLoop::quit);
                loop.exec();
            }
            return ready();
        };
        video->findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
        video->findChild<QPushButton *>("videoStart")->click();
        bool ok = wait([&] { return !video->previewFrame(1).isNull(); }, 12000);
        if (ok) {
            start->click();
            ok = wait([&] { return !ai->currentResult().isEmpty() || !start->isChecked(); }, 40000);
            auto result = ai->currentResult();
            ok = ok && start->isChecked() && ai->runningChannel() == 1 && result["origin"] == "local" &&
                 result["backend"] == "onnx" && result["width"].toInt() > 0;
            if (ok) {
                video->selectChannel(2);
                ok = !start->isChecked() && !ai->runningChannel();
            }
        }
        if (!ok)
            qWarning() << ai->findChild<QLabel *>("aiStatus")->text();
        else
            qInfo() << "PASS live preview, local ONNX and stop on channel switch";
        window.close();
        return ok ? 0 : 1;
    }
    if (mode == "--check-preset" || mode == "--check-example" || mode == "--check-relocated") {
        const bool example = mode == "--check-example";
        if (mode == "--check-relocated")
            QSettings().setValue("localAI/python", sandbox.filePath("old/03_Resources/Python312/python.exe"));
        VideoPage video;
        TofuPage tofu;
        LocalAIPage page(&video, &tofu);
        page.findChild<QPushButton *>(example ? "aiDemo" : "aiThree")->click();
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
        if (result["origin"] != "local" || result["backend"] != (example ? "custom" : "onnx") ||
            boxes.isEmpty()) {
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
    int initial = 0;
#ifdef TOFU_START
    initial = 2;
#elif defined(VIDEO_START)
    initial = 0;
#endif
    if (mode == "--video")
        initial = 0;
    else if (mode == "--map" && args.size() == 4) {
        bool x, y, z;
        const auto lon = args[1].toDouble(&x), lat = args[2].toDouble(&y);
        const auto zoom = args[3].toInt(&z);
        if (!x || !y || !z || !qIsFinite(lon) || !qIsFinite(lat) || qAbs(lon) > 180 ||
            qAbs(lat) > 85.05112878 || zoom < 2 || zoom > 20)
            return 2;
        initial = 6;
    } else if (mode == "--tofu")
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
    if (location.isEmpty())
        return directoryError("无法确定本机数据目录。请检查当前用户的应用数据目录设置。");
    if (!QDir().mkpath(location))
        return directoryError(QStringLiteral("无法创建本机数据目录。请检查写入权限及磁盘空间。\n%1")
                                  .arg(QDir::toNativeSeparators(location)));
    const auto database = QDir(location).filePath("workbench.sqlite");
    const bool newDatabase = !QFileInfo::exists(database);
    Store store(database);
    if (!store.error.isEmpty()) {
        if (!checking)
            QMessageBox::critical(nullptr, "本机数据库不可用",
                                  "请检查 Qt SQLite 驱动和目录写入权限。\n" + store.error);
        qWarning() << store.error;
        return 1;
    }
    QSettings preferences;
    clientDefaults::initializeAlarmSource(preferences, newDatabase);
    if (!checking && !Operators::login(store))
        return 0;
    if (!checking && !workspace::chooseOnStartup(store))
        return 0;
    Workbench window(store, initial, checking);
    if (checking)
        return window.check(args.at(1)) ? 0 : 1;
    if (QSettings().value("desktop/full", false).toBool())
        window.showFullScreen();
    else
        window.show();
    if (mode == "--map")
        window.findChild<Atlas *>()->showLocation(args[1].toDouble(), args[2].toDouble(), args[3].toInt());
    return app.exec();
}
