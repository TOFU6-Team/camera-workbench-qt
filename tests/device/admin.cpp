// Exercise the visible management pages with temporary application data only.
#include "desk/Workbench.h"
#include "desk/Operators.h"
#include "desk/Fleet.h"
#include "desk/TableOutput.h"
#include "desk/ConsoleStyle.h"

#define CHECK(e)                                                                                             \
    do {                                                                                                     \
        if (!(e)) {                                                                                          \
            qCritical() << "Failed at" << __LINE__ << #e;                                                    \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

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
    auto file = [&](QString key, QString path) {
        return modal(key, [&](QDialog *dialog) {
            auto *box = qobject_cast<QFileDialog *>(dialog);
            if (!box)
                return false;
            if (path.isEmpty())
                return true;
            box->setDirectory(QFileInfo(path).absolutePath());
            box->selectFile(path);
            if (auto *field = box->findChild<QLineEdit *>("fileNameEdit"))
                field->setText(QFileInfo(path).fileName());
            if (box->selectedFiles().value(0) != path) {
                qWarning() << "Unexpected destination" << box->selectedFiles() << path;
                return false;
            }
            QMetaObject::invokeMethod(box, "accept", Qt::DirectConnection);
            return box->result() == QDialog::Accepted;
        });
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
    CHECK(modal("shortcutSettings", [](QDialog *box) {
        auto *edit = box->findChild<QKeySequenceEdit *>("pageShortcut0");
        if (!edit)
            return false;
        box->findChild<QPushButton *>("keysDefault")->click();
        edit->setKeySequence(QKeySequence("F8"));
        box->findChild<QPushButton *>("keysSave")->click();
        return !box->isVisible();
    }));
    CHECK(QSettings().value("desktop/key0").toString() == "F8");
    CHECK(answer("appRestart", QMessageBox::No));
    CHECK(click("homeRead"));
    w.findChild<QDoubleSpinBox *>("homeLongitude")->setValue(119.618);
    w.findChild<QDoubleSpinBox *>("homeLatitude")->setValue(28.64);
    CHECK(click("homeSave") && QSettings().value("map/homeLongitude").toDouble() == 119.618);
    CHECK(click("homeReset") && !QSettings().contains("map/homeLongitude"));
    for (auto name : QStringList{"photo", "video", "alarmPhoto", "alarmVideo"}) {
        CHECK(file(name + "Browse", {}));
        CHECK(click(name + "Reset"));
    }
    for (auto key : QStringList{"localModel/channel1", "localModel/channel2"}) {
        CHECK(file(key + "Pick", {}));
        CHECK(click(key + "Clear") && !button(key + "Open")->isEnabled());
    }
    CHECK(open("其他设置") && click("serialRefresh"));
    combo("serialPortA")->setEditText("COM14");
    combo("serialPortB")->setEditText("COM14");
    CHECK(click("serialSave"));
    CHECK(!QSettings().contains("serial/portA"));
    combo("serialPortB")->setEditText("COM15");
    CHECK(click("serialSave"));
    combo("serialPortA")->setEditText("COM25");
    CHECK(click("serialUndo") && combo("serialPortA")->currentText() == "COM14" && shot("serial"));
    int seq = 0;
    for (auto title : QStringList{"录像机管理", "摄像机管理", "广域光电搜索器"}) {
        CHECK(open(title));
        CHECK(click("fleetNew"));
        const QString type = QStringList{"NVR", "IPC", "GSS"}[seq++];
        CHECK(combo("fleetKind")->currentText() == type);
        line("fleetName")->setText("本机" + type);
        line("fleetIp")->setText("127.0.0." + QString::number(seq));
        CHECK(click("fleetSave") && store.profiles().size() == seq);
        line("fleetName")->setText("不得保存");
        CHECK(click("fleetUndo"));
        CHECK(line("fleetName")->text() == "本机" + type && shot(type));
        CHECK(modal("fleetBatch", [](QDialog *d) { return d->objectName() == "discoveryDialog"; }));
        CHECK(modal("fleetDiscover", [](QDialog *d) { return d->objectName() == "discoveryDialog"; }));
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
    CHECK(preview("fleetPrint"));
    auto saved = temp.filePath("fleet.json");
    CHECK(file("fleetExport", saved));
    QFile data(saved);
    CHECK(data.open(QIODevice::ReadOnly) && QJsonDocument::fromJson(data.readAll()).array().size() == 1);
    data.close();
    CHECK(file("fleetExcel", temp.filePath("devices.xlsx")));
    CHECK(file("fleetPdf", temp.filePath("devices.pdf")));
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
    fillUser("回放员", secret);
    CHECK(click("right1") && click("right0"));
    CHECK(click("operatorSave") && users->rowCount() == 2 && shot("users"));
    CHECK(preview("operatorPrint"));
    auto json = temp.filePath("people.json");
    CHECK(file("operatorExport", json));
    QFile f(json);
    CHECK(f.open(QIODevice::ReadOnly));
    auto bytes = f.readAll();
    f.close();
    CHECK(!bytes.contains(secret.toUtf8()) && !bytes.contains("verifier") && !bytes.contains("salt"));
    CHECK(file("operatorExcel", temp.filePath("users.xlsx")) &&
          QFileInfo(temp.filePath("users.xlsx")).size() > 1000);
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
    CHECK(open("日志查询") && preview("journalPrint"));
    w.close();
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
