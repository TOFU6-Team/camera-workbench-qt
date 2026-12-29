#include "desk/ConsoleStyle.h"
#include "desk/Journal.h"
#include "desk/FleetCsv.h"
#include "desk/Language.h"
#include "desk/Operators.h"
#include "desk/Startup.h"
#include "inspection/ReadOnlyWindow.h"
#include "simulation/Isolation.h"
#include "simulation/SimDevice.h"
#include "desk/Workbench.h"
#include "device/AccountDialog.h"
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include "tofu/TofuPage.h"
#include "video/MediaReview.h"
#include "device/MonitorPanel.h"
#include "desk/MonitorKeys.h"
#include "restart.h"
#include <QSlider>
#include <QTreeWidget>

#define EXPECT(x)                                                                                            \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            qWarning() << "Failed" << __LINE__ << #x;                                                        \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

#include "english_parameters.h"

#ifdef Q_OS_WIN
// Exercise dialogs opened after the initial page translation, including
// labels computed from live selections. No video or device is connected.
static int checkMonitorLanguage(Workbench &w, bool english, const QDir &out) {
    auto button = [&](const QString &id) { return w.findChild<QAbstractButton *>(id); };
    auto combo = [&](const QString &id) { return w.findChild<QComboBox *>(id); };
    auto click = [&](const QString &id) {
        auto *b = button(id);
        if (!b || !b->isEnabled())
            return false;
        b->click();
        qApp->processEvents();
        return true;
    };
    EXPECT(click("goto视频监控") && button("quickAccess")->isVisible());
    auto *mast = w.findChild<QWidget *>("mast");
    auto *strip = w.findChild<QWidget *>("videoStrip");
    auto *wiper = combo("monitorWiperMode");
    auto *grid = w.findChild<QWidget *>("videoMonitor");
    EXPECT(mast && strip && wiper && grid);
    EXPECT(mast->height() <= 42 && strip->height() <= 25 && wiper->width() >= (english ? 92 : 72));
    EXPECT(button("stopAll")->isVisible() && button("goto视频监控")->isVisible());
    const auto initialSize = w.size();
    auto *panel = w.findChild<QScrollArea *>("monitorPanel");
    auto *readings = w.findChild<QTableWidget *>("monitorReadings");
    auto *presets = w.findChild<QTableWidget *>("monitorPresets");
    EXPECT(panel && readings && presets && readings->isVisible());
    w.resize(1440, 852);
    qApp->processEvents();
    qApp->processEvents();
    auto *speed = w.findChild<QSlider *>("monitorHandSpeed");
    EXPECT(speed && speed->width() >= 46);
    EXPECT(grid->width() >= 1160 && grid->height() >= 775);
    EXPECT(panel->horizontalScrollBar()->maximum() == 0 && panel->verticalScrollBar()->maximum() == 0);
    for (int col = 0; col < 2; ++col)
        EXPECT(readings->columnWidth(col) >= readings->horizontalHeader()->fontMetrics().horizontalAdvance(
                   readings->horizontalHeaderItem(col)->text()) + 2);
    qInfo() << "PASS Windows monitor without outer scrolling" << (english ? "English" : "Chinese")
            << grid->size();
    w.resize(1024, 620);
    qApp->processEvents();
    qApp->processEvents();
    EXPECT(panel->horizontalScrollBar()->maximum() == 0 && panel->verticalScrollBar()->maximum() > 0);
    auto reachable = [panel](QWidget *widget) {
        if (!widget || !widget->isVisible())
            return false;
        if (panel->isAncestorOf(widget))
            panel->ensureWidgetVisible(widget, 0, 0);
        qApp->processEvents();
        return widget->visibleRegion().contains(widget->rect().center());
    };
    EXPECT(reachable(button("motionStop")) && reachable(wiper) && reachable(readings));
    EXPECT(reachable(button("stopAll")) && button("stopAll")->isEnabled());
    EXPECT(click("showAlerts") && reachable(button("alarmFollowLatest")) &&
           reachable(button("alarmOpenEvent")) && click("showMessages"));
    EXPECT(reachable(button("monitorPanorama")) && click("monitorPanorama"));
    EXPECT(reachable(presets) && presets->horizontalScrollBar()->maximum() == 0);
    EXPECT(reachable(button("monitorArchive")) && reachable(button("monitorMotion")) &&
           click("monitorMotion"));
    panel->verticalScrollBar()->setValue(0);
    qApp->processEvents();
    const int narrow = grid->width();
    EXPECT(narrow >= 1024 - 310);
    w.resize(initialSize);
    qApp->processEvents();
    // Extra desktop space should reach the channel grid instead of
    // stretching the device tree and controls by 40 percent in total.
    EXPECT(grid->width() - narrow >= initialSize.width() - 1024 - 32);
    qInfo() << "PASS compact Windows monitor" << (english ? "English" : "Chinese")
            << narrow << grid->width() << wiper->width();
    EXPECT(button("showDeviceTest")->text() == (english ? "Test" : "设备测试") &&
           button("showAlerts")->text() == (english ? "Alarms" : "图文警情") &&
           button("showMessages")->text() == (english ? "Info" : "窗口信息"));
    if (english)
        EXPECT(button("showDeviceTest")->accessibleName() == "Device test");
    bool opened = false;
    QObject scope;
    QTimer::singleShot(60, &scope, [&] {
        auto *dlg = qobject_cast<QDialog *>(qApp->activeModalWidget());
        if (!dlg)
            return;
        auto *streams = dlg->findChild<QComboBox *>("accessStream");
        auto *shared = dlg->findChild<QCheckBox *>("accessShared");
        opened = streams && streams->itemText(0) == (english ? "Main stream" : "主码流") &&
                 streams->itemText(1) == (english ? "Substream" : "子码流") &&
                 shared && shared->text() == (english ? "Reuse login for this IP" : "同 IP 复用账号") &&
                 (!english || (shared->width() >= shared->fontMetrics().horizontalAdvance(shared->text()) + 18 &&
                               dlg->rect().contains(shared->mapTo(dlg, shared->rect().bottomRight())))) &&
                 (!english || streams->width() >= streams->fontMetrics().horizontalAdvance("Main stream") + 24);
        if (english)
            opened &= dlg->grab().save(out.filePath("access-english.png"));
        dlg->reject();
    });
    EXPECT(click("quickAccess") && opened);

    EXPECT(click("videoConfigure"));
    auto *border = combo("videoBorder"), *period = combo("videoCheckInterval"),
         *gap = combo("videoOpenInterval"), *source = combo("videoMode");
    auto *url = w.findChild<QLineEdit *>("videoLocation");
    EXPECT(border && border->isVisible() && border->count() == 6 && period && gap && source && url);
    for (int i = 0; i < 6; ++i)
        EXPECT(border->itemData(i).toInt() == i &&
               border->itemText(i) == QString::number(i) + (english ? " px" : " 像素"));
    EXPECT(period->itemText(0) == (english ? "Off" : "关闭") && period->itemData(0).toInt() == 0 &&
           gap->itemText(0) == (english ? "0 s" : "同时") && gap->itemData(1).toInt() == 100 &&
           gap->itemText(1) == (english ? "0.1 s" : "0.1 秒"));
    const auto previous = source->currentIndex();
    source->setCurrentIndex(4);
    EXPECT(url->placeholderText().startsWith(english ? "Enter an absolute" : "输入本地视频"));
    source->setCurrentIndex(previous);
    EXPECT(url->placeholderText().startsWith(english ? "Enter the full video" : "输入完整视频"));
    if (english)
        EXPECT(border->window()->grab().save(out.filePath("video-options-english.png")));
    opened = false;
    QTimer::singleShot(60, &scope, [&] {
        auto *dlg = qobject_cast<QDialog *>(qApp->activeModalWidget());
        if (!dlg)
            return;
        for (auto *label : dlg->findChildren<QLabel *>())
            opened |= label->text().startsWith(english ? "Previews start" : "按下列顺序") &&
                      label->text().contains(gap->currentText());
        dlg->reject();
    });
    EXPECT(click("videoBatch") && opened && click("videoCloseSettings"));
    auto *tile = w.findChild<QWidget *>("videoTile1");
    EXPECT(tile && tile->isVisible());
    opened = false;
    QTimer::singleShot(60, &scope, [&] {
        auto *menu = qobject_cast<QMenu *>(qApp->activePopupWidget());
        if (!menu)
            return;
        for (auto *entry : menu->actions())
            opened |= entry->menu() && entry->text() == (english ? "Switch to 4 views" : "切换到4画面");
        menu->close();
    });
    const auto point = tile->rect().center();
    QContextMenuEvent context(QContextMenuEvent::Mouse, point, tile->mapToGlobal(point));
    qApp->sendEvent(tile, &context);
    EXPECT(opened);

    // The operating-system locale and date values stay unchanged. Only the
    // calendar's built-in month names and weekday headings switch languages.
    const auto locale = QLocale().language();
    EXPECT(locale == QLocale::Chinese);
    for (const auto &page : {"goto视频回放", "goto日志查询"}) {
        EXPECT(click(page));
        auto *date = QString(page) == "goto视频回放"
                         ? w.findChild<QDateEdit *>("playbackStartDate")
                         : w.findChild<Journal *>("journalLogs")->findChild<QDateEdit *>("periodFrom");
        EXPECT(date && date->isVisible() && date->displayFormat() == "yyyy-MM-dd");
        auto *calendar = date->calendarWidget();
        const auto initial = date->date();
        EXPECT(calendar && calendar->firstDayOfWeek() == QLocale().firstDayOfWeek());
        calendar->window()->show();
        qApp->processEvents();
        EXPECT(calendar->isVisible() && calendar->locale().language() == (english ? QLocale::English : locale));
        if (english && QString(page) == "goto视频回放")
            EXPECT(calendar->grab().save(out.filePath("calendar-english.png")));
        calendar->window()->hide();
        EXPECT(date->date() == initial && QLocale().language() == locale);
    }
    EXPECT(click(english ? "goto视频监控" : "goto系统设置"));
    qInfo() << "PASS Windows monitor, batch preview, stream selection and calendars on Chinese locale"
            << (english ? "English" : "Chinese");
    return 0;
}
#endif

int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir temp;
    QStandardPaths::setTestModeEnabled(true);
    app.setApplicationName("English");
    app.setOrganizationName("TOFU6Tests");
    app.setQuitOnLastWindowClosed(false);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    app.setStyle(QStyleFactory::create("Fusion"));
    if (argc == 1)
        return restart_test::reopened();
    EXPECT(argc == 2 && temp.isValid() && QDir().mkpath(app.arguments()[1]));
    console::theme();
    EXPECT(restart_test::verify(temp.path()));
    Store store(temp.filePath("english.db"));
    Profile profile;
    profile.kind = "IPC";
    profile.name = "视频监控";
    profile.ip = "127.0.0.1";
    EXPECT(store.save(profile));
#ifdef Q_OS_WIN
    const auto originalLocale = QLocale();
    QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
#endif
    {
        Workbench w(store, 10, true);
        w.show();
        app.processEvents();
        auto *lang = w.findChild<QComboBox *>("desktop/language");
        EXPECT(lang && lang->currentIndex() == 0 && lang->isVisible());
#ifdef Q_OS_WIN
        EXPECT(checkMonitorLanguage(w, false, QDir(app.arguments()[1])) == 0);
        EXPECT(lang->isVisible());
#endif
        lang->setCurrentIndex(1);
        EXPECT(QSettings().value("desktop/language").toInt() == 1 && ui::text("视频监控") == "视频监控");
        w.close();
    }
    ui::installLanguage();
    Workbench w(store, 0, true);
    w.resize(1440, 880);
    w.show();
    auto wait = [&](int duration = 90) {
        QEventLoop loop;
        QTimer::singleShot(duration, &loop, &QEventLoop::quit);
        loop.exec();
    };
    wait();
#ifdef Q_OS_WIN
    EXPECT(checkMonitorLanguage(w, true, QDir(app.arguments()[1])) == 0);
    QLocale::setDefault(originalLocale);
#endif
    const QRegularExpression chinese("[\\x{4e00}-\\x{9fff}]");
    // Exercise connection-state transitions directly, without opening a socket.
    auto *control = w.findChild<DevicePage *>();
    auto *data = w.findChild<TofuPage *>();
    auto *controlState = w.findChild<QLabel *>("controlState");
    auto *dataState = w.findChild<QLabel *>("dataState");
    auto *consoleLog = w.findChild<QTableWidget *>("monitorMessages");
    EXPECT(control && data && controlState && dataState && consoleLog);
    for (const auto &state :
         QStringList{"连接中", "登录中", "已登录", "匿名会话", "查询中", "查询成功", "部分读数", "查询失败",
                     "会话失败", "已取消", "连接中断", "已断开"}) {
        control->controlStatus(profile.ip, 8888, state);
        const auto tip = controlState->toolTip();
        EXPECT(tip.startsWith("Control  127.0.0.1:8888") && tip.endsWith(ui::text(state)) &&
               !tip.contains(chinese) && consoleLog->item(0, 1)->text().endsWith(ui::text(state)));
    }
    for (const auto &state :
         QStringList{"连接中…", "TCP 已连接 · 等待协议数据", "已收协议帧 · 等待参数或图像",
                     "已收业务帧 · 等待图像", "已收到图像", "画面停更", "已断开"}) {
        data->dataStatus(profile.ip, 8089, state);
        const auto tip = dataState->toolTip();
        EXPECT(tip.startsWith("Data  127.0.0.1:8089") && tip.endsWith(ui::text(state)) &&
               !tip.contains(chinese) && consoleLog->item(0, 1)->text().endsWith(ui::text(state)));
    }
    qInfo() << "PASS 19 control and data transitions and console";
    auto *tree = w.findChild<QTreeWidget *>("deviceTree");
    EXPECT(tree && !tree->findItems("视频监控", Qt::MatchContains | Qt::MatchRecursive).isEmpty());
    auto snap = [&](const QString &file) { return w.grab().save(app.arguments()[1] + "/" + file + ".png"); };
    const auto *camera = tree->findItems(profile.name, Qt::MatchContains | Qt::MatchRecursive).first();
    EXPECT(camera->toolTip(0).contains("Double-click") && !camera->toolTip(0).contains(chinese));
    auto button = [&](const QString &id) { return w.findChild<QAbstractButton *>(id); };
    int untranslated = 0;
    auto checkCaptions = [&](const QString &page) {
        auto check = [&](QWidget *widget, const QString &caption) {
            if (caption.contains(chinese))
                qWarning() << "Untranslated control" << ++untranslated << page << widget->objectName()
                           << caption;
        };
        for (auto *widget : w.findChildren<QWidget *>()) {
            if (!widget->isVisible())
                continue;
            check(widget, widget->toolTip());
            if (qobject_cast<QAbstractButton *>(widget) || qobject_cast<QSlider *>(widget))
                check(widget, widget->accessibleName());
            if (auto *b = qobject_cast<QAbstractButton *>(widget))
                check(b, b->text());
            if (auto *label = qobject_cast<QLabel *>(widget))
                check(label, label->text());
            if (auto *edit = qobject_cast<QLineEdit *>(widget))
                check(edit, edit->placeholderText());
            if (auto *edit = qobject_cast<QPlainTextEdit *>(widget))
                check(edit, edit->placeholderText());
            if (auto *bar = qobject_cast<QTabBar *>(widget))
                for (int i = 0; i < bar->count(); ++i)
                    check(bar, bar->tabText(i));
            if (auto *group = qobject_cast<QGroupBox *>(widget))
                check(group, group->title());
            if (auto *table = qobject_cast<QTableWidget *>(widget))
                for (int i = 0; i < table->columnCount(); ++i)
                    if (auto *h = table->horizontalHeaderItem(i))
                        check(table, h->text());
            if (auto *combo = qobject_cast<QComboBox *>(widget))
                for (int i = 0; i < combo->count(); ++i) {
                    auto label = combo->itemText(i);
                    // Preserve the native language name and the user's own camera name.
                    if ((combo->objectName() == "desktop/language" && label == "简体中文") ||
                        (combo->objectName() == "mapDevice" && label == profile.name + " (no location)"))
                        continue;
                    check(combo, label);
                }
        }
    };
    auto go = [&](const QString &name) {
        auto *b = button("goto" + name);
        if (!b || !b->isVisible() || !b->isEnabled())
            return false;
        b->click();
        wait();
        checkCaptions(name);
        return true;
    };
    EXPECT(button("goto视频监控")->text() == "Video" && button("goto系统设置")->text() == "Setup");
    auto *panel = w.findChild<QScrollArea *>("monitorPanel");
    EXPECT(panel && snap("home"));
    // Inspect both actual menus, closing without opening a session or invoking any action.
    for (bool context : {false, true}) {
        QObject scope;
        bool observed = false;
        QTimer::singleShot(45, &scope, [&] {
            auto *popup = qobject_cast<QMenu *>(app.activePopupWidget());
            if (!popup)
                return;
            QStringList labels;
            for (auto *action : popup->actions())
                if (!action->isSeparator() && action->isVisible())
                    labels << action->text();
            observed =
                labels.size() == (context ? 6 : 7) && labels.filter(chinese).isEmpty() &&
                labels.contains(context ? "Main stream" : "Recorders") &&
                popup->grab().save(app.arguments()[1] + (context ? "/tree-menu.png" : "/device-menu.png"));
            popup->close();
        });
        if (context) {
            const auto pos = tree->visualItemRect(camera).center();
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, tree->viewport()->mapToGlobal(pos));
            app.sendEvent(tree->viewport(), &event);
        } else
            button("deviceMenu")->click();
        if (!observed && app.activePopupWidget())
            wait(90);
        EXPECT(observed);
    }
    for (int width : {1024, 1280, 1440}) {
        w.resize(width, 760);
        wait();
        qInfo() << "English monitor" << w.size() << panel->viewport()->width() << panel->widget()->sizeHint()
                << panel->horizontalScrollBar()->maximum();
        EXPECT(panel->horizontalScrollBar()->maximum() == 0);
        EXPECT(snap("home-" + QString::number(width)));
    }
    // Exercise the 433 px English content width observed on Windows even
    // when this runner has narrower default fonts.
    const int savedContent = panel->widget()->minimumWidth();
    const int savedMin = panel->minimumWidth(), savedMax = panel->maximumWidth();
    panel->widget()->setMinimumWidth(433);
    w.resize(1280, 760);
    wait();
    EXPECT(panel->viewport()->width() >= 433 && !panel->horizontalScrollBar()->maximum());
    EXPECT(snap("home-wide-controls"));
    qInfo() << "PASS wide English controls" << panel->viewport()->width();
    panel->widget()->setMinimumWidth(savedContent);
    panel->setMinimumWidth(savedMin);
    panel->setMaximumWidth(savedMax);
    w.resize(1440, 880);
    auto *deviceSearch = w.findChild<QLineEdit *>("deviceSearch");
    EXPECT(deviceSearch && button("quickAccess"));
    deviceSearch->setText("未配置设备");
    button("quickAccess")->click();
    EXPECT(consoleLog->item(0, 1)->text().startsWith("No matching profile") &&
           deviceSearch->text() == "未配置设备");
    deviceSearch->clear();
    EXPECT(go("电子地图") && snap("map"));
    store.log("设备控制", "原始操作记录", profile.ip, 1);
    EXPECT(go("视频回放"));
    {
        QTemporaryDir samples;
        const auto fileName = "CH01-" + profile.name + ".mp4";
        QFile sample(samples.filePath(fileName));
        EXPECT(samples.isValid() && sample.open(QIODevice::WriteOnly));
        sample.close();
        auto *review = w.findChild<media::Review *>();
        EXPECT(review);
        review->setFolder(samples.path());
        review->refresh();
        auto *files = review->findChild<QTableWidget *>();
        EXPECT(files && files->rowCount() == 1 && files->item(0, 0)->text() == fileName &&
               files->item(0, 0)->toolTip().startsWith("Click to select") &&
               files->item(0, 0)->toolTip().contains(fileName));
        bool countFound = false;
        for (auto *label : review->findChildren<QLabel *>())
            countFound |= label->text() == "Found 1";
        EXPECT(countFound);
        checkCaptions("playback results");
        EXPECT(snap("playback-results"));
    }
    qInfo() << "PASS profile lookup, playback count and unchanged input and file name";
    EXPECT(go("日志查询") && button("goto日志查询")->text() == "Message");
    auto *logs = w.findChild<Journal *>("journalLogs");
    auto *types = logs->findChild<QComboBox *>("cboxLogType");
    auto *diary = logs->findChild<QTableWidget *>("journalTable");
    auto *more = button("journalMore");
    EXPECT(types && diary && more && !more->isChecked() && snap("log-english"));
    const QStringList names{"General", "Device", "Alarm", "User Operation"};
    for (int i = 0; i < names.size(); ++i)
        EXPECT(types->itemText(i) == names[i]);
    types->setCurrentIndex(1);
    EXPECT(types->currentData() == "设备日志" && !button("ckLogType")->isChecked());
    button("ckLogType")->click();
    button("journalQuery")->click();
    wait();
    EXPECT(diary->rowCount() == 1 && diary->item(0, 5)->text() == "Device" &&
           diary->item(0, 3)->text() == "原始操作记录");
    more->click();
    wait();
    checkCaptions("log filters");
    EXPECT(snap("log-filters"));
    auto cancelQuestion = [&](const QString &id, const QString &part) {
        auto *action = button(id);
        if (!action || !action->isVisible() || !action->isEnabled())
            return false;
        bool ok = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &w, [&] {
            auto *dialog = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!dialog)
                return;
            auto *box = qobject_cast<QMessageBox *>(dialog);
            if (!box || !box->button(QMessageBox::No))
                return dialog->reject();
            ok = box->defaultButton() == box->button(QMessageBox::No) &&
                 !box->windowTitle().contains(chinese) && !box->text().contains(chinese) &&
                 box->text().contains(part) &&
                 box->grab().save(app.arguments()[1] + "/" + id + "-cancel.png");
            box->button(QMessageBox::No)->click();
        });
        timer.start(35);
        action->click();
        return ok;
    };
    diary->selectRow(0);
    EXPECT(cancelQuestion("journalDelete", "1 local log entry"));
    EXPECT(cancelQuestion("journalClear", "1 local log entry"));
    button("journalQuery")->click();
    EXPECT(diary->rowCount() == 1 && diary->item(0, 3)->text() == "原始操作记录");
    more->click();
    EXPECT(go("系统设置"));
    EXPECT(go("基本设置") && snap("settings"));
    auto *presets = panel->findChild<QTableWidget *>("monitorPresets");
    auto *up = button("motion8");
    auto *mode = panel->findChild<QComboBox *>("monitorAI");
    auto *speed = panel->findChild<QSlider *>("monitorHandSpeed");
    EXPECT(presets && up && mode && speed && up->accessibleName() == "Up");
    for (int i = 0; i < 4; ++i) {
        const auto name = QString("Shortcut F%1").arg(i + 1);
        EXPECT(presets->toolTip().contains(name) && presets->cellWidget(i, 2)->toolTip().contains(name));
    }
    EXPECT(speed->toolTip().contains("Shortcut V") && mode->toolTip().count("Shortcut ") == 6);
    EXPECT(button("monitorPanorama")->toolTip().contains("Shortcut B") &&
           up->toolTip().contains("Shortcut W") && up->toolTip().contains("off for this session"));
    // Save, reopen, then discard a reset. No command is issued.
    for (bool reopen : {false, true}) {
        QObject scope;
        bool finished = false;
        QTimer::singleShot(40, &scope, [&] {
            auto *box = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!box)
                return;
            auto *pages = box->findChild<QTabWidget *>("shortcutPages");
            auto *first = box->findChild<QKeySequenceEdit *>("monitorKey_presetpos1");
            auto *second = box->findChild<QKeySequenceEdit *>("monitorKey_presetpos2");
            auto *top = box->findChild<QKeySequenceEdit *>("monitorKey_top");
            auto *save = box->findChild<QPushButton *>("keysSave");
            auto *notice = box->findChild<QLabel *>("shortcutWarning");
            auto *reset = box->findChild<QPushButton *>("keysDefault");
            auto *cancel = box->findChild<QPushButton *>("keysCancel");
            if (!pages || !first || !second || !top || !save || !notice || !reset || !cancel ||
                box->windowTitle() != "Keyboard Shortcuts" || pages->tabText(0) != "Monitor Keys" ||
                pages->tabText(1) != "Page Navigation" || save->text() != "Save")
                return box->reject();
            checkCaptions("shortcut editor");
            if (reopen) {
                if (first->keySequence() != QKeySequence("F9") || !second->keySequence().isEmpty() ||
                    top->keySequence() != QKeySequence("H") ||
                    !box->grab().save(app.arguments()[1] + "/monitor-keys.png"))
                    return box->reject();
                pages->setCurrentIndex(1);
                wait(60);
                checkCaptions("page shortcuts");
                if (!box->grab().save(app.arguments()[1] + "/navigation-keys.png"))
                    return box->reject();
                reset->click();
                cancel->click();
            } else {
                first->setKeySequence(QKeySequence("F2"));
                save->click();
                if (!box->isVisible() || !notice->text().startsWith("Duplicate"))
                    return box->reject();
                first->setKeySequence(QKeySequence("F9"));
                top->setKeySequence(QKeySequence("H"));
                QKeyEvent clear(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
                app.sendEvent(second, &clear);
                save->click();
            }
            finished = !box->isVisible();
            if (!finished)
                box->reject();
        });
        button("shortcutSettings")->click();
        EXPECT(finished && presets->cellWidget(0, 2)->toolTip().contains("Shortcut F9") &&
               presets->cellWidget(1, 2)->toolTip().contains("Unassigned"));
        EXPECT(!presets->toolTip().contains("F1") && !presets->toolTip().contains("F2") &&
               presets->toolTip().contains("F3") && up->toolTip().contains("Shortcut H") &&
               !up->toolTip().contains("Shortcut W") && up->toolTip().count("Shortcut ") == 1);
    }
    auto *policy = w.findChild<QComboBox *>("desktop/tablePolicy");
    auto *lang = w.findChild<QComboBox *>("desktop/language");
    EXPECT(lang && lang->currentIndex() == 1 && lang->itemText(0) == "简体中文");
    EXPECT(policy && policy->itemText(1) == "Single, press to edit");
    policy->setCurrentIndex(2);
    EXPECT(QSettings().value("desktop/tablePolicy").toInt() == 2);
    auto *fleet = w.findChild<QTreeWidget *>("fleetTree");
    auto *filter = w.findChild<QComboBox *>("fleetFilter");
    auto *search = w.findChild<QLineEdit *>("fleetSearch");
    auto *hint = w.findChild<QLabel *>("fleetHint");
    EXPECT(fleet && filter && search && hint);
    const QStringList headings{"Name / Group", "Device address", "Type", "Vendor", "Product code"};
    const QRegularExpression plural(R"(\b1 (?:IPC |NVR |GSS )?profiles\b)");
    for (const QString &kind : QStringList{"NVR", "IPC", "GSS"}) {
        EXPECT(go(kind == "NVR" ? "录像机管理" : kind == "IPC" ? "摄像机管理" : "广域光电搜索器"));
        EXPECT(filter->currentData() == kind && fleet->isVisible() &&
               fleet->columnCount() == headings.size());
        for (int col = 0; col < headings.size(); ++col)
            EXPECT(fleet->headerItem()->text(col) == headings[col]);

        Profile p;
        p.kind = kind;
        p.name = "Sim-" + kind;
        p.ip = "192.0.2.20";
        p.enabled = false;
        QByteArray csv;
        EXPECT(FleetCsv::encode({p}, kind, csv).isEmpty());
        const auto path = temp.filePath(kind + ".csv");
        QFile file(path);
        EXPECT(file.open(QIODevice::WriteOnly) && file.write(csv) == csv.size());
        file.close();
        search->setText(p.name);
        auto exercise = [&](const QString &action) {
            auto *control = button(action == "append" || action == "replace" ? "fleetImport"
                                   : action == "export"                      ? "fleetExport"
                                                                             : "fleetClear");
            if (!control || !control->isVisible() || !control->isEnabled())
                return false;
            int steps = 0;
            bool ok = true;
            QTimer timer;
            QObject::connect(&timer, &QTimer::timeout, &w, [&] {
                auto *dialog = qobject_cast<QDialog *>(app.activeModalWidget());
                if (!dialog)
                    return;
                if (++steps > 3 || dialog->windowTitle().contains(chinese)) {
                    ok = false;
                    return dialog->reject();
                }
                if (auto *picker = qobject_cast<QFileDialog *>(dialog)) {
                    const auto format = picker->nameFilters().filter("*.csv").value(0);
                    auto *notice = picker->findChild<QLabel *>("fleetCsvNotice");
                    ok = ok && notice && !notice->text().contains(chinese) && format.contains(kind);
                    if (!ok)
                        return picker->reject();
                    picker->selectNameFilter(format);
                    picker->setDirectory(temp.path());
                    const auto target = action == "export" ? temp.filePath("out.csv") : path;
                    picker->selectFile(target);
                    if (auto *field = picker->findChild<QLineEdit *>("fileNameEdit"))
                        field->setText(QFileInfo(target).fileName());
                    if (picker->selectedFiles().value(0) != target) {
                        ok = false;
                        return picker->reject();
                    }
                    QMetaObject::invokeMethod(picker, "accept", Qt::DirectConnection);
                    return;
                }
                auto *box = qobject_cast<QMessageBox *>(dialog);
                if (!box) {
                    ok = false;
                    return dialog->reject();
                }
                const auto text = box->text() + box->informativeText();
                ok = ok && !text.contains(chinese) && !text.contains(plural);
                for (auto *b : box->buttons())
                    ok = ok && !b->text().contains(chinese);
                if (action == "replace" && steps == 2) {
                    if (auto *replace = box->findChild<QPushButton *>("fleetCsvReplace"))
                        return replace->click();
                    ok = false;
                }
                if (action == "clear")
                    ok = ok && text.contains("matching") && text.contains("profile");
                else if (action == "replace")
                    ok = ok && box->objectName() == "fleetCsvReplaceConfirm" && text.contains(kind);
                else
                    ok = ok && text.contains(kind + " profile") &&
                         box->objectName() ==
                             (action == "append" ? "fleetCsvImportConfirm" : "fleetCsvExportConfirm");
                if (!ok)
                    qWarning() << action << box->objectName() << text;
                ok = ok && box->grab().save(app.arguments()[1] + "/fleet-" + kind + "-" + action + ".png");
                if (ok && action == "append")
                    return box->button(QMessageBox::Yes)->click();
                box->reject();
            });
            timer.start(40);
            control->click();
            timer.stop();
            return ok && steps == (action == "clear" ? 1 : action == "replace" ? 3 : 2);
        };
        EXPECT(exercise("append"));
        EXPECT(hint->text().startsWith("Imported 1 profile.") && hint->text().endsWith("shows 1."));
        auto row = [&] { return fleet->findItems(p.name, Qt::MatchExactly | Qt::MatchRecursive).value(0); };
        EXPECT(row() && row()->parent()->text(0) == "Ungrouped" && row()->text(2) == "Disabled");
        p.id = row()->data(0, Qt::UserRole).toInt();
        fleet->setCurrentItem(row());
        wait();
        // Keep host network interfaces out of the profile-page screenshots.
        if (auto *pane = button("fleetToggleSearch"); pane && pane->isVisible() && pane->isChecked())
            pane->click();
        wait();
        EXPECT(!hint->text().contains(chinese));
        EXPECT(snap("fleet-" + kind) && exercise("export") && exercise("clear") && exercise("replace"));
        // Names matching built-in captions are user data, including literal group names.
        p.name = "停用";
        p.vendor = "厂家";
        p.model = "产品代号";
        p.group = "未分组";
        EXPECT(store.save(p));
        search->clear();
        wait();
        EXPECT(row() && row()->parent()->text(0) == p.group && row()->text(2) == "Disabled" &&
               row()->text(3) == p.vendor && row()->text(4) == p.model);
        if (kind == "NVR") {
            auto *recorder = w.findChild<QComboBox *>("fleetRecorder");
            EXPECT(recorder && recorder->isVisible() && recorder->itemText(0) == "Unspecified");
            // Showing the selector again must not reinterpret a name as a translatable state.
            recorder->hide();
            recorder->show();
            const int index = recorder->findData(p.name);
            EXPECT(index > 0 && recorder->itemText(index) == p.name && recorder->itemData(index) == p.name);
        }
        if (kind == "IPC") {
            auto initial = fleet->findItems(profile.name, Qt::MatchExactly | Qt::MatchRecursive).value(0);
            EXPECT(initial && initial->parent() != row()->parent() &&
                   initial->parent()->text(0) == "Ungrouped");
            fleet->setCurrentItem(row());
            initial->setSelected(true);
            EXPECT(button("fleetRemove")->text() == "Remove (2)");
        }
        EXPECT(store.remove(p.id) && store.profiles().size() == 1);
        qInfo() << "PASS English fleet CSV, captions and raw values" << kind;
    }
    EXPECT(go("用户管理"));
    // Import a temporary, inactive record. Names and notes may themselves match translation keys.
    {
        auto *table = w.findChild<QTableWidget *>("operators");
        auto *status = w.findChild<QLabel *>("operatorStatus");
        EXPECT(table && status && table->rowCount() == 0);
        button("operatorAdd")->click();
        const auto secret = QUuid::createUuid().toString();
        w.findChild<QLineEdit *>("operatorName")->setText("LocalFixture");
        w.findChild<QLineEdit *>("operatorPassword")->setText(secret);
        w.findChild<QLineEdit *>("operatorRepeat")->setText(secret);
        button("operatorSave")->click();
        EXPECT(table->rowCount() == 1 && status->text() == "Saved LocalFixture" &&
               table->item(0, 1)->text() == "Administrator" && table->item(0, 2)->text() == "Enabled");

        bool retry = false;
        QTimer::singleShot(60, &app, [&] {
            auto *login = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!login)
                qFatal("Missing fixture login");
            auto *name = login->findChild<QLineEdit *>("loginName");
            auto *secretEdit = login->findChild<QLineEdit *>("loginPassword");
            name->setText("视频监控");
            const bool retained = name->text() == "视频监控" && secretEdit->placeholderText() == "Enter local password";
            login->findChild<QPushButton *>("operatorEnter")->click();
            retry = retained && secretEdit->placeholderText() == "Re-enter local password" &&
                    login->findChild<QLabel *>("loginStatus")->text() == "Incorrect credentials or inactive account.";
            login->grab().save(app.arguments()[1] + "/login-retry.png");
            login->reject();
        });
        EXPECT(!Operators::login(store, [](vault::Action, const QString &, QString &, QString &) { return false; }));
        EXPECT(retry);

        const auto fileName = temp.filePath("operator.json");
        QFile sample(fileName);
        const QJsonObject record{{"name", "视频监控"}, {"note", "用户管理"}, {"rights", 13}};
        const auto bytes = QJsonDocument(QJsonArray{record}).toJson();
        EXPECT(sample.open(QIODevice::WriteOnly) && sample.write(bytes) == bytes.size());
        sample.close();
        bool picked = false;
        QTimer pick;
        QObject::connect(&pick, &QTimer::timeout, &w, [&] {
            auto *dialog = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!dialog)
                return;
            auto *picker = qobject_cast<QFileDialog *>(dialog);
            if (!picker || picked || picker->windowTitle().contains(chinese))
                return dialog->reject();
            picker->setDirectory(temp.path());
            picker->selectFile(fileName);
            if (auto *field = picker->findChild<QLineEdit *>("fileNameEdit"))
                field->setText(QFileInfo(fileName).fileName());
            picked = true;
            QMetaObject::invokeMethod(picker, "accept", Qt::DirectConnection);
        });
        pick.start(45);
        button("operatorImport")->click();
        pick.stop();
        EXPECT(picked && table->rowCount() == 2 && status->text().startsWith("Imported 1 account awaiting"));
        EXPECT(table->item(1, 0)->text() == "视频监控" && table->item(1, 4)->text() == "用户管理");
        EXPECT(table->item(1, 1)->text() == "Operator" && table->item(1, 2)->text() == "Needs password");
        EXPECT(table->item(1, 3)->text() == "Video, Maps, Message" &&
               table->item(1, 3)->data(Qt::UserRole).toInt() == 13 && snap("operator-english"));
        table->selectRow(1);
        EXPECT(button("right0")->isChecked() && !button("right1")->isChecked() &&
               button("right2")->isChecked() && button("right3")->isChecked());
        EXPECT(cancelQuestion("operatorDelete", "selected local user?"));
        EXPECT(cancelQuestion("operatorClear", "Delete all regular operators?"));
        QSqlQuery saved("SELECT name,rights,note,active FROM local_operator WHERE active=0",
                        store.accounts());
        EXPECT(saved.next() && saved.value(0) == "视频监控" && saved.value(1).toInt() == 13 &&
               saved.value(2) == "用户管理" && !saved.value(3).toBool() && !saved.next());
    }
    EXPECT(go("其他设置") && go("设备参数") && snap("device"));
    auto *list = w.findChild<QListWidget *>("deviceCatalog");
    auto *title = w.findChild<QLabel *>("deviceParameterTitle");
    EXPECT(list && title && list->count() == CameraWire::catalog().size());
    QWidget *parent = list->parentWidget();
    while (parent && !qobject_cast<QTabWidget *>(parent))
        parent = parent->parentWidget();
    auto *tabs = qobject_cast<QTabWidget *>(parent);
    EXPECT(tabs && tabs->count() >= 7);
    for (int i = 0; i < tabs->count(); ++i) {
        tabs->setCurrentIndex(i);
        wait(40);
        checkCaptions(tabs->tabText(i));
    }
    tabs->setCurrentIndex(1);
    for (int i = 0; i < list->count(); ++i) {
        list->setCurrentRow(i);
        const auto cmd = CameraWire::catalog().at(i);
        const auto display = ui::text(QString::fromUtf8(cmd.name));
        EXPECT(!display.contains(chinese) && title->text() == display);
        EXPECT(list->item(i)->text() == CameraWire::hex(cmd.code, 4) + "    " + display &&
               list->item(i)->data(Qt::UserRole).toInt() == cmd.code);
    }
    for (const auto &id : {"deviceCustomParameters", "deviceImageMix", "deviceImageConfig"}) {
        auto *group = button(id);
        EXPECT(group && group->isVisible() && !group->toolTip().contains(chinese));
        group->click();
        EXPECT(!group->toolTip().contains(chinese));
    }
    checkCaptions("Device settings after selection");
    EXPECT(list->currentItem()->data(Qt::UserRole).toInt() == 0x0E0E && snap("device-catalog"));
    tabs->setCurrentIndex(3);
    auto *input = w.findChild<QPlainTextEdit *>("deviceSampleInput");
    auto *output = w.findChild<QPlainTextEdit *>("deviceSampleOutput");
    for (const int code : {0x0B1E, 0x0E05}) {
        auto *sample = button("deviceSample" + CameraWire::hex(code, 4));
        EXPECT(sample && input && output && sample->isVisible() && sample->text().endsWith(" sample"));
        sample->click();
        const auto raw = CameraWire::example(code);
        EXPECT(CameraWire::fromHex(input->toPlainText()) == raw);
        output->clear();
        button("deviceParse")->click();
        const auto displayed = output->toPlainText();
        EXPECT(!displayed.contains(chinese) && displayed.contains("XOR verified"));
        EXPECT(displayed.contains(code == 0x0B1E ? "Drone detection" : "DEV0004"));
        EXPECT(CameraWire::fromHex(input->toPlainText()) == raw);
    }
    EXPECT(snap("device-samples"));
    auto payload = CameraWire::example(0x0E05).mid(9, 51);
    payload.replace(22, 7, QByteArray("用户") + char(0));
    const auto custom = CameraWire::encode(0x0E05, payload);
    input->setPlainText(QString::fromLatin1(custom.toHex(' ')));
    button("deviceParse")->click();
    EXPECT(output->toPlainText().contains("用户") && CameraWire::fromHex(input->toPlainText()) == custom);
    // A generated model or band is localizable, while a name read from the device is opaque.
    tabs->setCurrentIndex(0);
    auto *rawName = w.findChild<QLabel *>("deviceReading5");
    EXPECT(rawName && rawName->isVisible());
    rawName->setText("用户");
    tabs->setCurrentIndex(1);
    tabs->setCurrentIndex(0);
    wait(20);
    EXPECT(rawName->text() == "用户");
    rawName->setText("—");
    {
        MonitorPanel preview(nullptr);
        MonitorKeys keys(&preview, &preview, [] { return true; }, [] { return false; });
        QShortcut conflict(QKeySequence("F9"), &preview);
        keys.reload({&conflict});
        auto *table = preview.findChild<QTableWidget *>("monitorPresets");
        EXPECT(table && table->cellWidget(0, 2)->toolTip().contains("Unassigned") &&
               !table->toolTip().contains("F9"));
        keys.reload({});
        EXPECT(table->cellWidget(0, 2)->toolTip().contains("Shortcut F9") &&
               table->toolTip().count("F9") == 1);
        preview.resize(410, 980);
        preview.show();
        const QMap<int, QByteArray> data{{0x0E05, payload}, {0x0B1E, QByteArray::fromHex("0025")}};
        preview.present("127.0.0.1", true, false, false, 5, data, 0);
        auto *values = preview.findChild<QTableWidget *>("monitorReadings");
        EXPECT(values && values->item(0, 1)->text() == "Drone detection  ·  05" &&
               values->item(3, 1)->text() == "Visible or fused  ·  2" &&
               values->item(5, 1)->text() == "用户");
        EXPECT(preview.findChild<QCheckBox *>("monitorClass0")->text() == "UAV");
        wait(60);
        EXPECT(preview.grab().save(app.arguments()[1] + "/monitor-sample.png"));
        preview.present({}, false, false, false, 0, {}, 0);
        EXPECT(values->item(0, 1)->text() == "—" &&
               preview.findChild<QLabel *>("monitorStatus")->toolTip() == "Offline");
    }
    qInfo() << "PASS 13 menu entries, shortcut editor save/cancel/reopen, effective hints, name collisions,"
               " model and band display independent of raw values";
    EXPECT(go("ONVIF") && go("本地识别"));
    EXPECT(store.alarm("127.0.0.1") > 0 && go("目标与告警"));
    auto *events = w.findChild<Journal *>("journalEvents");
    auto *category = events->findChild<QComboBox *>("journalCategory");
    auto *rows = events->findChild<QTableWidget *>("journalTable");
    auto *ack = button("acknowledgeAlarm");
    EXPECT(category && !category->itemText(2).contains(chinese) && category->itemData(2) == "告警");
    category->setCurrentIndex(2);
    events->refresh();
    wait();
    EXPECT(rows && rows->rowCount() == 1 && ack && ack->isVisible());
    EXPECT(rows->item(0, 4)->text() == "Pending" && rows->item(0, 4)->data(Qt::UserRole).toBool());
    checkCaptions("alarm");
    rows->selectRow(0);
    wait();
    EXPECT(ack->isEnabled());
    ack->click();
    wait();
    EXPECT(!ack->isEnabled() && rows->item(0, 4)->text() == "Acknowledged" &&
           !rows->item(0, 4)->data(Qt::UserRole).toBool() && snap("alarm-ack"));
    EXPECT(store.ingest(profile.ip,
                        {{"ControlType", "AIInfo"},
                         {"WorkMode", 1},
                         {"ObjectCount", 1},
                         {"Object", QJsonObject{{"0", QJsonObject{{"Class", 161}, {"Count", 6}}}}}}));
    events->showStatistics();
#ifdef Q_OS_WIN
    // The Windows client starts on the dashboard. Verify both views and
    // exercise the raw-record deletion prompts only from the details view.
    auto *details = button("statisticsDetails");
    EXPECT(details && details->isVisible() && !details->isChecked() && !rows->isVisible());
    details->click();
    wait();
    EXPECT(details->isChecked() && rows->isVisible());
#endif
    EXPECT(category->currentData() == "统计" && button("statisticsDelete")->isVisible());
    EXPECT(button("eventCsv")->text() == "Raw messages CSV");
    EXPECT(cancelQuestion("statisticsDelete", "1 local statistics"));
    EXPECT(cancelQuestion("statisticsClear", "1 local statistics"));
    events->refresh();
    EXPECT(rows->rowCount() == 1 && rows->item(0, 1)->text() == profile.ip);
    QSettings().setValue("desktop/dashboard", true);
    QSettings().setValue("stats/label161", profile.name);
    events->showStatistics();
    events->refresh();
    wait();
    auto *dashboard = events->findChild<QWidget *>("targetDashboard");
    EXPECT(dashboard && dashboard->isVisible() && dashboard->accessibleName() == "Target dashboard" &&
           dashboard->accessibleDescription().contains("161 " + profile.name + " × 6") &&
           snap("target-dashboard"));
    checkCaptions("target dashboard");
    EXPECT(button("statisticsDeviceCache") && button("statisticsDeviceCache")->isVisible());
    button("statisticsDeviceCache")->click();
    wait();
    checkCaptions("empty device history");
    EXPECT(!events->findChild<QDialog *>("statisticsHistoryDialog"));
    QSettings().remove("desktop/dashboard");
    QSettings().remove("stats/label161");
    qInfo() << "PASS two cancelled statistics deletions, dashboard counts and original custom label";
    category->setCurrentIndex(2);
    events->refresh();
    EXPECT(category->currentData() == "告警" && button("eventCsv")->text() == "Export CSV");
    EXPECT(go("48M 管理") && snap("tofu"));
    EXPECT(go("视频监控") && store.profiles().first().name == profile.name);
    // VideoPage refreshes recording, patrol and volume labels every 300 ms.
    wait(720);
    checkCaptions("monitor after refresh");
    EXPECT(button("videoRecord") && button("videoRecord")->toolTip() == "Record");
    EXPECT(button("videoPatrol") && button("videoPatrol")->toolTip() == ui::text("至少接入两路视频后可轮巡"));
    auto *readings = panel->findChild<QTableWidget *>("monitorReadings");
    EXPECT(readings && readings->isVisible() && readings->rowCount() == 6);
    for (int row = 0; row < readings->rowCount(); ++row)
        EXPECT(!readings->item(row, 0)->text().contains(chinese));
    button("monitorPanorama")->click();
    wait();
    checkCaptions("Preset controls");
    for (int col = 0; col < 3; ++col)
        for (int row = 0; row < 20; ++row) {
            auto *preset = button(QString("cameraPreset%1Row%2").arg(col).arg(row));
            EXPECT(preset && !preset->isEnabled() && !preset->accessibleName().contains(chinese) &&
                   !preset->toolTip().contains(chinese));
        }
    button("monitorMotion")->click();
    EXPECT(untranslated == 0);
    qInfo() << "PASS English parameter catalog, two local samples, six readings, 60 preset controls,"
               " user roles and permissions, four cancelled questions and unchanged records";
    {
        bool preserved = false, warning = false, consent = false;
        QTimer service;
        QObject::connect(&service, &QTimer::timeout, &w, [&] {
            auto *dialog = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!dialog)
                return;
            if (auto *box = qobject_cast<QMessageBox *>(dialog)) {
                consent = box->defaultButton() == box->button(QMessageBox::No) &&
                          box->text().contains("account " + profile.name) &&
                          box->text().contains("127.0.0.1:8888") &&
                          box->informativeText().contains("plain text");
                return box->reject();
            }
            if (preserved || dialog->objectName() != "devicePasswordChange")
                return dialog->reject();
            for (auto *label : dialog->findChildren<QLabel *>()) {
                preserved |= label->text() == profile.name;
                warning |= label->text().contains("plain text");
            }
            if (!preserved)
                return dialog->reject();
            dialog->findChild<QLineEdit *>("deviceOldPassword")->setText("dummy");
            dialog->findChild<QLineEdit *>("deviceNewPassword")->setText("test-only");
            dialog->findChild<QLineEdit *>("deviceRepeatPassword")->setText("test-only");
            QTimer::singleShot(0, dialog->findChild<QPushButton *>("devicePasswordApply"),
                               &QPushButton::click);
        });
        service.start(40);
        const auto cancelled = confirmDevicePassword(
            &w, profile.ip, 8888, profile.name, [] { return true; }, [](const QString &) { return true; });
        EXPECT(preserved && warning && consent && cancelled.isEmpty());
    }
    control->activity(profile.name);
    EXPECT(consoleLog->item(0, 1)->text() == profile.name);
    qInfo() << "PASS password warnings, cancel, original account and console payload";
    QDoubleSpinBox measured;
    measured.setSpecialValueText("请填写实测值");
    measured.setSuffix(" 秒");
    measured.show();
    wait();
    EXPECT(measured.specialValueText() == "Enter measured value" && measured.suffix() == " s");
    measured.close();
    // Check the launcher and the read-only form without opening any device.
    bool localized = false;
    QTimer::singleShot(60, &app, [&] {
        auto *chooser = app.activeModalWidget();
        if (!chooser)
            qFatal("Missing launcher");
        localized = chooser->windowTitle() == "TOFU6 Command System";
        for (auto *b : chooser->findChildren<QPushButton *>())
            localized &= !b->text().contains(chinese);
        for (auto *l : chooser->findChildren<QLabel *>())
            localized &= !l->text().contains(chinese);
        chooser->grab().save(app.arguments()[1] + "/launcher.png");
        chooser->findChild<QPushButton *>("startReadOnly")->click();
    });
    EXPECT(startup::choose() == startup::Inspect && localized);
    ReadOnlyWindow inspection;
    inspection.show();
    wait();
    EXPECT(inspection.findChild<QPushButton *>("readOnlyStart")->text() == "Query");
    EXPECT(inspection.findChild<QLineEdit *>("readOnlyIp")->text().isEmpty());
    EXPECT(inspection.grab().save(app.arguments()[1] + "/read-only.png"));
    inspection.close();
    SimDevice simulator;
    EXPECT(simulator.start() && isolation::enterSimulation(simulator.devicePort(), simulator.tofuPort()));
    Store session(temp.filePath("practice.sqlite"));
    Workbench training(session, 2);
    EXPECT(training.attachSimulation(simulator));
    training.resize(1440, 880);
    training.show();
    auto *state = training.findChild<QLabel *>("practiceState");
    auto *fault = training.findChild<QComboBox *>("practiceFault");
    EXPECT(state && fault);
    auto received = [&] {
        return state->text() == "1 frame received" || state->text().endsWith(" frames received");
    };
    for (int attempt = 0; attempt < 60 && !received(); ++attempt)
        wait(100);
    EXPECT(received() && training.windowTitle().contains("Simulation"));
    EXPECT(training.grab().save(app.arguments()[1] + "/simulation.png"));
    EXPECT(englishParameters(training, app.arguments()[1]) == 0);
    for (auto *b : training.findChild<QToolBar *>("practiceBar")->findChildren<QPushButton *>())
        EXPECT(!b->text().contains(chinese));
    fault->setCurrentIndex(3);
    EXPECT(state->text() == "Pause images");
    training.findChild<QPushButton *>("stopAll")->click();
    EXPECT(state->text() == "Data disconnected");
    training.close();
    qInfo() << "PASS launcher, read-only form, decimal units and virtual camera state transitions";
    lang->setCurrentIndex(0);
    EXPECT(!QSettings().value("desktop/language").toInt());
    w.close();
    qInfo()
        << "PASS English labels on restart, 15 pages, database keys, alarm acknowledgment and source name";
    return 0;
}
