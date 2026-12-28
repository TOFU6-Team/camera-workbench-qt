// Exercise the visible management pages with temporary application data only.
#include "desk/Workbench.h"
#include <QScrollArea>
#include <QTcpServer>
#include <QTcpSocket>
#include <algorithm>
#include "desk/Operators.h"
#include "desk/Fleet.h"
#include "desk/FleetCsv.h"
#include "desk/TableOutput.h"
#include "desk/ConsoleStyle.h"
#include "journal_actions.h"
#include "monitor_keys.h"
#include "journal_sync.h"
#include "journal_exports.h"
#include "fleet_csv_actions.h"
#include "fleet_csv_store.h"

#define CHECK(e)                                                                                             \
    do {                                                                                                     \
        if (!(e)) {                                                                                          \
            qCritical() << "Failed at" << __LINE__ << #e;                                                    \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

class OpenFolderProbe final : public QObject {
    Q_OBJECT
  public:
    QUrl path;
    QList<QUrl> reports;
  public slots:
    void capture(const QUrl &url) {
        path = url;
        reports.append(url);
    }
};

#ifdef Q_OS_WIN
static int checkProfileTree(const QString &path) {
    Store store(path);
    Profile p;
    p.name = "Tree camera";
    p.group = "Laboratory";
    p.kind = "IPC";
    p.ip = "127.0.0.1";
    CHECK(store.error.isEmpty() && store.save(p));
    p = store.profiles().value(0);
    CHECK(p.id);
    Workbench w(store, 0, true);
    w.show();
    qApp->processEvents();
    auto *tree = w.findChild<QTreeWidget *>("deviceTree");
    auto *search = w.findChild<QLineEdit *>("deviceSearch");
    auto *quick = w.findChild<QPushButton *>("quickAccess");
    auto *messages = w.findChild<QTableWidget *>("monitorMessages");
    auto *session = w.findChild<QLabel *>("currentSession");
    CHECK(tree && search && quick && messages && session);
    auto camera = [&] { return tree->findItems(p.name, Qt::MatchContains | Qt::MatchRecursive).value(0); };
    auto group = [&] { return tree->findItems(p.group, Qt::MatchExactly | Qt::MatchRecursive).value(0); };
    CHECK(camera() && group() && camera()->parent() == group() && camera()->childCount() == 2);
    tree->setCurrentItem(group());
    camera()->setExpanded(false);
    group()->setExpanded(false);
    store.devicesChanged();
    CHECK(group() && tree->currentItem() == group() && !group()->isExpanded() && !camera()->isExpanded());
    tree->topLevelItem(0)->setExpanded(false);
    search->setText("camera");
    CHECK(tree->topLevelItem(0)->isExpanded() && group()->isExpanded() && camera()->isExpanded());
    search->setText("no such device");
    CHECK(!camera() && !group());
    search->clear();
    CHECK(!tree->topLevelItem(0)->isExpanded() && tree->currentItem() == group() &&
          !group()->isExpanded() && !camera()->isExpanded());
    tree->expandAll();
    qInfo() << "PASS Windows device tree restores collapsed rows and group selection after search";

    const auto prefix = QString("access/profile-%1/").arg(p.id);
    QSettings prefs;
    auto cleanup = qScopeGuard([&] { prefs.remove(prefix); });
    prefs.setValue(prefix + "video", false);
    prefs.setValue(prefix + "data", false);
    // Even a regression on a direct stream command must stop at a cancelled editor.
    prefs.setValue(prefix + "auth", true);
    auto execute = [&](const QString &action, int expected, std::function<bool()> change = {}) {
        int choice = -1;
        bool clicked = false;
        QTimer cancel;
        QObject::connect(&cancel, &QTimer::timeout, &w, [&] {
            auto *dlg = qobject_cast<QDialog *>(qApp->activeModalWidget());
            if (!dlg)
                return;
            auto *stream = dlg->findChild<QComboBox *>("accessStream");
            auto matches = [&](const char *key, bool selected) {
                auto *box = dlg->findChild<QCheckBox *>(key);
                return box && box->isChecked() == selected;
            };
            auto *name = dlg->findChild<QLineEdit *>("accessName");
            bool valid = stream && name && name->text() == p.name && matches("accessControl", true) &&
                         matches("accessData", false) && matches("accessVideo", false) &&
                         matches("accessStartup", false);
            choice = valid ? stream->currentIndex() : -2;
            dlg->reject();
        });
        cancel.start(25);
        if (action.isEmpty()) {
            quick->click();
            return choice == expected;
        }
        auto *row = tree->currentItem();
        if (!row)
            return false;
        tree->scrollToItem(row);
        const auto pos = tree->visualItemRect(row).center();
        if (tree->itemAt(pos) != row)
            return false;
        QTimer::singleShot(20, &cancel, [&] {
            auto *menu = qobject_cast<QMenu *>(qApp->activePopupWidget());
            if (!menu)
                return;
            auto *item = menu->findChild<QAction *>(action);
            if (item && item->isEnabled() && (!change || change())) {
                clicked = true;
                item->trigger();
            }
            menu->close();
        });
        QContextMenuEvent event(QContextMenuEvent::Mouse, pos, tree->viewport()->mapToGlobal(pos));
        qApp->sendEvent(tree->viewport(), &event);
        return clicked && choice == expected;
    };
    for (int sub : {1, 0}) {
        prefs.setValue(prefix + "sub", !sub);
        tree->setCurrentItem(camera()->child(sub));
        search->setText(sub ? p.name : p.ip);
        store.devicesChanged();
        CHECK(tree->currentItem() == camera()->child(sub));
        CHECK(execute({}, sub) && execute("treeAccess", sub));
        search->clear();
        tree->setCurrentItem(camera());
        CHECK(execute({}, !sub) && execute("treeAccess", !sub));
        CHECK(Access::from(store, p).sub == !sub && !Access::from(store, p).video);
    }
    qInfo() << "PASS Windows quick and context access preserve stream choice and disabled auto-preview";

    Store writer(path);
    CHECK(writer.error.isEmpty());
    const auto original = session->text();
    for (const QString key : {"treeMain", "treeSub", "treeAccess", "treeConfig", "treeTofu", "treeOnvif"}) {
        CHECK(camera() && camera()->childCount() == 2);
        tree->setCurrentItem(camera()->child(1));
        // The monitor's rolling log can already be at its row limit.
        const QPersistentModelIndex previous(messages->model()->index(0, 1));
        CHECK(execute(key, -1, [&] {
            if (key == "treeOnvif")
                return store.remove(p.id);
            auto copy = p;
            if (key == "treeConfig" || key == "treeSub") {
                copy.enabled = false;
                return store.save(copy);
            }
            // This session cannot notify the visible tree of the changed profile.
            copy.note = "edited elsewhere";
            return writer.save(copy);
        }));
        CHECK(previous.row() != 0 && messages->item(0, 1) &&
              messages->item(0, 1)->text() == "设备档案已改变，请重新选择。" &&
              session->text() == original && tree->isVisible());
        if (key != "treeOnvif")
            CHECK(store.save(p));
    }
    CHECK(!camera());
    qInfo() << "PASS Windows six stale device menu actions rejected after edit, disable or removal";
    return 0;
}
#endif

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Admin");
    QTemporaryDir temp;
    CHECK(temp.isValid() && argc == 2);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QStandardPaths::setTestModeEnabled(true);
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    QDir out(app.arguments().at(1));
    CHECK(out.mkpath("."));
    OpenFolderProbe reports;
    QDesktopServices::setUrlHandler("file", &reports, "capture");
    const auto resetFiles = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
    CHECK(monitorKeyChecks(out));
#ifdef Q_OS_WIN
    CHECK(checkWindowsJournalViews(temp.path()));
    CHECK(checkProfileTree(temp.filePath("tree.sqlite")) == 0);
#endif
    {
        // These two suites exercise raw rows. Device-day deletion has its
        // own date picker, confirmation, and transaction checks below.
        QSettings prefs;
        const auto key = QStringLiteral("desktop/dashboard");
        const auto old = prefs.value(key);
        const auto restore = qScopeGuard([&] {
            if (old.isValid())
                prefs.setValue(key, old);
            else
                prefs.remove(key);
        });
        prefs.setValue(key, false);
        CHECK(checkStatisticsActions(temp.path()));
        CHECK(checkJournalChannels(temp.path(), out));
    }
    CHECK(checkDeviceDays(temp.path(), out));
    CHECK(checkLocalReports(temp.path(), out, reports.reports));
    Store store(temp.filePath("profiles.sqlite"));
    CHECK(store.error.isEmpty());
    Workbench w(store, 0, true);
    w.show();
    w.resize(1024, 640);
    app.processEvents();
    auto button = [&](QString key) { return w.findChild<QAbstractButton *>(key); };
    auto line = [&](QString key) { return w.findChild<QLineEdit *>(key); };
    auto combo = [&](QString key) { return w.findChild<QComboBox *>(key); };
    auto click = [&](QString key) {
        auto *b = button(key);
        if (!b || !b->isEnabled() || !b->isVisible()) {
            qWarning() << "Unavailable" << key;
            return false;
        }
        qInfo() << "Click" << key;
        b->click();
        app.processEvents();
        return true;
    };
    auto open = [&](QString label) { return click("goto" + label); };
    auto modal = [&](QString key, const std::function<bool(QDialog *)> &operation) {
        bool ok = false;
        QObject context;
        QTimer::singleShot(50, &context, [&] {
            auto *dlg = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!dlg)
                return;
            ok = operation(dlg);
            if (dlg->isVisible())
                dlg->reject();
        });
        return click(key) && ok;
    };
    auto answer = [&](QString key, QMessageBox::StandardButton choice) {
        return modal(key, [choice](QDialog *dialog) {
            auto *box = qobject_cast<QMessageBox *>(dialog);
            if (!box || !box->button(choice))
                return false;
            box->button(choice)->click();
            return true;
        });
    };
    auto file = [&](QString key, QString path, const std::function<void()> &beforeAccept = {}) {
        const bool table = key == "fleetExcel" || key == "fleetPdf" || key == "operatorExcel";
        const auto before = reports.reports.size();
        const bool accept = table && path.endsWith(".xls");
        bool confirmed = false;
        QObject pending;
        const bool saved = modal(key, [&](QDialog *dialog) {
            auto *box = qobject_cast<QFileDialog *>(dialog);
            if (!box)
                return false;
            if (path.isEmpty())
                return true;
            if (table && path.endsWith(".xlsx"))
                box->selectNameFilter("Excel (*.xlsx)");
            box->setDirectory(QFileInfo(path).absolutePath());
            box->selectFile(path);
            if (auto *field = box->findChild<QLineEdit *>("fileNameEdit"))
                field->setText(QFileInfo(path).fileName());
            if (box->selectedFiles().value(0) != path) {
                qWarning() << "Unexpected destination" << box->selectedFiles() << path;
                return false;
            }
            if (beforeAccept)
                beforeAccept();
            QMetaObject::invokeMethod(box, "accept", Qt::DirectConnection);
            if (key == "journalPdf" || key == "journalXlsx")
                QTimer::singleShot(10, &app, cancelLogFileOpen);
            if (table)
                QTimer::singleShot(10, &pending, [&] {
                    auto *prompt = qobject_cast<QMessageBox *>(app.activeModalWidget());
                    if (!prompt)
                        return;
                    confirmed = prompt->objectName() == "tableOpenResult" &&
                                prompt->defaultButton() == prompt->button(QMessageBox::Cancel) &&
                                prompt->button(QMessageBox::Ok)->objectName() == "tableOpenFile" &&
                                prompt->button(QMessageBox::Cancel)->objectName() == "tableKeepClosed";
                    if (confirmed && path.endsWith("ipc.xls"))
                        confirmed = prompt->grab().save(out.filePath("table-open.png"));
                    if (confirmed)
                        prompt->button(accept ? QMessageBox::Ok : QMessageBox::Cancel)->click();
                    else
                        prompt->reject();
                });
            return box->result() == QDialog::Accepted;
        });
        return saved && (!table || path.isEmpty() ||
                         (confirmed && reports.reports.size() == before + int(accept) &&
                          (!accept || reports.path.toLocalFile() == path)));
    };
    auto outputs = [&](const QString &note) {
        QSqlQuery q(store.db);
        q.prepare("SELECT count(*) FROM diary WHERE module='用户操作' AND note=?");
        q.addBindValue(note);
        return q.exec() && q.next() ? q.value(0).toInt() : -1;
    };
    auto readSheet = [&](const QString &name, const QList<int> &expected) {
        QFile source(temp.filePath(name));
        QSaveFile target(out.filePath(name));
        if (!source.open(QIODevice::ReadOnly) || !target.open(QIODevice::WriteOnly))
            return QStringList();
        const auto bytes = source.readAll();
        QXmlStreamReader xml(bytes);
        QList<int> widths;
        QStringList cells;
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            if (xml.name() == QStringLiteral("Column"))
                widths << xml.attributes().value("ss:Width").toInt();
            if (xml.name() == QStringLiteral("Data"))
                cells << xml.readElementText();
        }
        if (xml.hasError() || widths != expected || bytes.contains("ss:Formula") ||
            bytes.contains("rtsp://") || bytes.contains("salt") || bytes.contains("verifier") ||
            target.write(bytes) != bytes.size() || !target.commit())
            return QStringList();
        return cells;
    };
    auto shot = [&](QString tag) {
        app.processEvents();
        return w.grab().save(out.filePath(tag + ".png"));
    };
    CHECK(open("系统设置") && shot("basic"));
    CHECK(click("desktop/showClock") && !QSettings().value("desktop/showClock").toBool());
    CHECK(click("desktop/showClock"));
    CHECK(click("desktop/full") && QSettings().value("desktop/full").toBool());
    CHECK(click("desktop/full"));
    CHECK(click("desktop/videoAlarmMovie") && button("videoAlarmMovie")->isChecked());
    CHECK(click("desktop/videoAlarmPhoto") && button("videoAlarmPhoto")->isChecked());
    auto *duration = w.findChild<QSpinBox *>("alarmDuration");
    duration->setValue(24);
    CHECK(w.findChild<QSpinBox *>("videoAlarmSeconds")->value() == 24);
    combo("basicSplit")->setCurrentIndex(combo("basicSplit")->findData(6));
    CHECK(combo("videoSplit")->currentData() == 6);
    CHECK(modal("shortcutSettings", [&](QDialog *box) {
        auto *tabs = box->findChild<QTabWidget *>("shortcutPages");
        auto *up = box->findChild<QKeySequenceEdit *>("monitorKey_top");
        auto *arm = box->findChild<QCheckBox *>("monitorKeysArmed");
        auto *save = box->findChild<QPushButton *>("keysSave");
        if (!up || !arm || arm->isChecked() || !up->isVisible() || !tabs || !save ||
            !box->grab().save(out.filePath("monitor-shortcuts.png")))
            return false;
        QKeyEvent erase(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        QApplication::sendEvent(up, &erase);
        if (!up->keySequence().isEmpty())
            return false;
        up->setKeySequence(QKeySequence("S"));
        save->click();
        if (!box->isVisible() || box->findChild<QLabel *>("shortcutWarning")->text().isEmpty())
            return false;
        up->setKeySequence(QKeySequence("Ctrl+H"));
        save->click();
        if (!box->isVisible())
            return false;
        arm->click();
        auto *edit = box->findChild<QKeySequenceEdit *>("pageShortcut0");
        if (!edit)
            return false;
        box->findChild<QPushButton *>("keysDefault")->click();
        if (arm->isChecked() || up->keySequence() != QKeySequence("W"))
            return false;
        up->setKeySequence(QKeySequence("H"));
        tabs->setCurrentIndex(1);
        edit->setKeySequence(QKeySequence("F1"));
        save->click();
        if (!box->isVisible() || tabs->currentIndex() != 0)
            return false;
        tabs->setCurrentIndex(1);
        edit->setKeySequence(QKeySequence("F8"));
        box->findChild<QPushButton *>("keysSave")->click();
        return !box->isVisible();
    }));
    CHECK(QSettings().value("desktop/key0").toString() == "F8");
    CHECK(modal("shortcutSettings", [](QDialog *box) {
        auto *up = box->findChild<QKeySequenceEdit *>("monitorKey_top");
        if (up->keySequence() != QKeySequence("H"))
            return false;
        up->setKeySequence(QKeySequence("W"));
        box->findChild<QTabWidget *>("shortcutPages")->setCurrentIndex(1);
        box->findChild<QKeySequenceEdit *>("pageShortcut0")->setKeySequence(QKeySequence("F9"));
        box->findChild<QPushButton *>("keysCancel")->click();
        return !box->isVisible();
    }));
    CHECK(QSettings().value("desktop/key0").toString() == "F8");
    CHECK(QSettings().value("desktop/monitorKey/top").toString() == "H");
    OpenFolderProbe probe;
    QDesktopServices::setUrlHandler("file", &probe, "capture");
    const bool opened = click("openDatabaseFolder");
    QDesktopServices::setUrlHandler("file", &reports, "capture");
    CHECK(opened && probe.path.toLocalFile() == temp.path());
    CHECK(answer("appRestart", QMessageBox::No));
    CHECK(click("homeRead"));
    w.findChild<QDoubleSpinBox *>("homeLongitude")->setValue(119.618);
    w.findChild<QDoubleSpinBox *>("homeLatitude")->setValue(28.64);
    CHECK(click("homeSave") && QSettings().value("map/homeLongitude").toDouble() == 119.618);
    auto *levels = combo("cboxMapZoom");
    CHECK(levels && levels->count() == 15 &&
          QSettings().value("map/homeZoom").toInt() == qMax(2, w.findChild<QSpinBox *>("mapZoom")->value()));
    for (int level = 6; level <= 20; ++level) {
        CHECK(levels->itemData(level - 6).toInt() == level);
        levels->setCurrentIndex(level - 6);
        CHECK(click("homeSave") && QSettings().value("map/homeZoom").toInt() == level);
        if (level == 17) {
            for (auto *area : w.findChildren<QScrollArea *>())
                if (area->isAncestorOf(levels))
                    area->ensureWidgetVisible(levels, 30, 100);
            CHECK(shot("home-zoom"));
        }
    }
    qInfo() << "PASS original MapZoom levels 6 through 20, preserve overview on read";
    CHECK(click("homeReset") && !QSettings().contains("map/homeLongitude") &&
          !QSettings().contains("map/homeZoom"));
    for (auto name : QStringList{"photo", "video", "alarmPhoto", "alarmVideo"}) {
        CHECK(file(name + "Browse", {}));
        CHECK(click(name + "Reset"));
    }
    auto *useChannel = w.findChild<QCheckBox *>("useChannelModel");
    CHECK(useChannel && useChannel->isChecked());
    useChannel->click();
    CHECK(!QSettings().value("localModel/useChannel").toBool());
    useChannel->click();
    CHECK(QSettings().value("localModel/useChannel").toBool());
    int channel = 0;
    for (auto key : QStringList{"localModel/channel1", "localModel/channel2"}) {
        ++channel;
        QFile sample(temp.filePath(channel == 1 ? "choice.onnx" : "choice.pt"));
        CHECK(sample.open(QIODevice::WriteOnly));
        sample.close();
        CHECK(file(key + "Pick", sample.fileName()) && line(key)->text() == sample.fileName());
        CHECK(click(key + "Open"));
        CHECK(line("aiModel")->isVisible() && line("aiModel")->text() == sample.fileName() &&
              combo("aiSource")->currentIndex() == 2 + channel &&
              combo("aiBackend")->currentData().toString() == (channel == 1 ? "onnx" : "ultralytics"));
        CHECK(open("基本设置"));
        CHECK(file(key + "Pick", {}));
        CHECK(click(key + "Clear") && !button(key + "Open")->isEnabled());
        QFile engine(temp.filePath(QString("ch%1.engine").arg(channel)));
        CHECK(engine.open(QIODevice::WriteOnly));
        engine.close();
        CHECK(file(key + "Pick", engine.fileName()) && click(key + "Open"));
        CHECK(line("aiModel")->text() == engine.fileName() &&
              combo("aiSource")->currentIndex() == 2 + channel &&
              combo("aiBackend")->currentData() == "tensorrt" &&
              combo("aiDevice")->currentData() == "cuda:0" && !combo("aiDevice")->isEnabled());
#ifdef Q_OS_MACOS
        CHECK(click("aiStart") && w.findChild<QLabel *>("aiStatus")->text().contains("NVIDIA CUDA"));
#endif
        CHECK(open("基本设置"));
        CHECK(file(key + "Pick", {}) && line(key)->text() == engine.fileName());
    }
    for (auto *area : w.findChildren<QScrollArea *>())
        if (area->isAncestorOf(useChannel))
            area->ensureWidgetVisible(useChannel, 30, 170);
    CHECK(shot("model-paths"));
    for (auto key : QStringList{"localModel/channel1", "localModel/channel2"})
        CHECK(click(key + "Clear") && line(key)->text().isEmpty());
    qInfo() << "PASS two original engine path pickers, cancellation and explicit CUDA routing";
    CHECK(open("其他设置") && click("serialRefresh"));
    combo("serialPortA")->setEditText("COM14");
    combo("serialPortB")->setEditText("COM14");
    CHECK(click("serialSave"));
    CHECK(!QSettings().contains("serial/portA"));
#ifdef Q_OS_WIN
    combo("serialPortA")->setEditText(" com14 ");
    CHECK(click("serialSave") && !QSettings().contains("serial/portA"));
    combo("serialPortB")->setEditText("/dev/ttyS0");
    CHECK(click("serialSave") && !QSettings().contains("serial/portA"));
#endif
    combo("serialPortB")->setEditText("COM15");
    CHECK(click("serialSave"));
    combo("serialPortA")->setEditText("COM25");
    CHECK(click("serialUndo") && combo("serialPortA")->currentText() == "COM14" && shot("serial"));
    CHECK(open("摄像机管理"));
    CHECK(checkFleetStore(store));
    CHECK(checkFleetCsv(w, store, out));
    int seq = 0;
    for (auto title : QStringList{"录像机管理", "摄像机管理", "广域光电搜索器"}) {
        CHECK(open(title));
        CHECK(click("fleetNew") && click("fleetLocated") && button("fleetLocated")->isChecked());
        CHECK(click("fleetLocated") && !button("fleetLocated")->isChecked());
        const QString type = QStringList{"NVR", "IPC", "GSS"}[seq++];
        CHECK(combo("fleetKind")->currentText() == type);
        auto *recorder = combo("fleetRecorder");
        CHECK(recorder && recorder->isEnabled() == (type == "IPC") &&
              recorder->currentData().toString().isEmpty());
        if (type == "IPC") {
            CHECK(recorder->count() == 2 && recorder->findData("本机NVR") == 1);
            recorder->setCurrentIndex(1);
        }
        line("fleetName")->setText("本机" + type);
        line("fleetIp")->setText("127.0.0." + QString::number(seq));
        CHECK(click("fleetSave") && store.profiles().size() == seq);
        if (type == "IPC") {
            recorder->setCurrentIndex(0);
            CHECK(click("fleetUndo") && recorder->currentData() == "本机NVR");
            Profile saved;
            for (const auto &device : store.profiles())
                if (device.name == "本机IPC")
                    saved = device;
            CHECK(saved.id && saved.recorderName == "本机NVR");
            QByteArray csv;
            QJsonArray restored;
            CHECK(FleetCsv::encode({saved}, "IPC", csv).isEmpty() &&
                  csv.contains(QString("本机IPC,本机NVR,").toUtf8()));
            CHECK(FleetCsv::decode(csv, "IPC", restored).isEmpty() && restored.size() == 1 &&
                  Profile::fromJson(restored.first().toObject()).recorderName == saved.recorderName);
            Profile nvr;
            for (const auto &device : store.profiles())
                if (device.kind == "NVR")
                    nvr = device;
            CHECK(nvr.id);
            nvr.name = "改名后的NVR";
            CHECK(store.save(nvr));
            CHECK(recorder->currentData() == "本机NVR" && recorder->currentText().contains("未匹配") &&
                  recorder->findData(nvr.name) > 0 && shot("recorder-missing"));
            recorder->setCurrentIndex(recorder->findData(nvr.name));
            nvr.name = "本机NVR";
            CHECK(store.save(nvr));
            CHECK(recorder->currentData() == "改名后的NVR" && recorder->currentText().contains("未匹配"));
            CHECK(click("fleetUndo") && recorder->currentData() == "本机NVR" &&
                  recorder->currentText() == "本机NVR");
            CHECK(shot("recorder-chosen"));
            qInfo() << "PASS NVR rename and dirty edit do not reassign IPC recorder, undo resolves the "
                       "original name";
            saved.kind = "NVR";
            CHECK(!saved.validate().isEmpty());
            qInfo() << "PASS IPC explicit recorder name, undo, typed profile, JSON and original CSV column 3";
        }
        line("fleetName")->setText("不得保存");
        CHECK(click("fleetUndo"));
        CHECK(line("fleetName")->text() == "本机" + type && shot(type));
        CHECK(modal("fleetBatch", [](QDialog *d) { return d->objectName() == "discoveryDialog"; }));
        CHECK(modal("fleetDiscover", [](QDialog *d) { return d->objectName() == "discoveryDialog"; }));
        const QString name = type.toLower() + ".xls";
        CHECK(file("fleetExcel", temp.filePath(name)));
        if (type == "GSS") {
            const auto cells = readSheet(name, {50, 120, 180, 120, 60});
            const QStringList titles{"广域光电搜索器信息", "编号", "名称", "产品代号", "IP地址", "启用"};
            CHECK(cells.size() == 11 && cells.mid(0, 6) == titles && cells.at(7) == "本机GSS" &&
                  cells.at(9) == "127.0.0.3" && cells.at(10) == "启用" &&
                  outputs("导出广域光电搜索器信息") == 1);
            continue;
        }
        const bool nvr = type == "NVR";
        const auto cells = readSheet(name, nvr ? QList<int>{50, 150, 120, 150, 60, 100}
                                               : QList<int>{50, 120, 120, 150, 60, 150});
        const auto titles =
            nvr ? QStringList{"录像机信息", "编号", "设备名称", "设备类型", "设备地址", "启用", "备注"}
                : QStringList{"摄像机信息", "编号", "名称", "录像机", "厂家", "启用", "产品代号"};
        CHECK(cells.size() == 13 && cells.mid(0, 7) == titles && cells.at(8) == "本机" + type &&
              cells.at(11) == "启用" && (nvr ? cells.at(10) == "127.0.0.1" : cells.at(9) == "本机NVR"));
        CHECK(outputs("导出" + titles.first()) == 1);
    }
    CHECK(click("fleetEnabled") && click("fleetSave"));
    CHECK(w.findChild<QTreeWidget *>("deviceTree")
              ->findItems("GSS", Qt::MatchContains | Qt::MatchRecursive)
              .isEmpty());
    auto records = store.profiles();
    auto broken = records;
    broken.last().name = "stale";
    CHECK(!store.removeBatch(broken) && store.profiles().size() == 3);
    auto preview = [&](QString key) {
        return modal(key, [&](QDialog *d) {
            return d->objectName() == "tablePreview" && d->grab().save(out.filePath(key + ".png"));
        });
    };
    CHECK(preview("fleetPrint") && outputs("打印广域光电搜索器信息") == 1);
    CHECK(file("fleetExcel", {}) && outputs("导出广域光电搜索器信息") == 1);
    const int initialRights = store.permissions;
    store.permissions = 1;
    CHECK(click("fleetExcel") && outputs("导出广域光电搜索器信息") == 1);
    CHECK(click("fleetImport") && click("fleetExport") && click("fleetClear") &&
          store.profiles().size() == 3);
    store.permissions = initialRights;
    auto saved = temp.filePath("fleet.json");
    CHECK(file("fleetExport", saved));
    QFile data(saved);
    CHECK(data.open(QIODevice::ReadOnly) && QJsonDocument::fromJson(data.readAll()).array().size() == 1);
    data.close();
    CHECK(file("fleetExcel", temp.filePath("devices.xlsx")));
    CHECK(file("fleetPdf", temp.filePath("devices.pdf")) && outputs("导出广域光电搜索器信息") == 3);
    for (auto name : QStringList{"devices.xlsx", "devices.pdf"}) {
        CHECK(QFileInfo(temp.filePath(name)).size() > 1000);
        QFile src(temp.filePath(name));
        QSaveFile dst(out.filePath(name));
        CHECK(src.open(QIODevice::ReadOnly) && dst.open(QIODevice::WriteOnly) &&
              dst.write(src.readAll()) == src.size() && dst.commit());
    }
    CHECK(answer("fleetClear", QMessageBox::No) && store.profiles().size() == 3);
    CHECK(answer("fleetClear", QMessageBox::Yes) && store.profiles().size() == 2);
    CHECK(file("fleetImport", saved) && store.profiles().size() == 3);
    CHECK(combo("fleetFilter")->currentData() == "GSS");
    auto *fleet = w.findChild<Fleet *>();
    auto *tree = fleet->findChild<QTreeWidget *>("fleetTree");
    auto *keyword = line("fleetSearch");
    const auto baseline = store.profiles();
    const QString tag = "范围测试";
    for (const QString &type : QStringList{"GSS", "NVR", "IPC"}) {
        // Stay on the import page until both export and clear have been exercised.
        if (type != "GSS")
            CHECK(open(type == "IPC" ? "摄像机管理" : "录像机管理"));
        keyword->setText(tag);
        const QString other = type == "IPC" ? "NVR" : "IPC";
        QJsonArray mixed;
        for (const QString &kind : {type, other}) {
            Profile p;
            p.name = tag + kind;
            p.kind = kind;
            p.ip = "127.0.0." + QString::number(51 + mixed.size());
            mixed.append(p.toJson());
        }
        QFile input(temp.filePath("mixed.json"));
        CHECK(input.open(QIODevice::WriteOnly) && input.write(QJsonDocument(mixed).toJson()) > 0);
        input.close();
        CHECK(file("fleetImport", input.fileName(), [&] { keyword->clear(); }) &&
              store.profiles().size() == 3);
        keyword->setText(tag);
        CHECK(file("fleetImport", input.fileName()) && store.profiles().size() == 5);
        CHECK(combo("fleetFilter")->currentData() == type && keyword->text() == tag &&
              fleet->findChild<QWidget *>("fleetSearchPane")->property("deviceKind") == type);
        CHECK(tree->topLevelItemCount() == 1 && tree->topLevelItem(0)->childCount() == 1 &&
              tree->topLevelItem(0)->child(0)->text(0) == tag + type && shot("scope-" + type));
        const auto stale = temp.filePath("stale.json");
        CHECK(file("fleetExport", stale, [&] { keyword->clear(); }) && !QFileInfo::exists(stale));
        keyword->setText(tag);
        QFile filtered(temp.filePath(type + "-filtered.json"));
        CHECK(file("fleetExport", filtered.fileName()) && filtered.open(QIODevice::ReadOnly));
        const auto rows = QJsonDocument::fromJson(filtered.readAll()).array();
        CHECK(rows.size() == 1 && rows.first().toObject() == mixed.first().toObject());
        const auto sheet = type + "-filtered.xls";
        const QList<int> widths = type == "GSS"   ? QList<int>{50, 120, 180, 120, 60}
                                  : type == "NVR" ? QList<int>{50, 150, 120, 150, 60, 100}
                                                  : QList<int>{50, 120, 120, 150, 60, 150};
        CHECK(file("fleetExcel", temp.filePath(sheet)));
        const auto cells = readSheet(sheet, widths);
        CHECK(cells.size() == 1 + 2 * widths.size() && cells.at(widths.size() + 2) == tag + type);
        CHECK(answer("fleetClear", QMessageBox::No) && store.profiles().size() == 5);
        CHECK(modal("fleetClear", [&](QDialog *d) {
            auto *box = qobject_cast<QMessageBox *>(d);
            if (!box || box->defaultButton() != box->button(QMessageBox::No) ||
                !box->text().contains("1 条") || !box->text().contains(combo("fleetFilter")->currentText()))
                return false;
            keyword->clear();
            box->button(QMessageBox::Yes)->click();
            return true;
        }));
        CHECK(store.profiles().size() == 5);
        keyword->setText(tag);
        CHECK(answer("fleetClear", QMessageBox::Yes) && tree->topLevelItemCount() == 0);
        const auto remaining = store.profiles();
        CHECK(remaining.size() == 4);
        for (const auto &p : baseline)
            CHECK(std::any_of(remaining.cbegin(), remaining.cend(),
                              [&](const Profile &r) { return r.id == p.id && r.toJson() == p.toJson(); }));
        for (const auto &p : remaining)
            if (p.name == tag + other)
                CHECK(p.toJson() == mixed.last().toObject() && store.remove(p.id));
        CHECK(store.profiles().size() == 3);
        keyword->clear();
        qInfo() << "PASS mixed JSON import, scoped JSON/XLS, stale dialogs and confirmed clear" << type;
    }
    CHECK(open("摄像机管理"));
    auto nodes = tree->findItems("本机IPC", Qt::MatchExactly | Qt::MatchRecursive);
    CHECK(nodes.size() == 1);
    tree->setCurrentItem(nodes.first());
    CHECK(answer("fleetRemove", QMessageBox::No) && store.profiles().size() == 3);
    CHECK(answer("fleetRemove", QMessageBox::Yes) && store.profiles().size() == 2);
    Profile ipc;
    ipc.ip = "127.0.0.1";
    ipc.kind = "IPC";
    ipc.name = "临时终端";
    CHECK(!ipc.toJson().contains("scanReversed"));
    ipc.scanDirection = 1;
    auto badProfile = ipc.toJson();
    badProfile["scanReversed"] = 1;
    CHECK(!store.importProfiles({badProfile}));
    CHECK(Profile::fromJson(ipc.toJson()).scanDirection == 1);
    ipc.located = true;
    ipc.lon = 119.5;
    ipc.lat = 29.0;
    CHECK(store.save(ipc));
    nodes = tree->findItems(ipc.name, Qt::MatchExactly | Qt::MatchRecursive);
    CHECK(nodes.size() == 1);
    tree->setCurrentItem(nodes.first());
    auto *direction = fleet->findChild<QComboBox *>("fleetScanDirection");
    CHECK(direction && direction->currentData().toInt() == 1);
    direction->setCurrentIndex(direction->findData(0));
    CHECK(click("fleetSave"));
    nodes = tree->findItems(ipc.name, Qt::MatchExactly | Qt::MatchRecursive);
    CHECK(nodes.size() == 1);
    tree->setCurrentItem(nodes.first());
    CHECK(direction->currentData().toInt() == 0);
    const auto authKey =
        "access/profile-" + QString::number(nodes.first()->data(0, Qt::UserRole).toInt()) + "/auth";
    QSettings().setValue(authKey, true);
    int routed = -1;
    auto receiver = QObject::connect(fleet, &Fleet::selected, &w, [&](const Profile &p, int code) {
        routed = p.name == ipc.name && p.ip == ipc.ip && p.located && p.lon == ipc.lon && p.lat == ipc.lat
                     ? code
                     : -1;
    });
    for (int code : {0, 1, 4, 5, 2, 3}) {
        if (!fleet->isVisible())
            CHECK(open("系统设置") && open("摄像机管理"));
        if (code == 2 || code == 3) {
            CHECK(modal("fleetAction" + QString::number(code), [code](QDialog *box) {
                auto *stream = box->findChild<QComboBox *>("accessStream");
                return stream && stream->currentIndex() == code - 2 &&
                       box->findChild<QCheckBox *>("accessVideo")->isChecked();
            }));
        } else {
            CHECK(click("fleetAction" + QString::number(code)));
        }
        CHECK(routed == code);
        if (code == 4) {
            CHECK(button("goto电子地图")->isChecked());
            auto *zoom = w.findChild<QSpinBox *>("mapZoom");
            CHECK(click("mapOverview") && zoom->value() == 3);
            CHECK(click("mapPlus") && zoom->value() == 4);
            CHECK(click("mapMinus") && zoom->value() == 3);
        }
    }
    QObject::disconnect(receiver);
    if (!fleet->isVisible())
        CHECK(open("系统设置"));
    CHECK(click("returnHome") && button("goto视频监控")->isChecked());
    CHECK(click("showAlerts") && w.findChild<QTableWidget *>("monitorAlarms")->isVisible());
    CHECK(click("showMessages") && w.findChild<QTableWidget *>("monitorMessages")->isVisible());
    auto *list = w.findChild<QTreeWidget *>("deviceTree");
    auto *menu = w.findChild<QToolButton *>("deviceMenu");
    // Exercise both the device menu and the context menu with temporary credentials disabled.
    auto choose = [&](QString key, bool context = false, int expectedStream = -1) {
        if (!menu->isVisible() && !open("视频监控"))
            return false;
        QObject lifetime;
        bool activated = false;
        QEventLoop menuWait;
        bool accepted = expectedStream < 0;
        QTimer::singleShot(35, &lifetime, [&] {
            auto *popup = qobject_cast<QMenu *>(app.activePopupWidget());
            if (!popup)
                return;
            for (auto *a : popup->actions()) {
                if (a->objectName() != key || !a->isVisible() || !a->isEnabled())
                    continue;
                auto pos = popup->actionGeometry(a).center();
                if (!popup->rect().contains(pos) || popup->actionAt(pos) != a)
                    break;
                QObject::connect(a, &QAction::triggered, &lifetime, [&] { activated = true; });
                if (expectedStream >= 0)
                    QTimer::singleShot(35, &lifetime, [&] {
                        auto *d = qobject_cast<QDialog *>(app.activeModalWidget());
                        if (!d)
                            return;
                        auto *box = d->findChild<QComboBox *>("accessStream");
                        accepted = box && box->currentIndex() == expectedStream;
                        d->reject();
                    });
                for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                    QMouseEvent event(type, pos, popup->mapToGlobal(pos), Qt::LeftButton,
                                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                                      Qt::NoModifier);
                    app.sendEvent(popup, &event);
                }
                break;
            }
            popup->close();
            menuWait.quit();
        });
        qInfo() << "Activate" << key;
        if (!context)
            menu->click();
        else {
            const auto rows = list->findItems(ipc.name, Qt::MatchContains | Qt::MatchRecursive);
            if (rows.size() != 1)
                return false;
            list->setCurrentItem(rows.first());
            list->scrollToItem(rows.first());
            const auto pos = list->visualItemRect(rows.first()).center();
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, list->viewport()->mapToGlobal(pos));
            app.sendEvent(list->viewport(), &event);
        }
        app.processEvents();
        if (!activated && app.activePopupWidget()) {
            QTimer::singleShot(500, &menuWait, &QEventLoop::quit);
            menuWait.exec();
        }
        qInfo() << key << activated << accepted;
        return activated && accepted;
    };
    CHECK(choose("deviceManageIpc") && button("goto摄像机管理")->isChecked());
    CHECK(choose("deviceManageNvr") && button("goto录像机管理")->isChecked());
    CHECK(choose("deviceManageGss") && button("goto广域光电搜索器")->isChecked());
    CHECK(choose("deviceOnvif") && button("gotoONVIF")->isChecked());
    CHECK(choose("deviceAI") && line("aiModel")->isVisible());
    CHECK(choose("deviceStop"));
    QSettings().setValue("access/start", "simulated");
    CHECK(choose("deviceForgetStartup"));
    QSettings().remove("access/start");
    CHECK(choose("treeMain", true, 0) && choose("treeSub", true, 1) && choose("treeAccess", true, 0));
    CHECK(choose("treeConfig", true) && button("goto设备参数")->isChecked());
    CHECK(choose("treeTofu", true) && button("goto48M 管理")->isChecked());
    CHECK(choose("treeOnvif", true) && button("gotoONVIF")->isChecked());
    QSettings().remove(authKey);
    if (!fleet->isVisible())
        CHECK(open("系统设置"));
    CHECK(open("用户管理") && click("operatorAdd"));
    auto *users = w.findChild<QTableWidget *>("operators");
    auto fillUser = [&](QString name, QString pass) {
        line("operatorName")->setText(name);
        line("operatorPassword")->setText(pass);
        line("operatorRepeat")->setText(pass);
    };
    const auto secret = QUuid::createUuid().toString();
    fillUser("维护员", "bad");
    CHECK(click("operatorSave") && !users->rowCount());
    fillUser("维护员", secret);
    CHECK(click("operatorSave") && users->rowCount() == 1);
    CHECK(click("operatorAdd"));
    CHECK(!button("right5")->isEnabled());
    CHECK(click("operatorAdmin") && button("right5")->isChecked() && !button("right5")->isEnabled());
    CHECK(click("operatorAdmin") && !button("right5")->isChecked() && !button("right5")->isEnabled());
    for (int i : {2, 3, 4, 6})
        CHECK(click("right" + QString::number(i)) && !button("right" + QString::number(i))->isChecked());
    CHECK(click("operatorAdd"));
    fillUser("回放员", secret);
    CHECK(click("right1") && click("right0"));
    CHECK(click("operatorSave") && users->rowCount() == 2 && shot("users"));
    CHECK(preview("operatorPrint") && outputs("打印用户信息") == 1);
    CHECK(file("operatorExcel", temp.filePath("users.xls")));
    const auto cells = readSheet("users.xls", {100, 120, 80, 80, 80, 80, 80, 80, 80, 80, 100});
    const QStringList titles{"用户信息", "用户名称", "用户密码", "用户类型", "系统设置", "删除记录",
                             "调整布局", "视频回放", "电子地图", "日志查询", "用户管理", "备注"};
    CHECK(cells.size() == 34 && cells.mid(0, 12) == titles && cells.at(12) == "维护员" &&
          cells.at(13).isEmpty() && cells.at(23) == "回放员" && cells.at(24).isEmpty() &&
          cells.at(28) == "否" && cells.at(29) == "是" && !cells.join("").contains(secret));
    store.permissions = 16;
    CHECK(click("operatorExcel") && outputs("导出用户信息") == 1);
    store.permissions = initialRights;
    auto json = temp.filePath("people.json");
    CHECK(file("operatorExport", json));
    QFile f(json);
    CHECK(f.open(QIODevice::ReadOnly));
    auto bytes = f.readAll();
    f.close();
    CHECK(!bytes.contains(secret.toUtf8()) && !bytes.contains("verifier") && !bytes.contains("salt"));
    CHECK(file("operatorExcel", temp.filePath("users.xlsx")) &&
          QFileInfo(temp.filePath("users.xlsx")).size() > 1000 && outputs("导出用户信息") == 2);
    qInfo()
        << "PASS device and operator XLS headers, widths, public cells, print/PDF/XLSX, log, open and cancel";
    CHECK(answer("operatorClear", QMessageBox::Yes) && users->rowCount() == 1);
    CHECK(file("operatorImport", json) && users->rowCount() == 2);
    CHECK(!Operators::authenticate(store, "回放员", secret));
    users->setCurrentCell(1, 0);
    users->selectRow(1);
    CHECK(click("operatorUndo"));
    fillUser("回放员", secret);
    CHECK(click("operatorSave") && users->rowCount() == 2);
    users->setCurrentCell(0, 0);
    users->selectRow(0);
    CHECK(!button("operatorDelete")->isEnabled());
    CHECK(click("operatorAdd"));
    fillUser("待删除", secret);
    CHECK(click("operatorSave") && users->rowCount() == 3);
    users->setCurrentCell(2, 0);
    users->selectRow(2);
    CHECK(answer("operatorDelete", QMessageBox::No) && users->rowCount() == 3);
    CHECK(answer("operatorDelete", QMessageBox::Yes) && users->rowCount() == 2);
    auto checkCsv = [&](const QString &prefix) {
        auto path = temp.filePath(prefix + ".csv");
        QFile csv(path);
        if (!click(prefix + "Live") || button(prefix + "Live")->isChecked() || !click(prefix + "Live") ||
            !file(prefix + "Csv", path) || !csv.open(QIODevice::ReadOnly))
            return false;
        const auto bytes = csv.readAll();
        return bytes.startsWith("\xef\xbb\xbfID,") && bytes.count('\n') > 1;
    };
    CHECK(open("目标与告警"));
    for (int i = 0; i < 32; ++i)
        CHECK(store.alarm("127.0.0.1") > 0);
    auto *eventPage = w.findChild<QWidget *>("journalEvents");
    auto *dest = eventPage->findChild<QSpinBox *>("journalDestination");
    eventPage->findChild<QComboBox *>("journalCategory")->setCurrentText("告警");
    CHECK(click("eventQuery") && dest->maximum() == 2);
    CHECK(click("eventNext") && dest->value() == 2 && click("eventPrevious") && dest->value() == 1);
    CHECK(click("eventLast") && dest->value() == 2 && click("eventFirst") && dest->value() == 1);
    dest->setValue(2);
    CHECK(click("eventJump") && checkCsv("event"));
    CHECK(open("日志查询") && preview("journalPrint") && click("journalMore") && checkCsv("journal"));
    for (auto suffix : {QString("pdf"), QString("xlsx")}) {
        auto path = temp.filePath("journal." + suffix);
        CHECK(file(suffix == "pdf" ? "journalPdf" : "journalXlsx", path));
        QFile journal(path);
        CHECK(journal.open(QIODevice::ReadOnly) && journal.size() > 1000 &&
              journal.read(5).startsWith(suffix == "pdf" ? "%PDF" : "PK"));
    }
    w.close();
    // A direct teardown while a control request is still pending used to run
    // DevicePage callbacks after Workbench had already destroyed its state.
    QTcpServer pending, media;
    CHECK(pending.listen(QHostAddress::LocalHost) && media.listen(QHostAddress::LocalHost));
    ipc.name = "退出测试";
    ipc.control = pending.serverPort();
    ipc.main = QString("rtsp://127.0.0.1:%1/live").arg(media.serverPort());
    CHECK(store.save(ipc));
    {
        Workbench interrupted(store, 3, true);
        interrupted.show();
        app.processEvents();
        auto *list = interrupted.findChild<QTreeWidget *>("fleetTree");
        const auto rows = list->findItems(ipc.name, Qt::MatchExactly | Qt::MatchRecursive);
        CHECK(rows.size() == 1);
        list->setCurrentItem(rows.first());
        auto *launch = interrupted.findChild<QAbstractButton *>("fleetAction2");
        CHECK(launch && launch->isVisible() && launch->isEnabled());
        launch->click();
        CHECK(pending.hasPendingConnections() || pending.waitForNewConnection(1500));
    }
    auto *client = pending.nextPendingConnection();
    CHECK(client &&
          (client->state() == QAbstractSocket::UnconnectedState || client->waitForDisconnected(1500)));
    app.processEvents();
    Store again(temp.filePath("profiles.sqlite"));
    CHECK(!Operators::authenticate(again, "回放员", "wrong"));
    QTimer::singleShot(25, &app, [&] {
        auto *d = app.activeModalWidget();
        if (!d)
            return;
        d->findChild<QLineEdit *>("loginName")->setText("回放员");
        d->findChild<QLineEdit *>("loginPassword")->setText(secret);
        d->findChild<QPushButton *>("operatorEnter")->click();
    });
    CHECK(Operators::login(again) && again.permissions == 2);
    CHECK(again.verifyOnExit);
    auto verifyExit = [&](int action) {
        bool observed = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *box = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!box)
                return;
            auto *edit = box->findChild<QLineEdit *>("logoutPassword");
            auto *yes = box->findChild<QPushButton *>("exitConfirm");
            auto *cancel = box->findChild<QPushButton *>("exitCancel");
            if (!edit || !yes || !cancel || edit->echoMode() != QLineEdit::Password)
                return box->reject();
            observed = true;
            if (action == 0)
                return cancel->click();
            if (action == 3) {
                yes->click();
                observed = box->isVisible() && yes->isEnabled() && edit->isEnabled();
                cancel->click();
                return;
            }
            edit->setText(action == 2 ? secret : QUuid::createUuid().toString());
            yes->click();
            if (action == 1) {
                observed =
                    box->isVisible() && edit->text().isEmpty() && !yes->isEnabled() && edit->isEnabled();
                cancel->click();
            } else if (action == 4) {
                observed =
                    box->isVisible() && edit->text().isEmpty() && !yes->isEnabled() && !edit->isEnabled();
                if (!observed)
                    box->reject();
                else
                    QTimer::singleShot(6500, Qt::PreciseTimer, box, [box, &observed] {
                        observed = false; // A watchdog dismissal must never count as auto-close.
                        box->reject();
                    });
            }
        });
        timer.start(25);
        const bool accepted = Operators::confirmExit(again, nullptr);
        return observed && accepted == (action == 2);
    };
    CHECK(verifyExit(0) && verifyExit(1) && verifyExit(3) && verifyExit(1));
    QElapsedTimer delayed;
    delayed.start();
    CHECK(verifyExit(4) && delayed.elapsed() >= 4400 && delayed.elapsed() < 6500 && verifyExit(2));
    qInfo() << "PASS exit confirmation, empty input, three failures across cancel, timed dismissal and retry";
    QString memoryUser, memoryValue, identifier;
    int writes = 0, reads = 0, removes = 0;
    auto simulated = [&](vault::Action action, const QString &id, QString &user, QString &value) {
        if (action == vault::Action::Store) {
            ++writes;
            identifier = id;
            memoryUser = user;
            memoryValue = value;
            return true;
        }
        if (id != identifier)
            return false;
        if (action == vault::Action::Remove) {
            ++removes;
            memoryValue.clear();
            return true;
        }
        ++reads;
        user = memoryUser;
        value = memoryValue;
        return !value.isEmpty();
    };
    auto signIn = [&](int step) {
        QTimer timer;
        timer.setSingleShot(true);
        bool ok = false;
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *box = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!box)
                return;
            auto *list = box->findChild<QComboBox *>("operatorList");
            auto *edit = box->findChild<QLineEdit *>("loginPassword");
            auto *remember = box->findChild<QCheckBox *>("operatorRemember");
            auto *automatic = box->findChild<QCheckBox *>("operatorAutoLogin");
            if (!list || !edit || !remember || !automatic || edit->echoMode() != QLineEdit::Password ||
                !edit->text().isEmpty() || list->findText("回放员") < 0 || list->findText("维护员") < 0)
                return box->reject();
            if (step == 2)
                return box->reject();
            if (step == 3) {
                ok = !remember->isChecked() && !automatic->isChecked();
                return box->findChild<QPushButton *>("operatorCancel")->click();
            }
            list->setCurrentIndex(list->findText("回放员"));
            if (step == 1) {
                edit->setText(secret);
                remember->click();
                automatic->click();
                ok = automatic->isChecked() && remember->isChecked();
            } else {
                list->setCurrentIndex(list->findText("维护员"));
                ok = edit->text().isEmpty() && !remember->isChecked() && !automatic->isChecked();
                list->setCurrentIndex(list->findText("回放员"));
                ok = ok && edit->text().isEmpty() && remember->isChecked();
                remember->click();
            }
            if (!ok)
                return box->reject();
            box->findChild<QPushButton *>("operatorEnter")->click();
        });
        timer.start(30);
        const bool entered = Operators::login(again, simulated);
        return step == 2 ? entered : (ok && entered == (step != 3));
    };
    CHECK(signIn(1) && writes == 1 && memoryValue == secret && memoryUser == "回放员");
    CHECK(signIn(2) && reads == 1 && !again.verifyOnExit && again.permissions == 2);
    memoryValue = QUuid::createUuid().toString();
    CHECK(signIn(3) && reads == 2);
    memoryValue = secret;
    CHECK(signIn(4) && removes == 1 && memoryValue.isEmpty() && again.verifyOnExit);
    for (const auto &field : QSettings().allKeys())
        CHECK(!QSettings().value(field).toString().contains(secret));
    qInfo() << "PASS password confirmation, simulated credential store, account change, auto login, "
               "rejection, cancellation and forgetting";
    Workbench limited(again, 0, true);
    limited.show();
    app.processEvents();
    CHECK(limited.findChild<QToolButton *>("goto视频回放")->isChecked());
    for (auto key :
         QStringList{"goto系统设置", "goto电子地图", "goto视频监控", "goto日志查询", "goto用户管理"})
        CHECK(!limited.findChild<QToolButton *>(key)->isEnabled());
    limited.close();
    CHECK(Operators::authenticate(again, "维护员", secret) && again.permissions == 127);
    qInfo() << "PASS local sign-in, module limits, operator import, filtered exports, atomic deletion, "
               "serial profiles and preferences";
    return 0;
}

#include "admin.moc"
