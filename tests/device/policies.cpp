#include "return_key.h"
#include "desk/AlarmQueue.h"
#include "desk/ScanPreference.h"
#include "device/CameraTools.h"
#include "device/Panorama.h"
#include "desk/CaptureInput.h"
#include "desk/ConsoleStyle.h"
#include "desk/DeskPolicy.h"
#include "desk/Journal.h"
#include "desk/TargetDashboard.h"
#include "desk/Workbench.h"
#include "device/DevicePage.h"
#include <QtNetwork>
#include <QPrintPreviewDialog>
#include <QPrintPreviewWidget>

class StatisticsFileProbe final : public QObject {
    Q_OBJECT
  public:
    QList<QUrl> opened;
    bool awaitingWarning = false;
    bool permissionWarning = false;
    bool eventFilter(QObject *obj, QEvent *event) override {
        if (awaitingWarning && event->type() == QEvent::Show) {
            if (auto *box = qobject_cast<QMessageBox *>(obj)) {
                awaitingWarning = false;
                permissionWarning = box->text().contains("统计权限") ||
                                    box->informativeText().contains("统计权限");
                QTimer::singleShot(0, box, &QDialog::accept);
            }
        }
        return false;
    }
  public slots:
    void capture(const QUrl &url) { opened.append(url); }
};

namespace {
void spin(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
bool waitUntil(std::function<bool()> done, int ms = 2500) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        spin(20);
    return done();
}
#define REQUIRE(expr)                                                                                        \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Failed" << __LINE__ << #expr;                                                    \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int checkDashboard(const QString &database, const QDir &output) {
    Store store(database);
    const auto today = QDate::currentDate();
    const auto yesterday = today.addDays(-1);
    const QString key = "desktop/dashboard";
    REQUIRE(store.error.isEmpty() && !QSettings().contains(key));
    QSettings().setValue("stats/label161", "Person");
    // Each simulated source has one packet. Move its two local timestamps together
    // so all 24 hour buckets and both sides of midnight are deterministic.
    for (int day : {0, 1, 2})
        for (int h = 0; h < 24; ++h) {
            const auto addr = QString("127.0.%1.%2").arg(day).arg(h + 1);
            const auto prefix =
                today.addDays(-day).toString(Qt::ISODate) + " " + QString::number(h).rightJustified(2, '0');
            const int n = day == 2 ? 1000 : (day ? 24 - h : h + 1);
            QJsonObject objects;
            for (int i = 0; i < 4; ++i)
                objects[QString::number(i)] = QJsonObject{{"Class", 161 + i}, {"Count", n + i + h % 4}};
            QJsonObject info{
                {"ControlType", "AIInfo"}, {"WorkMode", 1}, {"ObjectCount", 4}, {"Object", objects}};
            REQUIRE(store.ingest(addr, info, nullptr, h < 12 ? 1 : 2));
            QSqlQuery query(store.db);
            query.prepare("UPDATE event SET stamp=? WHERE source=?");
            query.addBindValue(prefix + ":30:00");
            query.addBindValue(addr);
            REQUIRE(query.exec() && query.numRowsAffected() == 1);
            query.prepare("UPDATE hourly SET hour=? WHERE source=?");
            query.addBindValue(prefix);
            query.addBindValue(addr);
            REQUIRE(query.exec() && query.numRowsAffected() == 4);
        }
    for (bool reopen : {false, true}) {
        Workbench window(store, 10, true);
        window.resize(1280, 800);
        window.show();
        spin(35);
        auto click = [&](const char *id) {
            auto *b = window.findChild<QAbstractButton *>(id);
            if (!b || !b->isVisible() || !b->isEnabled())
                return false;
            b->click();
            spin(15);
            return true;
        };
        auto *box = window.findChild<QCheckBox *>("ckEnableDashboard");
        auto *journal = window.findChild<Journal *>("journalEvents");
        REQUIRE(box && journal && box->isChecked() == desk::TargetDashboard::enabled());
#ifdef Q_OS_WIN
        REQUIRE(box->isChecked());
#else
        REQUIRE(box->isChecked() == reopen);
#endif
        auto *view = journal->findChild<desk::TargetDashboard *>();
        auto *table = journal->findChild<QTableWidget *>("journalTable");
        auto *compare = journal->findChild<QCheckBox *>("statisticsCompare");
        auto *begin = journal->findChild<QDateEdit *>("periodFrom");
        auto *end = journal->findChild<QDateEdit *>("periodUntil");
        auto *channel = journal->findChild<QComboBox *>("cboxCh");
        auto *source = journal->findChild<QLineEdit *>("journalFilter");
        auto *category = journal->findChild<QComboBox *>("journalCategory");
        REQUIRE(view && table && compare && begin && end && channel && source && category);
        if (!reopen && box->isChecked())
            REQUIRE(click("ckEnableDashboard") && !desk::TargetDashboard::enabled());
        if (!reopen)
            REQUIRE(click("ckEnableDashboard") && QSettings().value(key).toBool());
        REQUIRE(click("goto视频回放") && click("playbackStats") && journal->isVisible() &&
                view->isVisible() && compare->isChecked() && !table->isVisible());
        const auto &data = view->data();
        REQUIRE(data.query.label == today.toString(Qt::ISODate) &&
                data.comparison.label == yesterday.toString(Qt::ISODate) && data.query.hours[0] == 10 &&
                data.query.hours[23] == 114 && data.comparison.hours[0] == 102 &&
                data.comparison.hours[23] == 22);
        for (int i = 0; i < 4; ++i)
            REQUIRE(data.classes[i] == 336 + 24 * i);
        REQUIRE(view->accessibleDescription().contains("161 Person"));
        if (reopen) {
            REQUIRE(click("goto系统设置") && click("goto基本设置") && click("ckEnableDashboard") &&
                    !QSettings().value(key).toBool() && click("goto视频回放") && click("playbackStats"));
            REQUIRE(!view->isVisible() && table->isVisible() && table->rowCount() == 28 &&
                    !compare->isChecked() &&
                    journal->findChild<QPushButton *>("statisticsXlsx")->isEnabled());
            break;
        }
        REQUIRE(window.grab().save(output.filePath("dashboard.png")));
        auto *sidebar = journal->findChild<QWidget *>("statisticsSide");
        auto *xls = journal->findChild<QPushButton *>("statisticsXlsx");
        REQUIRE(sidebar && sidebar->isVisible() && sidebar->isAncestorOf(channel) &&
                sidebar->isAncestorOf(xls) && xls->text() == "XLS" && channel->y() < end->y() &&
                end->y() < begin->y());
        window.resize(1024, 680);
        spin(25);
        REQUIRE(window.grab().save(output.filePath("dashboard-small.png")));
        window.resize(1280, 800);
        auto checkSheet = [&](int expectedRows, const QString &top, int ch, int amount) {
            bool ok = false;
            QObject owner;
            QTimer::singleShot(60, &owner, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                auto *table = dialog->findChild<QTableView *>("statisticsHourlyRows");
                auto *close = dialog->findChild<QPushButton *>("statisticsHourlyClose");
                if (!table || !close)
                    return dialog->reject();
                auto *model = table->model();
                const QStringList titles{"SaveTime", "VideoCh", "Person", "Car", "Ship", "UAV"};
                QStringList labels;
                for (int col = 0; col < model->columnCount(); ++col)
                    labels << model->headerData(col, Qt::Horizontal).toString();
                ok = model->rowCount() == expectedRows && titles == labels &&
                     model->index(0, 0).data().toString() == top && model->index(0, 1).data().toInt() == ch &&
                     model->index(0, 2).data().toInt() == amount && table->columnWidth(0) == 160 &&
                     table->columnWidth(5) == 100;
                if (expectedRows == 48)
                    ok = ok && dialog->grab().save(output.filePath("hourly.png"));
                close->click();
            });
            return click("statisticsHourly") && ok;
        };
        const auto topHour = today.toString(Qt::ISODate) + " 23:00:00";
        REQUIRE(checkSheet(48, topHour, 2, 27));
        // Same hour, two different channels. Two origins on channel 1 should
        // add up within that channel while the existing channel 2 stays separate.
        QSqlQuery extra(store.db);
        for (int amount : {40, 50}) {
            extra.prepare("INSERT INTO hourly(hour,kind,channel,source,class_id,amount) "
                          "VALUES(?,'统计',1,?,161,?)");
            extra.addBindValue(topHour.left(13));
            extra.addBindValue(QString("127.1.0.%1").arg(amount));
            extra.addBindValue(amount);
            REQUIRE(extra.exec());
        }
        REQUIRE(click("eventQuery") && data.query.hours[23] == 204 && checkSheet(49, topHour, 1, 90));
        source->setText("127.1.0.40");
        REQUIRE(click("eventQuery") && data.query.hours[23] == 40 && checkSheet(1, topHour, 1, 40));
        source->clear();
        REQUIRE(extra.exec("DELETE FROM hourly WHERE source LIKE '127.1.0.%'") &&
                extra.numRowsAffected() == 2);
        REQUIRE(click("eventQuery") && data.query.hours[23] == 114);
        StatisticsFileProbe probe;
        QDesktopServices::setUrlHandler("file", &probe, "capture");
        const auto resetFiles = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
        store.operatorName = "统计值班员";
        auto audits = [&](const QString &note) {
            QSqlQuery query(store.db);
            query.prepare("SELECT COUNT(*) FROM diary WHERE module='用户操作' AND channel=0 "
                          "AND operator_name='统计值班员' AND note=?");
            query.addBindValue(note);
            return query.exec() && query.next() ? query.value(0).toInt() : -1;
        };
        int requests = 0;
        qApp->installEventFilter(&probe);
        auto answer = [&](QMessageBox::StandardButton choice, bool revoke = false) {
            auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!prompt || prompt->objectName() != "statisticsOpenResult" ||
                prompt->text() != "导出Target statistics成功, 确定现在就打开吗?" || !prompt->button(choice) ||
                !prompt->button(choice)->isVisible() || audits("导出Target statistics") != ++requests)
                qFatal("Expected an audited statistics export");
            if (requests == 1 && !prompt->grab().save(output.filePath("statistics-open.png")))
                qFatal("Cannot save the statistics confirmation screenshot");
            if (revoke) {
                store.permissions = 2;
                // Follow the actual warning window, not a timer racing the old prompt.
                probe.awaitingWarning = true;
            }
            prompt->button(choice)->click();
        };
        auto exportExcel = [&](QString file, bool cancel = false, bool revoke = false,
                               bool revokeOpen = false) {
            const auto path = output.absoluteFilePath(file);
            if (QFileInfo::exists(path) && !QFile::remove(path))
                return QByteArray{};
            const auto previousPermissions = store.permissions;
            bool visited = false;
            QTimer picker;
            QElapsedTimer elapsed;
            elapsed.start();
            QObject::connect(&picker, &QTimer::timeout, [&] {
                auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                if (!dialog || !dialog->isVisible())
                    return;
                if (elapsed.elapsed() > 4000) {
                    picker.stop();
                    visited = false;
                    return dialog->reject();
                }
                if (!visited) {
                    visited = true;
                    if (cancel) {
                        picker.stop();
                        return dialog->reject();
                    }
                    if (revoke)
                        store.permissions = 2;
                    if (file.endsWith(".xlsx"))
                        dialog->selectNameFilter("Excel (*.xlsx)");
                    dialog->setDirectory(output);
                    return; // File-system model changes are asynchronous.
                }
                dialog->selectFile(path);
                if (auto *edit = dialog->findChild<QLineEdit *>("fileNameEdit"))
                    edit->setText(file);
                if (dialog->selectedFiles().value(0) != path)
                    return;
                static_cast<QDialog *>(dialog)->accept();
                if (dialog->isVisible())
                    return;
                picker.stop();
                if (!revoke && sidebar->isVisible())
                    QTimer::singleShot(20, &picker, [&] {
                        answer(file.endsWith(".xlsx") ? QMessageBox::Cancel : QMessageBox::Ok, revokeOpen);
                    });
            });
            picker.start(60);
            const bool clicked = click("statisticsXlsx");
            picker.stop();
            // The audit append schedules a live refresh. It may run after the
            // modal closes, while the simulated operator still lacks access.
            // Exercise that order explicitly, then restore the UI as well as the
            // role before starting the next independent export.
            if (revoke || revokeOpen) {
                journal->refresh();
                if (store.permissions != 2 || xls->isEnabled())
                    qFatal("Statistics export still enabled after permission revocation");
                store.permissions = previousPermissions;
                journal->refresh();
                if (!xls->isEnabled())
                    qFatal("Statistics export not restored with operator permissions");
            }
            if (!visited || !clicked) {
                qWarning() << "Statistics export picker" << file << "clicked" << clicked
                           << "visited" << visited << "enabled" << xls->isEnabled()
                           << "elapsed ms" << elapsed.elapsed();
                return QByteArray{};
            }
            QFile f(path);
            if (cancel || revoke)
                return !f.exists() ? QByteArray("skipped") : QByteArray{};
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
        };
        const auto xml = exportExcel("target.xls");
        REQUIRE(xml.contains("urn:schemas-microsoft-com:office:spreadsheet") && xml.count("<Row>") == 50 &&
                xml.contains(topHour.toUtf8()) && xml.contains(">VideoCh</Data>") &&
                xml.contains(">UAV</Data>") && !xml.contains("127.0.0."));
        const auto compact = exportExcel("target.xlsx");
        REQUIRE(compact.startsWith("PK") && compact.contains("A1:F49") && compact.contains(">SaveTime</t>"));
        REQUIRE(exportExcel("cancelled.xls", true) == "skipped" &&
                exportExcel("revoked.xls", false, true) == "skipped");
        REQUIRE(requests == 2 && probe.opened.size() == 1 &&
                probe.opened.first() == QUrl::fromLocalFile(output.absoluteFilePath("target.xls")));
        REQUIRE(!exportExcel("open-denied.xls", false, false, true).isEmpty());
        REQUIRE(probe.permissionWarning);
        REQUIRE(requests == 3 && probe.opened.size() == 1);
        qApp->removeEventFilter(&probe);
        store.permissions = 16;
        journal->refresh();
        REQUIRE(!sidebar->findChild<QPushButton *>("statisticsDelete")->isVisible() &&
                !sidebar->findChild<QPushButton *>("statisticsClear")->isVisible() && xls->isEnabled());
        store.permissions = 2;
        journal->refresh();
        REQUIRE(!xls->isEnabled() && !journal->findChild<QPushButton *>("eventCsv")->isEnabled() &&
                !journal->saveCsv(output.filePath("unauthorized.csv")));
        store.permissions = 127;
        journal->refresh();
        REQUIRE(click("statisticsDetails") && !view->isVisible() && table->isVisible() &&
                table->rowCount() == 28 && click("eventNext") && table->rowCount() == 20);
        REQUIRE(!sidebar->isVisible() && xls->text() == "导出 Excel");
        const auto detailed = exportExcel("details.xlsx");
        REQUIRE(detailed.contains("设备通道") && detailed.contains("127.0.0.24") &&
                detailed.contains("A1:F193"));
        REQUIRE(requests == 3 && audits("导出Target statistics") == 3);
        REQUIRE(click("statisticsDetails") && view->isVisible() && !table->isVisible());
        begin->setDate(today.addDays(-2));
        REQUIRE(data.classes[0] == 336 && data.comparison.hours[0] == 4006);
        REQUIRE(click("statisticsCompare") && data.comparison.label.isEmpty() &&
                data.classes[0] == 336 * 2 + 24036);
        begin->setDate(today);
        REQUIRE(click("statisticsCompare") && data.comparison.label.isEmpty() && data.classes[0] == 336);
        end->setDate(yesterday);
        REQUIRE(view->isVisible() && data.query.hours[0] == 102 && data.comparison.hours[0] == 10);
        REQUIRE(click("statisticsCompare") && !view->isVisible() && !xls->isEnabled());
        end->setDate(today);
        channel->setCurrentIndex(channel->findData(2));
        REQUIRE(view->isVisible() && data.query.hours[0] == 0 && data.query.hours[23] == 114);
        source->setText("127.0.0.24");
        REQUIRE(click("eventQuery") && data.classes[0] == 27 && data.classes[3] == 30);
        REQUIRE(checkSheet(1, topHour, 2, 27));
        // The report must not copy the stale screen if a new count arrives before the file is written.
        QSqlQuery update(store.db);
        REQUIRE(update.exec("UPDATE hourly SET amount=48 WHERE source='127.0.0.24' AND class_id=161") &&
                update.numRowsAffected() == 1 && data.classes[0] == 27);
        QObject owner;
        const auto path = output.absoluteFilePath("dashboard.pdf");
        REQUIRE(!QFileInfo::exists(path) || QFile::remove(path));
        QTimer::singleShot(100, &owner, [&] {
            if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                dialog->setDirectory(output);
                dialog->selectFile(path);
                if (auto *edit = dialog->findChild<QLineEdit *>("fileNameEdit"))
                    edit->setText("dashboard.pdf");
                if (dialog->selectedFiles().value(0) == path)
                    static_cast<QDialog *>(dialog)->accept();
                if (dialog->isVisible())
                    dialog->reject();
                QTimer::singleShot(15, &owner, [&] { answer(QMessageBox::Ok); });
            }
        });
        QFile pdf(path);
        REQUIRE(click("statisticsPdf") && pdf.open(QIODevice::ReadOnly));
        const auto bytes = pdf.readAll();
        REQUIRE(bytes.startsWith("%PDF") && bytes.contains("/Subtype /Image"));
        int previewPages = 0;
        QTimer::singleShot(180, &owner, [&] {
            if (auto *dialog = qobject_cast<QPrintPreviewDialog *>(QApplication::activeModalWidget())) {
                if (auto *preview = dialog->findChild<QPrintPreviewWidget *>())
                    previewPages = preview->pageCount();
                dialog->reject();
            }
        });
        REQUIRE(click("statisticsPrint") && previewPages == 2);
        REQUIRE(probe.opened.size() == 2 && probe.opened.last() == QUrl::fromLocalFile(path) &&
                requests == 4 && audits("导出Target statistics") == 4 &&
                audits("打印Target statistics") == 1);
        qInfo()
            << "PASS statistics export prompts, file URLs, cancellation, revocation and operation records";
        REQUIRE(update.exec("UPDATE hourly SET amount=27 WHERE source='127.0.0.24' AND class_id=161") &&
                update.numRowsAffected() == 1);
        source->setText("missing");
        REQUIRE(click("eventQuery") && !data.query.received && data.classes[0] == 0 &&
                data.query.hours[23] == 0 &&
                !journal->findChild<QPushButton *>("statisticsXlsx")->isEnabled());
        REQUIRE(window.grab().save(output.filePath("dashboard-empty.png")));
        for (auto key : {"逐帧", "告警"}) {
            category->setCurrentIndex(category->findData(key));
            REQUIRE(!view->isVisible() && table->isVisible());
        }
        category->setCurrentIndex(category->findData("统计"));
        REQUIRE(view->isVisible() && !data.query.received);
    }
    QSettings().remove("stats/label161");
    qInfo() << "PASS local dashboard, playback entry, persistence, channel, source, date, hourly and details";
    return 0;
}
int checkStitching(const QString &database, const QDir &output) {
    Store store(database);
    const QString key = "desktop/panoramaStitching";
    const QString password = QUuid::createUuid().toString();
    REQUIRE(store.error.isEmpty() && !QSettings().contains(key));
    enum Attempt { Cancel, ReturnKey, EnterKey, Wrong, Revoke, Apply };
    auto attempt = [&](QCheckBox *box, Attempt action) {
        bool checked = false;
        const auto prior = box->isChecked();
        QObject timerOwner;
        QTimer::singleShot(30, &timerOwner, [&] {
            auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d || d->objectName() != "DialogScanPw")
                qFatal("Missing local stitching dialog");
            auto *edit = d->findChild<QLineEdit *>("scanAdminPassword");
            auto *accept = d->findChild<QPushButton *>("pushButton");
            auto *cancel = d->findChild<QPushButton *>("pushButton_2");
            auto *status = d->findChild<QLabel *>("scanAuthStatus");
            if (!edit || !accept || !cancel || !status || accept->isEnabled() ||
                edit->echoMode() != QLineEdit::Password || box->isChecked() != prior)
                return d->reject();
            if (action == Cancel) {
                checked = d->grab().save(output.filePath("scan-preference.png"));
                return cancel->click();
            }
            edit->setText(action == Wrong ? "not-the-local-password" : password);
            if (action == ReturnKey || action == EnterKey) {
                checked = returnCancels(d, edit, accept, cancel,
                                        action == ReturnKey ? Qt::Key_Return : Qt::Key_Enter);
                return;
            }
            if (action == Revoke)
                store.permissions = 16;
            accept->click();
            if (action == Wrong) {
                checked = d->isVisible() && edit->text().isEmpty() && !accept->isEnabled() &&
                          !status->text().isEmpty() && box->isChecked() == prior;
                cancel->click();
            } else {
                checked = !d->isVisible();
                if (!checked)
                    d->reject();
            }
        });
        box->click();
        return checked && box->isChecked() == (action == Apply ? !prior : prior);
    };
    for (bool reopen : {false, true}) {
        Workbench window(store, 10, true);
        window.resize(1250, 860);
        window.show();
        spin(35);
        auto button = [&](const char *name) { return window.findChild<QAbstractButton *>(name); };
        auto click = [&](const char *name) {
            auto *b = button(name);
            if (!b || !b->isVisible() || !b->isEnabled())
                return false;
            b->click();
            spin(15);
            return true;
        };
        auto *box = window.findChild<QCheckBox *>("ck2");
        auto *scan = button("monitorScan");
        auto *dialog = window.findChild<Panorama *>();
        REQUIRE(box && box->isVisible() && scan && dialog && box->isChecked() == !reopen &&
                scan->isEnabled() == !reopen);
        if (!reopen) {
            REQUIRE(store.operatorName.isEmpty() && !box->isEnabled() && click("goto用户管理"));
            for (auto id : {"operatorName", "operatorPassword", "operatorRepeat"}) {
                auto *edit = window.findChild<QLineEdit *>(id);
                REQUIRE(edit);
                edit->setText(QString(id) == "operatorName" ? "localAdmin" : password);
            }
            REQUIRE(click("operatorSave") && store.operatorName == "localAdmin" && click("goto基本设置"));
            REQUIRE(box->isEnabled() && attempt(box, Cancel) && attempt(box, Wrong));
            REQUIRE(attempt(box, ReturnKey) && attempt(box, EnterKey) && !QSettings().contains(key));
            REQUIRE(!QSettings().contains(key) && scan->isEnabled() && store.permissions == 127);
            REQUIRE(attempt(box, Revoke) && !box->isEnabled() && scan->isEnabled() &&
                    !QSettings().contains(key) && store.permissions == 16);
            store.permissions = 127;
            QSqlQuery local(store.db);
            REQUIRE(local.exec("UPDATE local_operator SET active=0 WHERE name='localAdmin'"));
            REQUIRE(click("goto用户管理") && click("goto基本设置") && !box->isEnabled());
            REQUIRE(local.exec("UPDATE local_operator SET active=1 WHERE name='localAdmin'"));
            REQUIRE(click("goto用户管理") && click("goto基本设置") && box->isEnabled());
        }
        REQUIRE(attempt(box, Apply) && scan->isEnabled() == reopen && QSettings().contains(key) &&
                QSettings().value(key).toBool() == reopen && store.operatorName == "localAdmin" &&
                store.permissions == 127 && !dialog->running());
        REQUIRE(click("goto视频监控") && click("monitorPanorama") && scan->isVisible());
        scan->click();
        spin(20);
        REQUIRE(dialog->isVisible() == reopen && !dialog->running());
        if (reopen)
            REQUIRE(click("scanClose"));
        else {
            REQUIRE(click("goto系统设置") && click("goto基本设置") && attempt(box, Cancel) &&
                    !box->isChecked() && !scan->isEnabled());
        }
        window.close();
    }
    // A preference refresh while a synthetic scan is active must leave manual stop available.
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    auto *motion = new QVBoxLayout, *view = new QVBoxLayout;
    layout->addLayout(motion);
    layout->addLayout(view);
    auto *tools =
        new CameraTools(&host, motion, view, new QLabel(&host), new QSlider(&host), new QLabel(&host));
    auto *entry = host.findChild<desk::ScanEntry *>();
    auto *scan = host.findChild<Panorama *>();
    auto *start = host.findChild<QPushButton *>("scanStart");
    auto *stop = host.findChild<QPushButton *>("scanStop");
    auto *fov = host.findChild<QDoubleSpinBox *>("scanFov");
    REQUIRE(entry && scan && start && stop && fov);
    int commands = 0, stops = 0;
    tools->image = [] { return QImage(320, 180, QImage::Format_RGB32); };
    tools->submit = [&](int, const QByteArray &) { return ++commands == 1; };
    tools->emergencyStop = [&](const QByteArray &frame) {
        if (frame.toHex() != "01ff010000000001")
            return false;
        ++stops;
        return true;
    };
    tools->refresh("127.0.0.1", 1, 1, true, QByteArray(14, 0), true);
    scan->show();
    fov->setValue(45);
    REQUIRE(start->isEnabled() && !stop->isEnabled() && !commands);
    QTimer::singleShot(20, scan, [] {
        if (auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            prompt->button(QMessageBox::Yes)->click();
    });
    start->click();
    REQUIRE(scan->running() && commands == 1 && !stops);
    QSettings().setValue(key, false);
    entry->refresh();
    REQUIRE(stop->isEnabled() && !start->isEnabled() && commands == 1 && !stops);
    stop->click();
    REQUIRE(!scan->running() && stops == 1 && !start->isEnabled() && commands == 1);
    QSettings().remove(key);
    entry->refresh();
    REQUIRE(start->isEnabled() && !stop->isEnabled() && commands == 1);
    qInfo() << "PASS local panorama setting, administrator, cancel, wrong password, revoke, reopen and stop";
    return 0;
}

int checkAlarmQueue() {
    QPointer<AlarmQueue> queue;
    QPointer<QDialog> viewer;
    QList<qint64> arrivals;
    {
        QStackedWidget host;
        auto *list = new QTableWidget(0, 2);
        host.addWidget(list);
        queue = new AlarmQueue(list, &host);
        QObject::connect(queue, &AlarmQueue::prepend, &host, [&](const QString &message) {
            arrivals << message.toLongLong();
            list->insertRow(0);
            list->setItem(0, 0, new QTableWidgetItem);
            list->setItem(0, 1, new QTableWidgetItem(message));
        });
        host.show();
        spin(25);
        auto *follow = host.findChild<QPushButton *>("alarmFollowLatest");
        viewer = host.findChild<QDialog *>("alarmImageWindow");
        REQUIRE(follow && follow->isVisible() && viewer);
        follow->click();
        REQUIRE(viewer->isVisible() && !viewer->property("eventId").isValid());
        auto send = [&](int id) {
            QImage image(180, 120, QImage::Format_RGB32);
            image.fill(QColor(20 * id, 120, 60));
            queue->append(QString::number(id), id, id, "127.0.0.1", image);
        };
        for (int id = 1; id <= 9; ++id)
            send(id);
        const QList<qint64> expected{4, 5, 6, 7, 8, 9};
        REQUIRE(arrivals.isEmpty() && waitUntil([&] { return arrivals == expected; }));
        REQUIRE(list->rowCount() == 6 && list->rowHeight(0) == 130);
        for (int i = 0; i < 6; ++i)
            REQUIRE(list->item(i, 0)->data(Qt::UserRole).toInt() == 9 - i);
        REQUIRE(viewer->property("eventId").toInt() == 9);
        viewer->close();
        send(10);
        REQUIRE(waitUntil([&] { return list->rowCount() == 7; }) && !viewer->isVisible());
        list->setRowCount(1);
        follow->click();
        REQUIRE(viewer->isVisible() && viewer->property("eventId").toInt() == 10);
        send(11);
        host.close();
        spin(30);
        REQUIRE(!viewer->isVisible() && list->rowCount() == 1);
        send(12); // Simulate abrupt owner teardown with an active dispatch timer.
    }
    spin(30);
    REQUIRE(!queue && !viewer && arrivals.size() == 7);
    qInfo() << "PASS six pending images, FIFO, newest first, no implicit reopen, close and abrupt teardown";
    return 0;
}
int files(QString path) {
    int count = 0;
    QDirIterator it(path, {"*.jpg"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        if (!QImage(it.filePath()).isNull())
            ++count;
    }
    return count;
}
int checkInputs(Store &store, QString root, QString out) {
    QTcpServer io, qr;
    REQUIRE(io.listen(QHostAddress::LocalHost, 0) && qr.listen(QHostAddress::LocalHost, 0));
    auto mirror = root + "/copies", images = root + "/originals";
    REQUIRE(QDir().mkpath(mirror));
    QSettings().setValue("media/photo", images);
    CaptureInput view(
        store,
        [](int ch) {
            if (ch != 1 && ch != 12)
                return QImage();
            QImage frame(128, 96, QImage::Format_RGB32);
            frame.fill(QColor(ch * 12, 150, 80));
            return frame;
        },
        true, nullptr);
    view.resize(550, 220);
    view.show();
    spin(60);
    auto press = [&](QString id) {
        auto *b = view.findChild<QAbstractButton *>(id);
        if (!b || !b->isVisible() || !b->isEnabled())
            return false;
        b->click();
        spin(20);
        return true;
    };
    auto status = [&](QString id) { return view.findChild<QLabel *>(id + "Status")->text(); };
    REQUIRE(press("plcEnabled") && status("plc") == "地址无效");
    QTimer::singleShot(40, &view, [&] {
        if (auto *f = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
            f->setDirectory(root);
            if (auto *line=f->findChild<QLineEdit *>("fileNameEdit"))
                line->setText("copies");
            else f->selectFile(mirror);
            QMetaObject::invokeMethod(f, "accept");
            if (f->isVisible())
                f->reject();
        }
    });
    REQUIRE(press("qrBrowse") && QFileInfo(QSettings().value("capture/mirror").toString()) == QFileInfo(mirror));
    for (QString key : QStringList{"plc", "qr"}) {
        view.findChild<QLineEdit *>(key + "IP")->setText("127.0.0.1");
        view.findChild<QSpinBox *>(key + "Port")->setValue(key == "plc" ? io.serverPort() : qr.serverPort());
        REQUIRE(press(key + "Enabled"));
    }
    REQUIRE(waitUntil([&] { return io.hasPendingConnections() && qr.hasPendingConnections(); }));
    auto *signal = io.nextPendingConnection(), *code = qr.nextPendingConnection();
    auto begin = QByteArray::fromHex("114400000000000000281e"),
         end = QByteArray::fromHex("11440000000000000069ee");
    code->write(QByteArray::fromHex("eb") + "../test-");
    spin(40);
    code->write("77" + QByteArray::fromHex("fa"));
    REQUIRE(waitUntil([&] { return status("capture").contains("test-77"); }));
    signal->write("noise" + begin.left(6));
    spin(60);
    REQUIRE(!QFileInfo::exists(images));
    signal->write(begin.mid(6) + begin);
    REQUIRE(waitUntil(
        [&] { return files(images) == 2 && files(mirror) == 2 && status("capture").contains("失败 0"); }));
    auto day = QDate::currentDate().toString("yyyy-MM-dd");
    REQUIRE(QDir(images + "/" + day + "/Ch12/click").entryList({"test-77_Ch12_*.jpg"}).size() == 1);
    REQUIRE(view.grab().save(out + "/capture.png"));
    signal->write(end + begin + begin);
    REQUIRE(waitUntil([&] { return files(images) == 4 && files(mirror) == 4; }));
    signal->disconnectFromHost();
    REQUIRE(waitUntil([&] { return status("plc") == "等待重连"; }));
    REQUIRE(waitUntil([&] { return io.hasPendingConnections(); }, 5500));
    signal = io.nextPendingConnection();
    REQUIRE(press("qrEnabled") && press("qrClear") && !QSettings().contains("capture/mirror"));
    spin(1050);
    signal->write(begin);
    REQUIRE(waitUntil([&] { return files(images) == 6; }) && files(mirror) == 4);
    REQUIRE(press("plcEnabled") && status("plc") == "已关闭");
    REQUIRE(!QSettings().value("capture/plcEnabled").toBool() &&
            !QSettings().value("capture/qrEnabled").toBool());
    return 0;
}
} // namespace
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QTemporaryDir folder;
    REQUIRE(argc == 2 && folder.isValid() && QDir().mkpath(app.arguments()[1]));
    QStandardPaths::setTestModeEnabled(true);
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Policies");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, folder.filePath("system"));
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    REQUIRE(checkAlarmQueue() == 0);
    // Optional local reference only. Exercise the same mixer as the monitor with no physical output.
    const auto reference = qEnvironmentVariable("TOFU6_ALARM_REFERENCE");
    if (!reference.isEmpty()) {
        desk::AlarmClip clip;
        QFile wave(reference);
        REQUIRE(wave.open(QIODevice::ReadOnly));
        const auto original = wave.readAll();
        REQUIRE(original.size() == 176654 && clip.load(reference));
        REQUIRE(clip.duration() == 1001 && clip.bufferSize() == 193920);
        REQUIRE(qputenv("SDL_AUDIODRIVER", "dummy"));
        REQUIRE(clip.play() && waitUntil([&] { return clip.playedBytes() == clip.bufferSize(); }, 2800));
        REQUIRE(clip.play() && waitUntil([&] { return clip.playedBytes() == 2 * clip.bufferSize(); }, 2800));
        clip.stop();
        REQUIRE(!clip.playedBytes());
        for (int variant = 0; variant < 3; ++variant) {
            auto invalid = variant ? original : original.left(100);
            if (variant == 1)
                invalid[22] = 0;
            if (variant == 2)
                invalid.replace(16, 4, QByteArray(4, char(255)));
            QFile corrupt(folder.filePath("invalid.wav"));
            REQUIRE(corrupt.open(QIODevice::WriteOnly) && corrupt.write(invalid) == invalid.size());
            corrupt.close();
            REQUIRE(!clip.load(corrupt.fileName()) && !clip.duration() && !clip.play());
        }
        qInfo() << "PASS original PCM alarm 1001 ms, two full clips on silent audio device, truncation and "
                   "invalid chunks";
    }
    REQUIRE(checkDashboard(folder.filePath("dashboard.sqlite"), QDir(app.arguments().at(1))) == 0);
    REQUIRE(checkStitching(folder.filePath("scan.sqlite"), QDir(app.arguments().at(1))) == 0);
    Store store(folder.filePath("settings.db"));
    REQUIRE(checkInputs(store, folder.path(), app.arguments()[1]) == 0);
    for (const auto &key : QStringList{"desktop/hidePointer", "desktop/idle"}) {
        QScopedPointer<QComboBox> initial(desk::idleChoices(key, 3600));
        REQUIRE(initial->count() == 7 && initial->currentData().toInt() == 0);
        QSettings().setValue(key, 1); // Existing sub-ten-second values remain usable.
    }
    QSettings().setValue("video/folder", folder.path());
    Workbench w(store, 10, true);
    w.resize(1250, 860);
    w.show();
    spin(70);
    auto press = [&](QString id) {
        auto *b = w.findChild<QAbstractButton *>(id);
        if (!b || !b->isEnabled() || !b->isVisible()) {
            qWarning() << "missing" << id;
            return false;
        }
        b->click();
        spin(30);
        return true;
    };
    auto combo = [&](QString id) { return w.findChild<QComboBox *>(id); };
    auto number = [&](QString id) { return w.findChild<QSpinBox *>(id); };
    auto check = [&](QString id) { return w.findChild<QCheckBox *>(id); };
    auto *primary = w.findChild<QWidget *>("primaryNavigation");
    auto *secondary = w.findChild<QToolButton *>("goto基本设置");
    REQUIRE(primary && secondary);
    auto *globalSpeed = check("ck_lppSp");
    auto *ptz = w.findChild<DevicePage *>();
    auto *sessionSpeed = check("deviceScalePtz");
    REQUIRE(ptz && globalSpeed && globalSpeed->isChecked() && sessionSpeed && !sessionSpeed->isEnabled() &&
            !sessionSpeed->isChecked());
    REQUIRE(press("ck_lppSp") && !globalSpeed->isChecked() && !ptz->proportionalSpeed() &&
            !QSettings().value("desktop/proportionalSpeed", true).toBool());
    ptz->setProportionalSpeed(true);
    REQUIRE(globalSpeed->isChecked() && !sessionSpeed->isChecked() &&
            QSettings().value("desktop/proportionalSpeed", false).toBool());
    qInfo() << "PASS original proportional speed preference and reverse synchronization";
#ifdef Q_OS_WIN
    {
        auto about = [&w] { return w.findChild<QDialog *>("QUIAbout"); };
        REQUIRE(press("showAboutInfo"));
        auto *info = about();
        REQUIRE(info && info->isVisible() && !info->isModal() && info->size() == QSize(720, 300));
        auto *close = info->findChild<QToolButton *>("btnMenu_Close");
        auto *version = info->findChild<QLabel *>("aboutVersion");
        REQUIRE(close && close->isVisible() && version && version->text().contains(qVersion()));
        REQUIRE(press("showAboutInfo") && info == about() && info->grab().save(app.arguments()[1] + "/about.png"));
        close->click();
        REQUIRE(!about() && press("showAboutInfo") && about() && about()->close() && !about());
        qInfo() << "PASS Windows About window version, single instance, title close and reopen";
    }
#endif
    auto *theme = combo("desktop/style");
    REQUIRE(theme && theme->count() == 18 && theme->currentIndex() == 2);
    const QList<QRgb> surfaces{0x1b3149, 0x444444, 0x44494f, 0x1f2026, 0x0e1a32, 0xebecf0,
                               0x2e2f30, 0xeaf7ff, 0xffffff, 0x616f76, 0xeaf7ff, 0xf0f0f0,
                               0x464646, 0xcfddee, 0xf0f0f0, 0x041f56, 0x23253e, 0xf5f5f5};
    for (int i = 0; i < 18; ++i) {
        theme->setCurrentIndex(i);
        spin(35);
        REQUIRE((qApp->palette().color(QPalette::Window).rgb() & 0xffffff) == surfaces[i] &&
                QSettings().value("desktop/themeIndex").toInt() == i && console::themeIndex() == i);
        REQUIRE(w.grab().save(app.arguments()[1] + QString("/style-%1.png").arg(i)));
    }
    theme->setCurrentIndex(2);
    auto verifyLevels = [&](QString key, const QList<int> &expected) {
        auto *c = combo(key);
        if (!c || c->count() != expected.size())
            return false;
        for (int i = 0; i < c->count(); ++i) {
            c->setCurrentIndex(i);
            if (c->currentData().toInt() != expected[i] ||
                QSettings().value(key == "idleFull" ? "desktop/idle" : key, expected[i]).toInt() !=
                    expected[i])
                return false;
        }
        return true;
    };
    for (const auto &name : QStringList{"desktop/hidePointer", "idleFull"}) {
        REQUIRE(combo(name) && combo(name)->currentData().toInt() == 1);
        REQUIRE(verifyLevels(name, {0, 10, 20, 30, 60, 120, 300, 1}));
        combo(name)->setCurrentIndex(0);
    }
    qInfo() << "PASS 7 original idle timers for cursor and full screen, including restored custom values";
    REQUIRE(verifyLevels("desktop/tipSeconds", {0, 3, 5, 10, 20, 30, 60, 120, 10000}));
    REQUIRE(verifyLevels("desktop/alarmRepeats", {0, 1, 3, 5, 10, 20, 50, 100}));
    REQUIRE(verifyLevels("desktop/alarmDisplay", {0, 1, 5, 10, 30, 60, 300, -1}));
    qInfo()
        << "PASS all 18 palettes, 9 tip durations, 8 repeat counts and original 7 image intervals plus all";
    for (int i : {0, 1, 3, 2}) {
        combo("desktop/navStyle")->setCurrentIndex(i);
        spin(75);
        REQUIRE(QSettings().value("desktop/navStyle").toInt() == i && primary->isVisible() &&
                (primary->parentWidget()->objectName() == "mast") == (i >= 2));
        auto *subrow = qobject_cast<QBoxLayout *>(secondary->parentWidget()->layout());
        REQUIRE(subrow && (subrow->direction() == QBoxLayout::LeftToRight) == ((i & 1) != 0));
        REQUIRE(press("goto视频监控") && press("goto系统设置") && secondary->isVisible());
        REQUIRE(w.grab().save(app.arguments()[1] + QString("/nav-%1.png").arg(i)));
    }
    auto *strip = w.findChild<QWidget *>("videoStrip");
    REQUIRE(strip && !strip->isHidden() && press("desktop/showTools") && strip->isHidden());
    REQUIRE(press("desktop/showTools") && !strip->isHidden());
    const auto picture = folder.filePath("icon.png");
    QImage logo(192, 96, QImage::Format_RGB32);
    logo.fill(QColor(28, 85, 230));
    REQUIRE(logo.save(picture));
    QTimer::singleShot(40, &w, [&] {
        if (auto *f = qobject_cast<QFileDialog *>(app.activeModalWidget())) {
            f->setDirectory(folder.path());
            f->selectFile(picture);
            if (auto *edit = f->findChild<QLineEdit *>("fileNameEdit"))
                edit->setText(picture);
            QMetaObject::invokeMethod(f, "accept");
            if (f->isVisible())
                f->reject();
        }
    });
    REQUIRE(press("logoPick"));
    const auto logoData = QSettings().value("desktop/logo").toByteArray();
    REQUIRE(QImage::fromData(logoData, "PNG").size() == QSize(144, 72));
    REQUIRE(w.findChild<QLabel *>("headerLogo")->pixmap().size() == QSize(48, 24));
    REQUIRE(press("logoReset") && !QSettings().contains("desktop/logo"));
    for (const auto &key : QStringList{"desktop/openPolicy", "desktop/stream"}) {
        REQUIRE(combo(key) && combo(key)->count() == 3);
        for (int i : {2, 1, 0}) {
            combo(key)->setCurrentIndex(i);
            REQUIRE(QSettings().value(key).toInt() == i);
        }
    }
    {
        const QString key = "VideoConfig4/OpenNvrPolicy";
        auto *group = combo("cboxOpenNvrPolicy");
        REQUIRE(group && !group->isVisible() && group->count() == 2 && group->currentIndex() == 1 &&
                !QSettings().contains(key));
        REQUIRE(press("nvrPolicyToggle") && group->isVisible());
        REQUIRE(group->itemText(0) == "最后空白通道" && group->itemText(1) == "从头清空通道");
        for (int i : {0, 1, 0}) {
            group->setCurrentIndex(i);
            REQUIRE(group->currentData().toInt() == i && QSettings().value(key, -1).toInt() == i &&
                    QSettings().value("desktop/openPolicy").toInt() == 0);
        }
        for (auto *parent = group->parentWidget(); parent; parent = parent->parentWidget())
            if (auto *scroll = qobject_cast<QScrollArea *>(parent))
                scroll->ensureWidgetVisible(group, 24, 110);
        spin(40);
        REQUIRE(w.grab().save(app.arguments()[1] + "/nvr-policy.png"));
        REQUIRE(press("nvrPolicyToggle") && !group->isVisible());
        qInfo() << "PASS original hidden group double-click setting, both indices and independent storage";
    }
    combo("desktop/tipSeconds")->setCurrentIndex(1);
    REQUIRE(QSettings().value("desktop/tipSeconds").toInt() == 3);
    const QString testLogin = folder.filePath("test-login");
    REQUIRE(press("loginStartup") && QFileInfo::exists(testLogin));
    QFile info(testLogin);
    REQUIRE(info.open(QFile::ReadOnly) && info.readAll().contains("policies"));
    info.close();
    REQUIRE(press("loginStartup") && !QFileInfo::exists(testLogin));
    for (int n : {25, 36, 64}) {
        const auto key = "desktop/layout" + QString::number(n);
        REQUIRE(press(key) && combo("basicSplit")->findData(n) >= 0);
        combo("basicSplit")->setCurrentIndex(combo("basicSplit")->findData(n));
        REQUIRE(combo("videoSplit")->currentData().toInt() == n);
        REQUIRE(press(key) && combo("videoSplit")->currentData().toInt() == 4 &&
                combo("basicSplit")->findData(n) < 0);
    }
    combo("desktop/videoHardware")->setCurrentIndex(1);
    REQUIRE(combo("videoHardware")->currentData() == "auto");
    combo("desktop/videoHardware")->setCurrentIndex(0);
    combo("desktop/videoSegment")->setCurrentIndex(3);
    REQUIRE(combo("videoSegment")->currentData() == 10);
    REQUIRE(press("desktop/videoAudioDefault") && check("videoAudioDefault")->isChecked());
    check("videoAutoRecord")->setEnabled(false);
    REQUIRE(!check("desktop/videoAutoRecord")->isEnabled());
    check("videoAutoRecord")->setEnabled(true);
    REQUIRE(check("desktop/videoAutoRecord")->isEnabled());
    REQUIRE(press("desktop/videoAutoRecord") && check("videoAutoRecord")->isChecked() &&
            !combo("desktop/videoSegment")->isEnabled());
    REQUIRE(press("desktop/videoAutoRecord") && !check("videoAutoRecord")->isChecked());
    number("desktop/videoPatrolSeconds")->setValue(17);
    REQUIRE(number("videoPatrolSeconds")->value() == 17);
    {
        auto *photo = number("desktop/alarmPhotoGap");
        auto *movie = number("desktop/alarmMovieGap");
        auto *style = combo("desktop/imageAlarmStyle");
        REQUIRE(photo && movie && style && photo->isVisible() && photo->isEnabled());
#ifdef Q_OS_WIN
        REQUIRE(photo->value() == 0 && number("alarmDuration")->value() == 10 &&
                number("videoAlarmSeconds")->value() == 10);
#endif
        const auto initial = style->currentIndex();
        photo->setValue(2);
        photo->setValue(0);
        movie->setValue(0);
        for (int mode : {0, 1, initial}) {
            style->setCurrentIndex(mode);
            REQUIRE(photo->value() == 0 && QSettings().value("desktop/alarmPhotoGap", -1).toInt() == 0);
            REQUIRE(photo->text() == "预览 200 毫秒 · 上传不限" && movie->text() == "不限制");
            REQUIRE(photo->toolTip().contains("逐张保存") && photo->toolTip().contains("显示间隔"));
        }
        for (auto *parent = photo->parentWidget(); parent; parent = parent->parentWidget())
            if (auto *scroll = qobject_cast<QScrollArea *>(parent))
                scroll->ensureWidgetVisible(photo, 24, 100);
        spin(40);
        REQUIRE(w.grab().save(app.arguments()[1] + "/alarm-photo-gap.png"));
        qInfo() << "PASS zero interval identifies both upload and preview rules across source changes";
    }
    for (auto id : QStringList{"desktop/alarmPhotoGap", "desktop/alarmMovieGap"}) {
        number(id)->setValue(18);
        REQUIRE(QSettings().value(id).toInt() == 18 && number(id)->text() == "18 秒");
    }
    for (int id = 161; id <= 164; ++id) {
        const auto key = "stats/label" + QString::number(id);
        auto *field = w.findChild<QLineEdit *>(key);
        field->setText("别名" + QString::number(id));
        field->editingFinished();
        REQUIRE(desk::classLabel(id).contains(field->text()));
    }
    REQUIRE(
        store.ingest("local", {{"ControlType", "AIInfo"},
                               {"WorkMode", 1},
                               {"ObjectCount", 1},
                               {"Object", QJsonObject{{"0", QJsonObject{{"Class", 161}, {"Count", 6}}}}}}));
    auto *events = w.findChild<Journal *>("journalEvents");
    events->findChild<QComboBox *>("journalCategory")->setCurrentText("统计");
    events->refresh();
    auto *table = events->findChild<QTableWidget *>("journalTable");
    REQUIRE(table->rowCount() == 1 && table->item(0, 3)->text().contains("161 别名161 × 6"));
    int confirmations = 0;
    auto answer = [&](QString id, QMessageBox::StandardButton choice) {
        const int before = confirmations;
        auto *timer = new QTimer(&w);
        QObject::connect(timer, &QTimer::timeout, &w, [&, timer, choice] {
            if (auto *msg = qobject_cast<QMessageBox *>(app.activeModalWidget())) {
                timer->stop();
                ++confirmations;
                msg->button(choice)->click();
            }
        });
        timer->start(25);
        const bool ok = press(id) && waitUntil([&] { return confirmations == before + 1; });
        timer->stop();
        timer->deleteLater();
        return ok;
    };
    REQUIRE(answer("retentionAuto", QMessageBox::No) && !check("retentionAuto")->isChecked());
    REQUIRE(answer("retentionAuto", QMessageBox::Yes) && check("retentionAuto")->isChecked());
    number("retentionDays")->setValue(8);
    REQUIRE(!check("retentionAuto")->isChecked());
    const auto old = QDateTime::currentDateTime().addDays(-10);
    const auto oldname = old.toString("yyyyMMdd-HHmmss-zzz");
    const auto alarm = "ALARM-CH01-" + oldname + "-0123abcd";
    auto create = [&](QString name, QDateTime t) {
        QFile f(folder.filePath(name));
        return f.open(QIODevice::NewOnly | QIODevice::WriteOnly) && f.write("dummy") == 5 && f.flush() &&
               f.setFileTime(t, QFileDevice::FileModificationTime);
    };
    REQUIRE(create(alarm + ".jpg", old) && create(alarm + ".mp4", old) && create("normal.jpg", old));
    REQUIRE(create(alarm.left(alarm.size() - 1) + "e.jpg", QDateTime::currentDateTime()));
    auto text = [&] { return w.findChild<QLabel *>("retentionSummary")->text(); };
    REQUIRE(press("retentionPreview") && waitUntil([&] { return text().contains("2 个过期文件"); }));
    REQUIRE(answer("retentionApply", QMessageBox::No) && QFileInfo::exists(folder.filePath(alarm + ".jpg")));
    REQUIRE(answer("retentionApply", QMessageBox::Yes) &&
            !QFileInfo::exists(folder.filePath(alarm + ".jpg")));
    REQUIRE(!QFileInfo::exists(folder.filePath(alarm + ".mp4")) &&
            QFileInfo::exists(folder.filePath("normal.jpg")));
    REQUIRE(QFileInfo::exists(folder.filePath(alarm.left(alarm.size() - 1) + "e.jpg")));
    REQUIRE(w.grab().save(app.arguments()[1] + "/policies.png"));
    auto *alerts = w.findChild<QTableWidget *>("monitorAlarms");
    auto *controller = w.findChild<DevicePage *>();
    REQUIRE(alerts && controller);
    const int before = alerts->rowCount();
    auto *repeat = w.findChild<QTimer *>("alarmRepeatTimer");
    REQUIRE(repeat && !repeat->isActive());
    int played = 0;
    QObject::connect(repeat, &QTimer::timeout, &w, [&] {
        if (repeat->isActive())
            ++played;
    });
    combo("desktop/alarmRepeats")->setCurrentIndex(2);
    combo("desktop/alarmDisplay")->setCurrentIndex(0);
    controller->alarm("127.0.0.1");
    REQUIRE(alerts->rowCount() == before);
    combo("desktop/alarmDisplay")->setCurrentIndex(2);
    controller->alarm("127.0.0.1");
    controller->alarm("127.0.0.1");
    REQUIRE(alerts->rowCount() == before + 1);
    combo("desktop/alarmDisplay")->setCurrentIndex(7);
    controller->alarm("127.0.0.1");
    REQUIRE(alerts->rowCount() == before + 2);
    REQUIRE(repeat->isActive() && waitUntil([&] { return !repeat->isActive(); }, 4500) && played == 3);
    combo("desktop/alarmRepeats")->setCurrentIndex(0);
    combo("desktop/alarmRepeats")->setCurrentIndex(7);
    controller->alarm("127.0.0.1");
    REQUIRE(repeat->isActive() && waitUntil([&] { return played == 4; }));
    combo("desktop/alarmRepeats")->setCurrentIndex(0);
    REQUIRE(!repeat->isActive());
    controller->alarm("127.0.0.1");
    REQUIRE(!repeat->isActive());
    qInfo() << "PASS alarm repeat gate: three plays, no overlap, cancel 100 and mute subsequent alarms";
    QSqlQuery query(store.db);
    REQUIRE(query.exec("SELECT COUNT(*) FROM event WHERE source='127.0.0.1'") && query.next() &&
            query.value(0).toInt() == 6);
    for (const auto &name : QStringList{"desktop/hidePointer", "idleFull"})
        combo(name)->setCurrentIndex(combo(name)->findData(1));
    REQUIRE(press("goto视频监控"));
    w.activateWindow();
    REQUIRE(waitUntil([&] { return w.findChild<QToolButton *>("videoFull")->isChecked(); }, 3300));
    REQUIRE(waitUntil(
        [&] {
            return QApplication::overrideCursor() &&
                   QApplication::overrideCursor()->shape() == Qt::BlankCursor;
        },
        3200));
    QKeyEvent input(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
    QApplication::sendEvent(&w, &input);
    REQUIRE(!QApplication::overrideCursor());
    REQUIRE(press("videoFull") && !w.findChild<QToolButton *>("videoFull")->isChecked());
    w.close();
    qInfo() << "PASS startup preference in temp, layouts, alarm policy, class aliases, idle, loopback IO/QR "
               "capture and reconnect";
    return 0;
}

#include "policies.moc"
