#include "desk/ConsoleStyle.h"
#include "desk/Fleet.h"
#include "desk/Workbench.h"
#include "video/MediaReview.h"
#include "video/VideoPage.h"

namespace {
#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        if (!(condition)) {                                                                                  \
            qCritical() << "Failed" << __LINE__ << #condition;                                               \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
void settle() {
    QEventLoop loop;
    QTimer::singleShot(28, &loop, &QEventLoop::quit);
    loop.exec();
}
bool click(QWidget &parent, const QString &id) {
    auto *button = parent.findChild<QAbstractButton *>(id);
    CHECK(button && button->isVisible() && button->isEnabled());
    button->click();
    settle();
    return true;
}
bool databaseTest(QDialog &dialog, Store &store, QDir out) {
    auto *type = dialog.findChild<QComboBox *>("databaseType");
    auto *path = dialog.findChild<QLineEdit *>("databasePath");
    auto *status = dialog.findChild<QLabel *>("databaseStatus");
    CHECK(path && type && status && path->isReadOnly());
    CHECK(click(dialog, "databaseTest") && status->text().contains("连接成功"));
    CHECK(dialog.grab().save(out.filePath("database.png")));
    auto answer = [&](const QString &id, bool confirm) {
        bool handled = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &dialog, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                handled = box->defaultButton() == box->button(QMessageBox::No);
                box->button(confirm ? QMessageBox::Yes : QMessageBox::No)->click();
            }
        });
        timer.start(45);
        CHECK(click(dialog, id) && handled);
        return true;
    };
    QSqlQuery q(store.db);
    CHECK(q.exec("DROP INDEX diary_idx"));
    auto present = [&] {
        bool ok = q.exec("SELECT 1 FROM sqlite_master WHERE type='index' AND name='diary_idx'") && q.next();
        q.finish();
        return ok;
    };
    CHECK(!present() && answer("databaseInitialize", false) && !present());
    CHECK(answer("databaseInitialize", true) && present() && store.profiles().size() == 1);
    auto *files = dialog.findChild<QComboBox *>("databaseFileMode");
    CHECK(files && type->currentText() == "Sqlite");
    files->setCurrentIndex(1);
    CHECK(!path->isReadOnly() && path->text().isEmpty());
    const QDir dir(QFileInfo(store.db.databaseName()).dir());
    const QString fresh = dir.filePath("新建.sqlite");
    QTimer::singleShot(70, &dialog, [&] {
        auto *chooser = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!chooser)
            qFatal("Missing database chooser");
        chooser->setDirectory(dir);
        chooser->selectFile(fresh);
        if (auto *edit = chooser->findChild<QLineEdit *>("fileNameEdit"))
            edit->setText(fresh);
        QMetaObject::invokeMethod(chooser, "accept");
        if (chooser->isVisible())
            chooser->reject();
    });
    CHECK(click(dialog, "databaseBrowse") && path->text() == fresh);
    CHECK(click(dialog, "databaseTest") && !QFileInfo::exists(fresh));
    CHECK(answer("databaseInitialize", false) && !QFileInfo::exists(fresh));
    CHECK(answer("databaseInitialize", true) && status->text().contains("连接成功"));
    CHECK(click(dialog, "databaseTest") && status->text().contains("连接成功"));
    const QString copy = dir.filePath("副本's.sqlite");
    path->setText(copy);
    CHECK(answer("databaseBackup", false) && !QFileInfo::exists(copy));
    CHECK(answer("databaseBackup", true));
    CHECK(status->text().contains("备份完成"));
    CHECK(click(dialog, "databaseInitialize") && status->text().contains("不会被覆盖"));
    CHECK(click(dialog, "databaseBackup") && status->text().contains("不会被覆盖"));
    Store blank(fresh), snapshot(copy);
    CHECK(blank.error.isEmpty() && blank.profiles().isEmpty());
    CHECK(snapshot.error.isEmpty() && snapshot.profiles().size() == 1 &&
          snapshot.profiles().first().name == "模拟");
    CHECK(store.profiles().size() == 1);
    return click(dialog, "databaseClose");
}
bool verify(Store &store, QDir out) {
    QSettings().setValue("playback/view", 2);
    {
        Workbench w(store, 10, true);
        w.resize(1240, 790);
        w.show();
        settle();
        const auto button = [&](const QString &key) { return w.findChild<QAbstractButton *>(key); };
        auto *core = w.findChild<QComboBox *>("cboxMapCore");
        auto *atlas = w.findChild<Atlas *>();
        CHECK(core && atlas && core->count() == 3 && core->currentData().toInt() == 8);
        for (int id : {4, 6, 8}) {
            core->setCurrentIndex(core->findData(id));
            settle();
            CHECK(atlas->mapCore() == id && QSettings().value("map/core").toInt() == id);
        }
        atlas->setMapCore(4);
        CHECK(core->currentData().toInt() == 4);
        atlas->setMapCore(8);
        CHECK(core->currentData().toInt() == 8);
        for (bool alarm : {false, true}) {
            const QString key = alarm ? "desktop/alarms" : "desktop/messages";
            auto *count = w.findChild<QComboBox *>(key);
            auto *table = w.findChild<QTableWidget *>(alarm ? "monitorAlarms" : "monitorMessages");
            CHECK(table && count && count->count() == 10 && count->currentData().toInt() == (alarm ? 10 : 0));
            int index = 0;
            for (int n : {0, 1, 3, 5, 10, 15, 20, 25, 30, 50}) {
                count->setCurrentIndex(index++);
                CHECK(count->currentData().toInt() == n && QSettings().value(key, n).toInt() == n);
                if (n > 0)
                    CHECK(table->rowCount() <= n);
            }
            count->setCurrentIndex(alarm ? 4 : 0);
        }
        qInfo() << "PASS map provider settings 4/6/8 and two independent ten-level message limits";
        auto *choice = w.findChild<QComboBox *>("basicSplit");
        auto *layout = w.findChild<QComboBox *>("videoSplit");
        auto *maps = button("mapImage");
        CHECK(layout && choice && maps && maps->isHidden());
#ifdef Q_OS_WIN
        CHECK(!button("desktop/showNvr")->isChecked() && button("playbackNvr")->isHidden());
        CHECK(click(w, "desktop/showNvr") && !button("playbackNvr")->isHidden());
#endif
        CHECK(button("desktop/showImages")->isChecked() && button("desktop/showNvr")->isChecked());
        CHECK(button("desktop/showUsers")->isChecked());
        bool checked = false;
        QTimer::singleShot(60, &w, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                checked = databaseTest(*dialog, store, out);
                if (!checked)
                    dialog->reject();
            }
        });
        CHECK(click(w, "databaseSettings") && checked);
        for (auto key :
             {"desktop/showImages", "desktop/showNvr", "desktop/showUsers", "desktop/showImageMap"})
            CHECK(click(w, key));
        CHECK(button("goto用户管理")->isHidden() && !maps->isHidden());
        CHECK(click(w, "goto电子地图"));
        auto *image = w.findChild<QWidget *>("imageMap");
        auto *geo = w.findChild<QWidget *>("offlineMap");
        CHECK(image && geo && click(w, "mapImage") && image->isVisible() && !geo->isVisible());
        CHECK(click(w, "mapGrid") && geo->isVisible() && !image->isVisible());
        CHECK(click(w, "mapImage") && click(w, "mapOffline") && geo->isVisible());
        CHECK(click(w, "mapImage") && image->isVisible());
        CHECK(w.grab().save(out.filePath("picture-tab.png")));
        const auto images = qEnvironmentVariable("TOFU6_TEST_IMAGE_FOLDER");
        if (!images.isEmpty()) {
            QTimer::singleShot(60, &w, [&] {
                auto *chooser = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                if (!chooser)
                    qFatal("Missing image folder chooser");
                chooser->setDirectory(images);
                QMetaObject::invokeMethod(chooser, "accept");
                if (chooser->isVisible())
                    chooser->reject();
            });
            CHECK(click(w, "imageMapFolder"));
            auto *list = w.findChild<QListWidget *>("imageMapList");
            CHECK(list && list->count() >= 2);
            w.resize(1600, 1100);
            for (int i = 0; i < list->count(); ++i) {
                CHECK(!list->item(i)->icon().isNull());
                list->setCurrentRow(i);
                settle();
                CHECK(w.grab().save(out.filePath(QString("image-%1.png").arg(i + 1))));
            }
            qInfo() << "PASS local floor plans" << list->count();
        }
        CHECK(click(w, "goto视频回放"));
        CHECK(!button("playbackPhotos")->isVisible() && !button("playbackNvr")->isVisible());
        auto *kind = w.findChild<QComboBox *>("playbackKind");
        CHECK(kind && kind->count() == 2 && kind->currentData() == 1 && kind->itemData(1) == 3);
        auto *review = w.findChild<media::Review *>();
        QDir root(QFileInfo(store.db.databaseName()).dir());
        QImage photo(16, 16, QImage::Format_RGB32);
        photo.fill(Qt::blue);
        CHECK(photo.save(root.filePath("ALARM-CH01-demo.png")));
        QFile normal(root.filePath("CH01-demo.mp4"));
        CHECK(normal.open(QIODevice::WriteOnly));
        normal.close();
        QFile blank(root.filePath("ALARM-CH01-demo.mp4"));
        CHECK(blank.open(QIODevice::WriteOnly));
        blank.close();
        review->setFolder(root.path());
        CHECK(click(w, "playbackSearch"));
        auto *table = review->findChild<QTableWidget *>();
        CHECK(table && table->rowCount() == 1 && table->item(0, 0)->text() == "CH01-demo.mp4");
        kind->setCurrentIndex(1);
#ifdef Q_OS_WIN
        CHECK(click(w, "playbackSearch"));
#endif
        CHECK(table->rowCount() == 1 && table->item(0, 0)->text() == "ALARM-CH01-demo.mp4");
        CHECK(click(w, "playbackReset") && kind->currentData() == 1 && table->rowCount() == 1 &&
              table->item(0, 0)->text() == "CH01-demo.mp4");
        auto *ch = review->findChild<QComboBox *>("playbackChannel");
        CHECK(ch && !button("playbackDelete")->isEnabled() && !button("playbackExport")->isEnabled());
        ch->setCurrentIndex(1);
#ifdef Q_OS_WIN
        CHECK(click(w, "playbackSearch"));
#endif
        CHECK(table->rowCount() == 1);
        table->item(0, 0)->setCheckState(Qt::Checked);
        CHECK(w.grab().save(out.filePath("playback-checked.png")));
        auto audit = [&](const QString &prefix) {
            QSqlQuery query(store.db);
            query.prepare("SELECT note FROM diary WHERE module='用户操作' AND channel=1 AND note LIKE ?");
            query.addBindValue(prefix + "%");
            return query.exec() && query.next() && query.value(0).toString().endsWith("1 / 1 个") &&
                   !query.next();
        };
        CHECK(root.mkdir("review-copy"));
        const auto copy = root.filePath("review-copy/CH01-demo.mp4");
        QTimer::singleShot(80, review, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                qFatal("Missing playback export folder dialog");
            dialog->setDirectory(root.filePath("review-copy"));
            QMetaObject::invokeMethod(dialog, "accept");
            if (dialog->isVisible())
                dialog->reject();
        });
        CHECK(click(w, "playbackExport"));
        for (int i = 0; i < 60 && !button("playbackExport")->isEnabled(); ++i)
            settle();
        CHECK(QFileInfo::exists(copy) && audit("下载录像"));
        auto remove = [&](QMessageBox::StandardButton answer) {
            QTimer::singleShot(45, review, [answer] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                if (!box)
                    qFatal("Missing playback deletion confirmation");
                box->button(answer)->click();
            });
            return click(w, "playbackDelete");
        };
        CHECK(remove(QMessageBox::Cancel) && !audit("删除录像") && normal.exists());
        CHECK(remove(QMessageBox::Yes) && audit("删除录像") && !normal.exists() && blank.exists());
        CHECK(table->rowCount() == 0 && QFileInfo::exists(copy));
        qInfo() << "PASS checked recording download and delete logged for channel 1, cancellation excluded";
        CHECK(click(w, "goto系统设置"));
        for (int n : {1, 4, 6, 8, 9, 13}) {
            choice->setCurrentIndex(choice->findData(n));
            CHECK(layout->currentData() == n);
            CHECK(click(w, "desktop/layout" + QString::number(n)));
            CHECK(layout->findData(n) < 0 && layout->currentData() == choice->currentData());
            CHECK(button("videoLayout" + QString::number(n))->isHidden());
        }
        CHECK(layout->count() == 1 && layout->currentData() == 16 &&
              !button("desktop/layout16")->isEnabled());
        CHECK(click(w, "desktop/layout1") && click(w, "desktop/layout16"));
        CHECK(layout->count() == 1 && layout->currentData() == 1 && !button("desktop/layout1")->isEnabled());
        w.close();
    }
    {
        Workbench w(store, 10, true);
        w.show();
        settle();
        auto *layout = w.findChild<QComboBox *>("videoSplit");
        CHECK(layout && layout->count() == 1 && layout->currentData() == 1);
        CHECK(!w.findChild<QToolButton *>("mapImage")->isHidden());
        CHECK(w.findChild<QToolButton *>("goto用户管理")->isHidden());
        CHECK(w.findChild<QComboBox *>("playbackKind")->count() == 2);
        for (int n : {16, 13, 9, 8, 6, 4})
            CHECK(click(w, "desktop/layout" + QString::number(n)));
        for (auto key :
             {"desktop/showImages", "desktop/showNvr", "desktop/showUsers", "desktop/showImageMap"})
            CHECK(click(w, key));
        CHECK(click(w, "goto用户管理"));
        CHECK(click(w, "goto视频回放") && click(w, "playbackPhotos"));
        CHECK(w.findChild<QComboBox *>("playbackKind")->currentData() == 2);
        CHECK(w.findChild<QToolButton *>("playbackNvr")->isVisible());
        w.close();
    }
    store.permissions = 17;
    Workbench restricted(store, 10, true);
    restricted.show();
    settle();
    for (auto id : {"databaseSettings", "desktop/showUsers", "goto用户管理"})
        CHECK(!restricted.findChild<QAbstractButton *>(id)->isEnabled());
    return true;
}
} // namespace

int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("EntryPoints");
    QTemporaryDir temp;
    if (argc != 2 || !temp.isValid() || !QDir().mkpath(app.arguments()[1]))
        return 2;
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QSettings().setValue("video/folder", temp.path());
    console::theme();
    Store store(temp.filePath("db.sqlite"));
    Profile profile;
    profile.name = "模拟";
    profile.kind = "IPC";
    profile.ip = "127.0.0.1";
    if (!store.error.isEmpty() || !store.save(profile) || !verify(store, QDir(app.arguments()[1])))
        return 1;
    qInfo() << "PASS navigation switches, all layout toggles, single layout restart, local schema and backup";
    return 0;
}
