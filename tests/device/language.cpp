#include "desk/ConsoleStyle.h"
#include "desk/Journal.h"
#include "desk/FleetCsv.h"
#include "desk/Language.h"
#include "desk/Workbench.h"
#include "restart.h"

#define EXPECT(x)                                                                                            \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            qWarning() << "Failed" << __LINE__ << #x;                                                        \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

int main(int argc, char **argv) {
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
    {
        Workbench w(store, 10, true);
        w.show();
        app.processEvents();
        auto *lang = w.findChild<QComboBox *>("desktop/language");
        EXPECT(lang && lang->currentIndex() == 0 && lang->isVisible());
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
    auto *tree = w.findChild<QTreeWidget *>("deviceTree");
    EXPECT(tree && !tree->findItems("视频监控", Qt::MatchContains | Qt::MatchRecursive).isEmpty());
    auto snap = [&](const QString &file) { return w.grab().save(app.arguments()[1] + "/" + file + ".png"); };
    const QRegularExpression chinese("[\\x{4e00}-\\x{9fff}]");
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
            if (auto *b = qobject_cast<QAbstractButton *>(widget))
                check(b, b->text());
            if (auto *label = qobject_cast<QLabel *>(widget))
                check(label, label->text());
            if (auto *edit = qobject_cast<QLineEdit *>(widget))
                check(edit, edit->placeholderText());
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
    for (int width : {1024, 1280, 1440}) {
        w.resize(width, 760);
        wait();
        qInfo() << "English monitor" << w.size() << panel->viewport()->width() << panel->widget()->sizeHint()
                << panel->horizontalScrollBar()->maximum();
        EXPECT(panel->horizontalScrollBar()->maximum() == 0);
        EXPECT(snap("home-" + QString::number(width)));
    }
    w.resize(1440, 880);
    EXPECT(go("电子地图") && snap("map"));
    store.log("设备控制", "原始操作记录", profile.ip, 1);
    EXPECT(go("视频回放") && go("日志查询") && button("goto日志查询")->text() == "Message");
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
    more->click();
    EXPECT(go("系统设置"));
    EXPECT(go("基本设置") && snap("settings"));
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
    EXPECT(go("其他设置") && go("设备参数") && snap("device") && go("ONVIF") && go("本地识别"));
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
    events->showStatistics();
    EXPECT(category->currentData() == "统计" && button("statisticsDelete")->isVisible());
    EXPECT(go("48M 管理") && snap("tofu"));
    EXPECT(go("视频监控") && store.profiles().first().name == profile.name);
    // VideoPage refreshes recording, patrol and volume labels every 300 ms.
    wait(720);
    checkCaptions("monitor after refresh");
    EXPECT(button("videoRecord") && button("videoRecord")->toolTip() == "Record");
    EXPECT(button("videoPatrol") && button("videoPatrol")->toolTip() == ui::text("至少接入两路视频后可轮巡"));
    EXPECT(untranslated == 0);
    lang->setCurrentIndex(0);
    EXPECT(!QSettings().value("desktop/language").toInt());
    w.close();
    qInfo()
        << "PASS English labels on restart, 15 pages, database keys, alarm acknowledgment and source name";
    return 0;
}
