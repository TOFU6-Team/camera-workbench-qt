// UI and export integration checks. Only synthetic rows, loopback addresses and private temporary settings.
#include "desk/Workbench.h"
#include "desk/AlarmQueue.h"
#include "desk/ConsoleStyle.h"
#include "desk/Journal.h"
#include "desk/LogReport.h"
#include "desk/Fleet.h"
#include "desk/DeviceTestPanel.h"
#include "desk/Language.h"
#include "device/DevicePage.h"
#include "video/VideoPage.h"
#include <QPrintPreviewDialog>

#define VERIFY(expr)                                                                                         \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qWarning() << "FAIL" << __LINE__ << #expr;                                                       \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
// Exercise the real stacked monitor tables, including hidden-to-visible transitions.
// Use the display queue for synthetic images, with no network or camera session.
static int timelineCapacity(Workbench &window, Store &store, const QDir &output) {
    auto *device = window.findChild<DevicePage *>();
    auto *queue = window.findChild<AlarmQueue *>();
    auto *messages = window.findChild<QTableWidget *>("monitorMessages");
    auto *alarms = window.findChild<QTableWidget *>("monitorAlarms");
    auto *messageRows = window.findChild<QComboBox *>("desktop/messages");
    auto *alarmRows = window.findChild<QComboBox *>("desktop/alarms");
    VERIFY(device && queue && messages && alarms && messageRows && alarmRows);
    VERIFY(messageRows->currentData().toInt() == 0 && alarmRows->currentData().toInt() == 100);
    auto click = [&](const char *name) {
        auto *button = window.findChild<QAbstractButton *>(name);
        if (!button || !button->isVisible() || !button->isEnabled())
            return false;
        button->click();
        QApplication::processEvents();
        return true;
    };
    auto select = [&](QComboBox *box, int count) {
        if (!click("goto系统设置") || !click("goto基本设置") || !box->isVisible() || !box->isEnabled())
            return false;
        for (auto *parent = box->parentWidget(); parent; parent = parent->parentWidget())
            if (auto *area = qobject_cast<QScrollArea *>(parent)) {
                area->ensureWidgetVisible(box);
                break;
            }
        QKeyEvent home(QEvent::KeyPress, Qt::Key_Home, Qt::NoModifier);
        QApplication::sendEvent(box, &home);
        for (int i = 0; i < box->findData(count); ++i) {
            QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
            QApplication::sendEvent(box, &down);
        }
        return box->currentData().toInt() == count &&
               QSettings().value(box->objectName(), -1).toInt() == count && click("goto视频监控");
    };
    auto countAlarms = [&] {
        QSqlQuery query(store.db);
        return query.exec("SELECT COUNT(*) FROM event WHERE kind='告警'") && query.next()
                   ? query.value(0).toInt()
                   : -1;
    };
    const int before = countAlarms();
    VERIFY(before >= 0);
    int inserted = 0;
    QImage photo(196, 128, QImage::Format_RGB32);
    for (bool alarm : {false, true}) {
        auto *table = alarm ? alarms : messages;
        auto *box = alarm ? alarmRows : messageRows;
        auto *other = alarm ? messages : alarms;
        const char *tab = alarm ? "showAlerts" : "showMessages";
        const int fixed = alarm ? 5 : 3;
        const int otherRows = other->rowCount();
        auto resize = [&](int h) {
            window.resize(1280, h);
            QApplication::processEvents();
            const int rows = alarm ? (table->height() - 9) / 130
                                   : (table->height() - 29) / table->verticalHeader()->defaultSectionSize();
            return qMax(1, rows);
        };
        int sequence = 0;
        auto text = [&](int n) { return QString("capacity-%1-%2").arg(alarm).arg(n); };
        auto matches = [&](int expected) {
            if (table->rowCount() != expected)
                return false;
            for (int i = 0; i < expected; ++i) {
                auto *item = table->item(i, 1);
                if (!item || item->text() != text(sequence - i) ||
                    (alarm && (item->icon().isNull() || table->rowHeight(i) != 130)))
                    return false;
            }
            return true;
        };
        auto fill = [&](int expected) {
            for (int i = 0; i < expected + 2; ++i) {
                const auto latest = text(++sequence);
                if (!alarm) {
                    device->activity(latest);
                    continue;
                }
                const auto id = store.alarm("127.0.0.1", 1);
                if (!id)
                    return false;
                ++inserted;
                photo.fill(QColor::fromHsv(sequence * 29 % 360, 150, 200));
                queue->append(latest, id, 1, "127.0.0.1", photo);
                QElapsedTimer wait;
                wait.start();
                while (wait.elapsed() < 1500 &&
                       (!table->item(0, 0) || table->item(0, 0)->data(Qt::UserRole).toLongLong() != id)) {
                    QApplication::processEvents(QEventLoop::AllEvents, 10);
                    QThread::msleep(1);
                }
                if (!table->item(0, 0) || table->item(0, 0)->data(Qt::UserRole).toLongLong() != id)
                    return false;
            }
            return matches(expected);
        };
        VERIFY(select(box, fixed) && click(tab) && table->isVisible());
        resize(640);
        VERIFY(fill(fixed));
        resize(1460);
        VERIFY(matches(fixed) && other->rowCount() == otherRows);
        VERIFY(select(box, 0) && click(tab) && table->isVisible());
        const int tall = resize(1460);
        VERIFY(fill(tall));
        const int shortRows = resize(640);
        VERIFY(shortRows < tall && matches(shortRows));
        VERIFY(resize(1460) == tall && fill(tall));
        QApplication::processEvents();
        VERIFY(table->rowViewportPosition(0) >= 0 &&
               table->rowViewportPosition(tall - 1) < table->viewport()->height());
        VERIFY(table->grab().save(output.filePath(alarm ? "alarm-auto.png" : "message-auto.png")));
        VERIFY(click(alarm ? "showMessages" : "showAlerts") && !table->isVisible());
        resize(640);
        VERIFY(click(tab) && table->isVisible() && matches(shortRows) && fill(shortRows));
        VERIFY(select(box, fixed) && click(tab) && fill(fixed));
        VERIFY(other->rowCount() == otherRows && QSettings().value(box->objectName()).toInt() == fixed);
        qInfo() << "PASS real monitor capacity" << table->objectName() << "tall/short/fixed" << tall
                << shortRows << fixed;
    }
    VERIFY(countAlarms() == before + inserted);
    return 0;
}

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    {
        QTemporaryDir session;
        VERIFY(session.isValid());
        QString name;
        {
            Store transient(session.filePath("practice.sqlite"));
            VERIFY(transient.error.isEmpty());
            name = transient.db.connectionName();
            VERIFY(QSqlDatabase::contains(name));
        }
        VERIFY(!QSqlDatabase::contains(name));
        VERIFY(session.remove());
    }
    app.setStyle(QStyleFactory::create("Fusion"));
    QTemporaryDir temp;
    VERIFY(argc == 2 && temp.isValid());
    QDir output(app.arguments().at(1));
    VERIFY(output.mkpath("."));
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("DesktopReview");
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, temp.filePath("system"));
    // Preserve larger limits saved by earlier versions and exercise scrolling past 30 rows.
    QSettings().setValue("desktop/alarms", 100);
    console::theme();
    Store store(temp.filePath("desktop.sqlite"));
    VERIFY(store.error.isEmpty());
    Profile item;
#ifdef Q_OS_WIN
    {
        DeviceTestPanel empty(store);
        auto *begin = empty.findChild<QPushButton *>("deviceTestStart");
        auto *list = empty.findChild<QTableWidget *>("deviceTestDevices");
        VERIFY(begin && list && !begin->isEnabled() && list->rowCount() == 0);
    }
#endif
    item.ip = "127.0.0.1";
    item.name = "测试相机";
    item.kind = "IPC";
    item.group = "测试分组";
    VERIFY(store.save(item));
    item = store.profiles().first();
    {
        auto valid = item.toJson();
        valid["name"] = "第二台";
        for (const auto &key : QStringList{"control", "data", "lat", "lon", "located", "type"}) {
            auto invalid = item.toJson();
            invalid["name"] = "格式有误";
            invalid["located"] = true;
            if (key == "lat" || key == "lon")
                invalid.remove(key);
            else if (key == "type")
                invalid[key] = 42;
            else
                invalid[key] = "invalid";
            VERIFY(!store.importProfiles({valid, invalid}) && store.profiles().size() == 1 &&
                   store.error.contains(key));
        }
    }
    Workbench window(store, 0, true);
    window.show();
    app.processEvents();
#ifdef Q_OS_WIN
    {
        auto use = [&](const char *name) {
            auto *button = window.findChild<QPushButton *>(name);
            if (!button || !button->isVisible() || !button->isEnabled())
                return false;
            button->click();
            app.processEvents();
            return true;
        };
        VERIFY(use("showDeviceTest"));
        auto *dialog = window.findChild<QDialog *>("deviceTestWindow");
        auto *devices = window.findChild<QTableWidget *>("deviceTestDevices");
        auto *steps = window.findChild<QTableWidget *>("deviceTestItems");
        auto *summary = window.findChild<QTableWidget *>("deviceTestSummary");
        auto *records = window.findChild<QTableWidget *>("deviceTestLog");
        auto *progress = window.findChild<QProgressBar *>("deviceTestProgress");
        auto *start = window.findChild<QPushButton *>("deviceTestStart");
        auto *status = window.findChild<QLabel *>("deviceTestStatus");
        auto *notice = window.findChild<QLabel *>("deviceTestNotice");
        VERIFY(dialog && devices && steps && summary && records && progress && devices->rowCount() == 1 &&
               steps->rowCount() == 10 && !records->rowCount() && !summary->rowCount());
        VERIFY(start && status && notice && notice->text().contains("不会连接设备或发送指令") &&
               !dialog->findChild<QPushButton *>("deviceTestSimulate"));
        const QStringList names{"初始化", "上", "下", "左", "右", "变焦 +", "变焦 -", "聚焦 +", "聚焦 -",
                                "预置位 100"};
        for (int i = 0; i < names.size(); ++i) {
            auto *number = steps->item(i, 0);
            VERIFY(number && number->text().toInt() == i + 1 && number->checkState() == Qt::Checked &&
                   number->flags().testFlag(Qt::ItemIsUserCheckable) &&
                   steps->item(i, 1)->text() == names[i] && steps->item(i, 2)->text() == "待检" &&
                   steps->item(i, 3)->text() == "—");
        }
        VERIFY(progress->maximum() == 10 && !progress->value());
        VERIFY(use("deviceTestRefresh") && use("deviceTestStart") && !devices->isEnabled());
        for (int i = 0; i < names.size(); ++i) {
            VERIFY(!steps->item(i, 0)->flags().testFlag(Qt::ItemIsUserCheckable) &&
                   steps->item(i, 2)->text() == "待记录" && status->text().endsWith(names[i]));
            VERIFY(use(i == 1 ? "deviceTestFail" : i == 2 ? "deviceTestUnknown" : "deviceTestPass"));
            VERIFY(progress->value() == i + 1 && records->item(i + 1, 2)->text() == names[i] &&
                   steps->item(i, 2)->text() == "已记录" &&
                   steps->item(i, 3)->text() == (i == 1 ? "异常" : i == 2 ? "未确认" : "正常"));
        }
        VERIFY(progress->value() == 10 && records->rowCount() == 11 && summary->rowCount() == 1 &&
               summary->item(0, 1)->text() == "异常" && summary->item(0, 2)->text() == "8" &&
               summary->item(0, 3)->text() == "2" && summary->item(0, 4)->text() == "1" &&
               summary->item(0, 5)->text() == "0");
        const auto normalSize = dialog->size();
        dialog->resize(640, 440);
        app.processEvents();
        auto toggle = [&](int row) {
            steps->setCurrentCell(row, 0);
            steps->setFocus();
            QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, " ");
            QApplication::sendEvent(steps, &space);
            app.processEvents();
        };
        for (int row = 0; row < names.size(); ++row) {
            toggle(row);
            VERIFY(steps->item(row, 0)->checkState() == Qt::Unchecked &&
                   steps->item(row, 2)->text() == "未勾选" && steps->item(row, 3)->text() == "—");
        }
        VERIFY(!start->isEnabled() && !progress->value() && progress->text() == "已记录 0 / 0");
        for (int row : {0, 5, 7, 8, 9})
            toggle(row);
        VERIFY(use("deviceTestRefresh") && progress->maximum() == 5 && !progress->value() &&
               records->rowCount() == 11 && steps->item(9, 2)->text() == "待检");
        VERIFY(use("deviceTestStart") && use("deviceTestPass") && use("deviceTestStop"));
        VERIFY(devices->isEnabled() && summary->rowCount() == 2 && summary->item(1, 5)->text() == "4" &&
               progress->value() == 1 && steps->item(1, 2)->text() == "未勾选" &&
               steps->item(5, 2)->text() == "未完成" && records->rowCount() == 14);
        VERIFY(use("deviceTestStart") && !progress->value() && steps->item(0, 3)->text() == "—" &&
               use("deviceTestPass") && use("deviceTestFail") && use("deviceTestUnknown") &&
               use("deviceTestFail"));
        VERIFY(progress->value() == 4 && steps->item(9, 2)->text() == "待记录" &&
               status->text().contains("第 10 项") &&
               steps->viewport()->rect().intersects(steps->visualItemRect(steps->item(9, 1))));
        VERIFY(use("deviceTestPass") && progress->value() == 5 && records->rowCount() == 20 &&
               summary->rowCount() == 3 && summary->item(2, 1)->text() == "异常" &&
               summary->item(2, 2)->text() == "2" && summary->item(2, 3)->text() == "6, 9" &&
               summary->item(2, 4)->text() == "1" && summary->item(2, 5)->text() == "0" &&
               records->item(19, 2)->text() == "预置位 100" && records->item(19, 3)->text() == "5 / 5 · 正常");
        dialog->resize(normalSize);
        app.processEvents();
        VERIFY(dialog->grab().save(output.filePath("device-checklist.png")));
        dialog->close();
        VERIFY(use("showDeviceTest") && dialog->isVisible() && records->rowCount() == 20 &&
               steps->item(1, 0)->checkState() == Qt::Unchecked && progress->value() == 5);
        VERIFY(use("deviceTestStart") && use("deviceTestPass"));
        auto changed = item;
        changed.ipcType = "Littro-IPC";
        VERIFY(store.save(changed));
        VERIFY(devices->isEnabled() && !progress->value() && summary->item(3, 1)->text() == "已停止" &&
               summary->item(3, 2)->text() == "1" && summary->item(3, 5)->text() == "4" &&
               !use("deviceTestPass") && steps->item(0, 3)->text() == "—");
        {
            Store peer(store.db.databaseName());
            changed.main = "rtsp://127.0.0.1/test-primary";
            VERIFY(peer.error.isEmpty() && peer.save(changed) && use("deviceTestStart"));
            VERIFY(devices->isEnabled() && summary->rowCount() == 4 && status->text().contains("重新选择"));
            VERIFY(use("deviceTestStart") && use("deviceTestPass"));
            changed.sub = "rtsp://127.0.0.1/test-secondary";
            VERIFY(peer.save(changed) && use("deviceTestFail"));
            VERIFY(devices->isEnabled() && !progress->value() && summary->item(4, 1)->text() == "已停止" &&
                   summary->item(4, 2)->text() == "1" && summary->item(4, 5)->text() == "4" &&
                   records->item(records->rowCount() - 1, 2)->text() == "停止测试");
        }
        VERIFY(store.save(item) && summary->rowCount() == 5 && summary->item(2, 1)->text() == "异常");
        {
            auto other = item;
            other.id = 0;
            other.name = "临时档案";
            other.ip = "127.0.0.2";
            VERIFY(store.save(other) && devices->rowCount() == 2);
            const int row = devices->item(0, 0)->text() == other.name ? 0 : 1;
            devices->selectRow(row);
            Store peer(store.db.databaseName());
            VERIFY(peer.remove(devices->item(row, 0)->data(Qt::UserRole).toInt()));
            VERIFY(use("deviceTestStart") && !start->isEnabled() && devices->rowCount() == 1 &&
                   devices->selectionModel()->selectedRows().isEmpty() && summary->rowCount() == 5);
            VERIFY(use("deviceTestRefresh") && !start->isEnabled());
            devices->selectRow(0);
            VERIFY(start->isEnabled());
        }
        qInfo() << "PASS checklist rejects changed type and external stream edits without mixing results";
        dialog->close();
        qInfo() << "PASS manual device checklist, empty store, verdicts, stop and reopen";
        qInfo() << "PASS Windows 10 manual device checks, 5 selected, original IDs, progress and restart";
    }
#endif
    auto open = [&](const QString &name) {
        auto *b = window.findChild<QToolButton *>("goto" + name);
        if (!b)
            return false;
        b->click();
        app.processEvents();
        return true;
    };
    auto *logs = window.findChild<Journal *>("journalLogs");
    auto *events = window.findChild<Journal *>("journalEvents");
    auto *device = window.findChild<DevicePage *>();
    auto *alerts = window.findChild<QTableWidget *>("monitorAlarms");
    VERIFY(logs && events && device && alerts);
    for (int i = 0; i < 63; ++i)
        store.log("系统", QString("审查记录 %1  窗口切换与连接状态").arg(i, 2, 10, QChar('0')), "127.0.0.1");
    store.log("系统", "=SUM(1,2)", "127.0.0.1");
    store.log("系统",
              QString("中文长日志\\n\"换行\"，& < > ").replace("\\n", "\n") +
                  QString("长文本复核 ").repeated(92),
              "127.0.0.1");
    VERIFY(open("日志查询"));
    auto *table = logs->findChild<QTableWidget *>("journalTable");
    auto *search = logs->findChild<QLineEdit *>("journalFilter");
    auto *position = logs->findChild<QLabel *>("journalPosition");
    auto *filter = logs->findChild<QPushButton *>("journalQuery");
    auto *dest = logs->findChild<QSpinBox *>("journalDestination");
    VERIFY(table && search && position && filter && dest);
    auto *moreLogs = logs->findChild<QToolButton *>("journalMore");
    VERIFY(moreLogs && moreLogs->isVisible() && !search->isVisible());
    moreLogs->click();
    app.processEvents();
    VERIFY(search->isVisible());
    search->setText("审查记录");
    filter->click();
    VERIFY(table->rowCount() == 28 && position->text().contains("63") && dest->maximum() == 3);
    logs->findChild<QPushButton *>("journalNext")->click();
    VERIFY(dest->value() == 2 && table->item(0, 3)->text().contains("记录 34"));
    logs->findChild<QPushButton *>("journalPrevious")->click();
    VERIFY(dest->value() == 1 && table->item(0, 3)->text().contains("记录 62"));
    logs->findChild<QPushButton *>("journalLast")->click();
    VERIFY(dest->value() == 3 && table->rowCount() == 7);
    logs->findChild<QPushButton *>("journalFirst")->click();
    VERIFY(dest->value() == 1 && table->rowCount() == 28);
    dest->setValue(3);
    logs->findChild<QPushButton *>("journalJump")->click();
    VERIFY(table->rowCount() == 7 && table->item(6, 3)->text().contains("记录 00"));
    VERIFY(logs->saveCsv(output.filePath("page3.csv")));
    QFile file(output.filePath("page3.csv"));
    VERIFY(file.open(QIODevice::ReadOnly) && file.readAll().count("审查记录") == 63);
    search->setText("审查记录 02");
    filter->click();
    VERIFY(table->rowCount() == 1 && dest->maximum() == 1);
    auto *erase = logs->findChild<QPushButton *>("journalClear");
    auto answer = [&](QMessageBox::StandardButton value) {
        QTimer::singleShot(20, &window, [&store, value] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                if (value == QMessageBox::Yes)
                    store.log("系统", "审查记录 02 对话框显示后新增");
                box->button(value)->click();
            }
        });
        erase->click();
    };
    answer(QMessageBox::No);
    filter->click();
    VERIFY(table->rowCount() == 1);
    answer(QMessageBox::Yes);
    VERIFY(table->rowCount() == 1 && table->item(0, 3)->text().contains("新增"));
    erase = logs->findChild<QPushButton *>("journalDelete");
    table->setCurrentCell(0, 0);
    table->selectRow(0);
    answer(QMessageBox::No);
    VERIFY(table->rowCount() == 1);
    const auto removed = table->item(0, 0)->data(Qt::UserRole).toLongLong();
    answer(QMessageBox::Yes);
    VERIFY(removed > 0 && table->rowCount() == 1 &&
           table->item(0, 0)->data(Qt::UserRole).toLongLong() > removed);
    logs->findChild<QCheckBox *>("useFrom")->click();
    VERIFY(logs->findChild<QCheckBox *>("useUntil")->isChecked());
    logs->findChild<QCheckBox *>("useUntil")->click();
    VERIFY(!logs->findChild<QCheckBox *>("useFrom")->isChecked());
    logs->findChild<QCheckBox *>("useUntil")->click();
    VERIFY(logs->findChild<QDateEdit *>("periodFrom")->isEnabled() &&
           logs->findChild<QDateEdit *>("periodUntil")->isEnabled());
    logs->findChild<QDateEdit *>("periodFrom")
        ->setDate(logs->findChild<QDateEdit *>("periodUntil")->date().addDays(1));
#ifdef Q_OS_WIN
    VERIFY(table->rowCount() > 0 && !logs->saveCsv(output.filePath("pending.csv")));
    logs->findChild<QPushButton *>("journalQuery")->click();
#endif
    VERIFY(table->rowCount() == 0 && !logs->saveCsv(output.filePath("invalid.csv")));
    logs->findChild<QPushButton *>("journalReset")->click();
    VERIFY(table->rowCount() == 28 &&
           logs->findChild<QDateEdit *>("periodFrom")->date() <= QDate::currentDate());
    auto *format = logs->findChild<QComboBox *>("journalOutputMode");
    VERIFY(format);
    format->setCurrentIndex(1);
    search->setText("审查记录 03");
    filter->click();
    moreLogs->click();
    VERIFY(moreLogs->text().contains("已应用") && table->rowCount() == 1);
    moreLogs->click();
    logs->findChild<QPushButton *>("journalReset")->click();
    moreLogs->click();
    VERIFY(search->text().isEmpty() && table->rowCount() == 28 && format->currentIndex() == 1 &&
           moreLogs->text().contains("完整明细") && !moreLogs->text().contains("已应用"));
    moreLogs->click();
    format->setCurrentIndex(0);
    auto records = [&] {
        return QSqlQuery("SELECT id,stamp,module,source,note FROM diary ORDER BY id", store.db);
    };
    VERIFY(LogReport::pdf(output.filePath("logs.pdf"), records()));
    VERIFY(LogReport::excel(output.filePath("logs.xlsx"), records()));
    VERIFY(open("视频监控"));
    auto *display = window.findChild<QComboBox *>("desktop/alarmDisplay");
    VERIFY(display && display->findData(-1) >= 0);
    display->setCurrentIndex(display->findData(-1));
    for (int i = 0; i < 36; ++i)
        device->alarm("127.0.0.1");
    VERIFY(alerts->rowCount() >= 36 && alerts->item(33, 0));
    const auto expected = alerts->item(33, 0)->data(Qt::UserRole).toLongLong();
    VERIFY(expected > 0);
    events->findChild<QLineEdit *>("journalFilter")->setText("no such camera");
    alerts->cellDoubleClicked(33, 1);
    auto *alarmRows = events->findChild<QTableWidget *>("journalTable");
    auto *ack = events->findChild<QPushButton *>("acknowledgeAlarm");
    VERIFY(alarmRows->currentRow() >= 0 &&
           alarmRows->item(alarmRows->currentRow(), 0)->data(Qt::UserRole).toLongLong() == expected &&
           ack->isEnabled());
    VERIFY(alarmRows->isColumnHidden(2) && alarmRows->horizontalHeaderItem(3)->text() == "告警内容");
    ack->click();
    VERIFY(!ack->isEnabled());
    QSqlQuery confirmed("SELECT id FROM event WHERE ack=1", store.db);
    VERIFY(confirmed.next() && confirmed.value(0).toLongLong() == expected && !confirmed.next());
    {
        // An alarm previously changed the date, source and current page.
#ifdef Q_OS_WIN
        // Verify the operator can restore the original table/export workflow
        // from the new dashboard default. Dashboard reports are covered in policies.
        VERIFY(open("系统设置") && open("基本设置"));
        auto *charts = window.findChild<QCheckBox *>("ckEnableDashboard");
        VERIFY(charts && charts->isVisible() && charts->isChecked());
        charts->click();
        VERIFY(!QSettings().value("desktop/dashboard").toBool());
#endif
        VERIFY(open("视频回放"));
        auto *entry = window.findChild<QToolButton *>("playbackStats");
        VERIFY(entry && entry->isVisible() && entry->isEnabled());
        entry->click();
        app.processEvents();
        auto *kind = events->findChild<QComboBox *>("journalCategory");
        auto *source = events->findChild<QLineEdit *>("journalFilter");
        auto button = [&](QString id) { return events->findChild<QPushButton *>(id); };
        auto *start = events->findChild<QDateEdit *>("periodFrom");
        VERIFY(events->isVisible() && kind->currentText() == "统计" && source->text().isEmpty());
        VERIFY(start->date() == QDate::currentDate().addDays(-1));
        VERIFY(!alarmRows->rowCount() && !button("eventCsv")->isEnabled());
        for (auto id : {"statisticsPrint", "statisticsPdf", "statisticsXlsx"})
            VERIFY(button(id)->isVisible() && !button(id)->isEnabled());
        QSettings().setValue("stats/label161", "测试别名");
        QJsonObject sample{{"ControlType", "AIInfo"},
                           {"WorkMode", 1},
                           {"ObjectCount", 2},
                           {"Object", QJsonObject{{"0", QJsonObject{{"Class", 161}, {"Count", 3}}},
                                                  {"1", QJsonObject{{"Class", 164}, {"Count", 5}}}}}};
        for (int n = 0; n < 31; ++n)
            VERIFY(store.ingest("127.0.0.1", sample));
        VERIFY(store.ingest("127.0.0.2", sample));
        source->setText("127.0.0.1");
        button("eventQuery")->click();
        VERIFY(alarmRows->rowCount() == 28 && alarmRows->item(0, 3)->text().contains("161 测试别名"));
        button("eventLast")->click();
        VERIFY(alarmRows->rowCount() == 3);
        auto exportFile = [&](QString id, QString file) {
            auto *b = button(id);
            if (!b || !b->isVisible() || !b->isEnabled())
                return QByteArray{};
            QObject guard;
            QTimer::singleShot(100, &guard, [&] {
                if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    dialog->setDirectory(temp.path());
                    dialog->selectFile(temp.filePath(file));
                    if (auto *name = dialog->findChild<QLineEdit *>("fileNameEdit"))
                        name->setText(file);
                    if (dialog->selectedFiles().value(0) == temp.filePath(file))
                        static_cast<QDialog *>(dialog)->accept();
                    if (dialog->isVisible())
                        dialog->reject();
                }
            });
            b->click();
            QFile f(temp.filePath(file));
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
        };
        const auto excel = exportFile("statisticsXlsx", "counts.xlsx");
        VERIFY(excel.startsWith("PK") && excel.contains("161 测试别名") && excel.contains("127.0.0.1") &&
               !excel.contains("127.0.0.2") && excel.contains(">93</t>") && excel.contains(">155</t>"));
        VERIFY(exportFile("statisticsPdf", "counts.pdf").startsWith("%PDF-"));
        VERIFY(exportFile("eventCsv", "counts.csv").count("AIInfo") == 31);
        bool previewed = false;
        QObject guard;
        QTimer::singleShot(180, &guard, [&] {
            if (auto *preview = qobject_cast<QPrintPreviewDialog *>(QApplication::activeModalWidget())) {
                previewed = preview->windowTitle().contains("目标统计");
                preview->reject();
            }
        });
        button("statisticsPrint")->click();
        VERIFY(previewed);
        start->setDate(QDate::currentDate().addDays(1));
        VERIFY(!button("statisticsPdf")->isEnabled() && !button("eventCsv")->isEnabled());
        events->showStatistics();
        VERIFY(alarmRows->rowCount() == 28 && button("statisticsXlsx")->isEnabled());
        kind->setCurrentText("逐帧");
        VERIFY(!button("statisticsPrint")->isVisible() && button("eventCsv")->isEnabled());
        QSettings().remove("stats/label161");
#ifdef Q_OS_WIN
        charts->click();
        VERIFY(charts->isChecked() && QSettings().value("desktop/dashboard").toBool());
#endif
    }
    // Logical screen bounds at 1366x768 (200%, 150%) and 1920x1080 (200%).
    for (auto size : {QSize(683, 384), QSize(911, 512), QSize(960, 540)}) {
        window.resize(size);
        for (auto name : {"视频监控", "视频回放", "系统设置", "视频监控"}) {
            VERIFY(open(name));
            app.processEvents();
            VERIFY(window.width() <= size.width() && window.height() <= size.height());
            auto *stop = window.findChild<QPushButton *>("stopAll");
            VERIFY(stop && stop->isVisible() && !stop->visibleRegion().isEmpty());
            if (QString(name) == "视频回放") {
                auto *bar = window.findChild<QWidget *>("playbackProgress");
                VERIFY(bar && bar->isVisible());
                for (auto *parent = bar->parentWidget(); parent; parent = parent->parentWidget())
                    if (auto *area = qobject_cast<QScrollArea *>(parent))
                        area->ensureWidgetVisible(bar);
                app.processEvents();
                VERIFY(!bar->visibleRegion().isEmpty());
            }
        }
    }
    for (auto size : {QSize(1024, 640), QSize(1280, 720), QSize(1440, 822)}) {
        window.resize(size);
        VERIFY(open("视频监控"));
        const int monitorWidth = window.width();
        VERIFY(open("视频回放"));
        const int playbackWidth = window.width();
        VERIFY(open("视频监控") && window.width() <= qMax(monitorWidth, playbackWidth));
        auto *stop = window.findChild<QPushButton *>("stopAll");
        VERIFY(stop && stop->isVisible() && window.rect().contains(stop->mapTo(&window, stop->rect().center())));
        for (auto name : QStringList{"视频监控", "视频回放", "电子地图", "日志查询", "系统设置", "设备参数",
                                     "ONVIF", "目标与告警", "本地识别", "48M 管理"}) {
            VERIFY(open(name));
            app.processEvents();
            qInfo() << name << size << window.size();
            VERIFY(window.grab().save(output.filePath(QString("%1-%2.png").arg(size.width()).arg(name))));
        }
    }
    auto *video = window.findChild<VideoPage *>();
    VERIFY(open("视频监控"));
    video->fullscreenRequested(true);
    app.processEvents();
    VERIFY(!window.statusBar()->isVisible());
    VERIFY(open("视频回放"));
    app.processEvents();
    VERIFY(window.statusBar()->isVisible());
    auto *lookup = window.findChild<QLineEdit *>("deviceSearch");
    VERIFY(lookup && open("视频监控"));
    bool found = false;
    auto searchNow = [&](QString text) {
        lookup->setText(text);
        bool opened = false;
        QObject ctx;
        QTimer::singleShot(30, &ctx, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                opened = true;
                auto *name = dialog->findChild<QLineEdit *>("accessName");
                found = name && name->text() == item.name;
                dialog->reject();
            }
        });
        lookup->returnPressed();
        return opened;
    };
    VERIFY(searchNow("测试相机") && found);
    Profile second = item;
    second.id = 0;
    second.kind = "NVR";
    second.name = "同地址录像机";
    second.control = 18888;
    VERIFY(store.save(second));
    VERIFY(!searchNow(item.ip) && window.statusBar()->currentMessage().contains("多个档案"));
    lookup->clear();
    VERIFY(open("系统设置") && open("摄像机管理"));
    auto *list = window.findChild<QTreeWidget *>("fleetTree");
    auto *name = window.findChild<QLineEdit *>("fleetName");
    auto *remove = window.findChild<QPushButton *>("fleetRemove");
    auto *typeFilter = window.findChild<QComboBox *>("fleetFilter");
    auto *kind = window.findChild<QComboBox *>("fleetKind");
    VERIFY(list && remove && name && typeFilter && kind);
    typeFilter->setCurrentIndex(typeFilter->findData("IPC"));
    VERIFY(list->topLevelItemCount() == 1 && list->topLevelItem(0)->childCount() == 1);
    list->setCurrentItem(list->topLevelItem(0)->child(0));
    VERIFY(name->text() == item.name && remove->isEnabled());
    item.name = "已修改的名称";
    VERIFY(store.save(item) && name->text() == item.name);
    typeFilter->setCurrentIndex(typeFilter->findData("NVR"));
    VERIFY(!remove->isEnabled() && list->topLevelItem(0)->child(0)->text(0) == second.name);
    window.findChild<QPushButton *>("fleetNew")->click();
    VERIFY(kind->currentText() == "NVR");
    typeFilter->setCurrentIndex(typeFilter->findData("IPC"));
    VERIFY(kind->currentText() == "IPC");
    typeFilter->setCurrentIndex(typeFilter->findData("NVR"));
    typeFilter->setCurrentIndex(0);
    VERIFY(kind->currentText() == "IPC");
    for (const auto &other : store.profiles())
        if (other.kind == "NVR")
            VERIFY(store.remove(other.id));
    window.findChild<QPushButton *>("stopAll")->click();
    VERIFY(window.findChild<QLabel *>("currentSession")->text() == "未连接设备");
    QSettings cfg;
    auto previous = Access::from(store, item);
    cfg.setValue("access/start", previous.identity());
    cfg.setValue("access/profile-" + QString::number(item.id) + "/auth", true);
    VERIFY(store.remove(item.id));
    item.id = 0;
    item.kind = "NVR";
    item.name = "测试录像机";
    VERIFY(store.save(item));
    auto fresh = Access::from(store, store.profiles().first());
    VERIFY(!fresh.startup && !fresh.needsLogin() && !fresh.control && !fresh.data && fresh.video);
    VERIFY(timelineCapacity(window, store, output) == 0);
#ifdef Q_OS_WIN
    auto *details = window.findChild<QLabel *>("clockDetails");
    VERIFY(details);
    const QRegularExpression usage(R"(^CPU (100|[0-9]{1,2})%   MEM (100|[0-9]{1,2})%$)");
    QElapsedTimer waitForClock;
    waitForClock.start();
    while (!usage.match(details->text()).hasMatch() && waitForClock.elapsed() < 3000) {
        QEventLoop loop;
        QTimer::singleShot(50, &loop, &QEventLoop::quit);
        loop.exec();
    }
    VERIFY(usage.match(details->text()).hasMatch());
    qInfo() << "PASS Windows system usage" << details->text();
#endif
    window.close();
#ifdef Q_OS_WIN
    // Language installation lasts for the process. Check the factory captions last.
    cfg.setValue("desktop/language", 1);
    ui::installLanguage();
    DeviceTestPanel english(store);
    english.resize(640, 440);
    english.show();
    app.processEvents();
    auto *englishItems = english.findChild<QTableWidget *>("deviceTestItems");
    const QStringList captions{"Initialize", "Up", "Down", "Left", "Right", "Zoom +", "Zoom -",
                               "Focus +", "Focus -", "Preset 100"};
    VERIFY(englishItems && englishItems->rowCount() == captions.size());
    for (int i = 0; i < captions.size(); ++i)
        VERIFY(englishItems->item(i, 1)->text() == captions[i] &&
               englishItems->item(i, 2)->text() == "Pending" &&
               englishItems->item(i, 0)->checkState() == Qt::Checked);
    english.close();
    qInfo() << "PASS Windows manual checklist English order and Pending defaults";
#endif
    qInfo() << "PASS desktop, journal pagination, reports, deletion scope, precise alarm acknowledgement and "
               "profile removal";
    return 0;
}
