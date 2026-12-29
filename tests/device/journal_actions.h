#pragma once
#include "desk/Journal.h"
#include "tofu/TofuPage.h"
#include "tofu/Stream.h"
#include <QTcpServer>
#include <QTcpSocket>

#ifdef Q_OS_WIN
// Windows TVMS, 28 rows per page. The client's own startup line contributes to
// both counts but only DemoRow IDs are present in the accessibility trace.
static bool checkWindowsJournalViews(const QString &root) {
#define EXPECT_JOURNAL(expr)                                                                                 \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Windows journal" << __LINE__ << #expr;                                           \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)
    Store store(QDir(root).filePath("windows-journal.sqlite"));
    EXPECT_JOURNAL(store.error.isEmpty());
    const auto today = QDate::currentDate();
    const QStringList times{"00:00:00", "01:02:03", "23:59:59", "12:00:00"};
    const QStringList types{"运行日志", "设备日志", "报警日志", "用户操作"};
    const auto note = [](int id) {
        return id == 85 ? QStringLiteral("Startup") : QString("DemoRow-%1").arg(id, 3, 10, QChar('0'));
    };
    QSqlQuery sql(store.db);
    EXPECT_JOURNAL(sql.prepare("INSERT INTO diary(id,stamp,module,source,note,channel,operator_name) "
                               "VALUES(?,?,?,'lab',?,?,'Operator')"));
    for (int id = 1; id <= 85; ++id) {
        const auto day = today.addDays(((id - 1) / 4) % 4 - 1);
        sql.bindValue(0, id);
        sql.bindValue(1, id == 85 ? QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss")
                                  : day.toString(Qt::ISODate) + " " + times[(id / 8) % 4]);
        sql.bindValue(2, types[id == 85 ? 3 : (id - 1) % 4]);
        sql.bindValue(3, note(id));
        sql.bindValue(4, id == 85 ? 0 : (id - 1) % 10 + 1);
        EXPECT_JOURNAL(sql.exec());
    }
    sql.finish();
    Journal logs(store, true);
    logs.resize(1320, 810);
    logs.show();
    QApplication::processEvents();
    auto *rows = logs.findChild<QTableWidget *>("journalTable");
    auto *position = logs.findChild<QLabel *>("journalPosition");
    auto *dest = logs.findChild<QSpinBox *>("journalDestination");
    auto *type = logs.findChild<QComboBox *>("cboxLogType");
    auto *byType = logs.findChild<QCheckBox *>("ckLogType");
    auto *start = logs.findChild<QCheckBox *>("useFrom");
    auto *end = logs.findChild<QCheckBox *>("useUntil");
    auto *from = logs.findChild<QDateEdit *>("periodFrom");
    auto *until = logs.findChild<QDateEdit *>("periodUntil");
    auto *query = logs.findChild<QPushButton *>("journalQuery");
    auto *next = logs.findChild<QPushButton *>("journalNext");
    auto *last = logs.findChild<QPushButton *>("journalLast");
    auto *third = logs.findChild<QAbstractButton *>("journalPage3");
    EXPECT_JOURNAL(rows && position && dest && type && byType && start && end && from && until && query &&
                   next && last && third);
    EXPECT_JOURNAL(!byType->isChecked() && type->currentIndex() == 0 && !start->isChecked() &&
                   !end->isChecked() && from->date() == today && until->date() == today.addDays(1));
    auto descending = [](int high, int low, int step = 1) {
        QList<int> ids;
        for (int id = high; id >= low; id -= step)
            ids << id;
        return ids;
    };
    int states = 0;
    auto snapshot = [&](const QString &key, int page, int total, const QList<int> &expected,
                        bool pending = false) {
        const int pages = (total + 27) / 28;
        EXPECT_JOURNAL(dest->value() == page && dest->maximum() == pages && query->isEnabled());
        const auto numbers = position->text().split(QRegularExpression("[^0-9]+"), Qt::SkipEmptyParts);
        EXPECT_JOURNAL((numbers.size() == 3 || (numbers.size() == 4 && numbers[1] == "28")) &&
                       numbers.first().toInt() == page && numbers.at(numbers.size() - 2).toInt() == pages &&
                       numbers.last().toInt() == total);
        EXPECT_JOURNAL(next->isEnabled() == (page < pages) && last->isEnabled() == (page < pages));
        for (int n = 1; n <= pages; ++n) {
            auto *number = logs.findChild<QPushButton *>(QString("journalPage%1").arg(n));
            EXPECT_JOURNAL(number && number->isVisible() && number->text().toInt() == n &&
                           number->isChecked() == (n == page));
        }
        for (auto id : {"journalCsv", "journalPdf", "journalXlsx", "journalPrint", "journalDelete",
                        "journalClear"}) {
            auto *button = logs.findChild<QPushButton *>(id);
            EXPECT_JOURNAL(button && button->isEnabled() == !pending);
        }
        EXPECT_JOURNAL(rows->rowCount() == expected.size());
        QJsonArray ids;
        for (int row = 0; row < rows->rowCount(); ++row) {
            const auto *entry = rows->item(row, 0);
            const auto *text = rows->item(row, 3);
            const auto *category = rows->item(row, 5);
            const int id = expected[row];
            EXPECT_JOURNAL(entry && entry->data(Qt::UserRole).toInt() == id && text &&
                           text->text() == note(id) && category &&
                           category->text() == types[id == 85 ? 3 : (id - 1) % 4]);
            if (id != 85)
                ids.append(entry->data(Qt::UserRole).toInt());
        }
        qInfo().noquote() << "TVMS journal"
                          << QJsonDocument(QJsonArray{key, page, total, ids}).toJson(QJsonDocument::Compact);
        ++states;
        return true;
    };
    const auto general = descending(81, 1, 4), device = descending(82, 2, 4), alarm = descending(83, 3, 4);
    const QList<int> generalDates{73, 69, 57, 53, 41, 37, 25, 21, 9, 5};
    const QList<int> deviceDates{74, 70, 58, 54, 42, 38, 26, 22, 10, 6};
    query->click();
    EXPECT_JOURNAL(snapshot("page1", 1, 85, descending(85, 58)));
    next->click();
    EXPECT_JOURNAL(snapshot("page2", 2, 85, descending(57, 30)));
    next->click();
    EXPECT_JOURNAL(snapshot("page3", 3, 85, descending(29, 2)));
    last->click();
    EXPECT_JOURNAL(snapshot("last", 4, 85, {1}));
    byType->click();
    EXPECT_JOURNAL(snapshot("generalPending", 4, 85, {1}, true));
    EXPECT_JOURNAL(third->isVisible() && third->isEnabled() && third->text() == "3");
    third->click();
    EXPECT_JOURNAL(snapshot("generalPaged", 3, 85, descending(29, 2), true));
    query->click();
    EXPECT_JOURNAL(snapshot("general", 1, 21, general));
    end->click();
    EXPECT_JOURNAL(start->isChecked() && end->isChecked());
    EXPECT_JOURNAL(snapshot("generalDatePending", 1, 21, general, true));
    query->click();
    EXPECT_JOURNAL(snapshot("generalDates", 1, 10, generalDates));
    type->setCurrentIndex(1);
    EXPECT_JOURNAL(snapshot("devicePending", 1, 10, generalDates, true));
    query->click();
    EXPECT_JOURNAL(snapshot("deviceDates", 1, 10, deviceDates));
    start->click();
    EXPECT_JOURNAL(!start->isChecked() && !end->isChecked());
    EXPECT_JOURNAL(snapshot("deviceDateOff", 1, 10, deviceDates, true));
    query->click();
    EXPECT_JOURNAL(snapshot("deviceAll", 1, 21, device));
    type->setCurrentIndex(2);
    EXPECT_JOURNAL(snapshot("alarmPending", 1, 21, device, true));
    logs.hide();
    logs.show();
    logs.refresh();
    QApplication::processEvents();
    EXPECT_JOURNAL(type->currentIndex() == 2 && byType->isChecked());
    EXPECT_JOURNAL(snapshot("afterNavigation", 1, 21, device, true));
    query->click();
    EXPECT_JOURNAL(snapshot("alarmAll", 1, 21, alarm));
    type->setCurrentIndex(3);
    EXPECT_JOURNAL(snapshot("userPending", 1, 21, alarm, true));
    query->click();
    auto user = descending(84, 4, 4);
    user.prepend(85);
    EXPECT_JOURNAL(snapshot("userAll", 1, 22, user));
    EXPECT_JOURNAL(states == 18);
    qInfo() << "PASS Windows journal 18 TVMS states";
    // Exercise the moving five-button window separately from the four-page
    // reference. After sliding, the same button must jump to the new number.
    for (int id = 86; id <= 142; ++id) {
        sql.bindValue(0, id);
        sql.bindValue(1, today.toString(Qt::ISODate) + " 12:00:00");
        sql.bindValue(2, types.first());
        sql.bindValue(3, note(id));
        sql.bindValue(4, 1);
        EXPECT_JOURNAL(sql.exec());
    }
    sql.finish();
    auto *reset = logs.findChild<QPushButton *>("journalReset");
    EXPECT_JOURNAL(reset);
    reset->click();
    EXPECT_JOURNAL(dest->maximum() == 6 && dest->value() == 1);
    auto go = [&](int slotNumber, int target) {
        auto *button = logs.findChild<QPushButton *>(QString("journalPage%1").arg(slotNumber));
        EXPECT_JOURNAL(button && button->isVisible() && button->text().toInt() == target);
        button->click();
        const int newest = 142 - (target - 1) * 28;
        EXPECT_JOURNAL(dest->value() == target && rows->rowCount() == qMin(28, newest));
        for (int n = 0; n < rows->rowCount(); ++n)
            EXPECT_JOURNAL(rows->item(n, 3) && rows->item(n, 3)->text() == note(newest - n));
        return true;
    };
    EXPECT_JOURNAL(go(2, 2) && go(1, 1) && go(3, 3) && go(4, 4) && go(4, 5) && go(5, 6) &&
                   go(1, 2) && go(1, 1));
    qInfo() << "PASS Windows journal five numeric buttons across six pages";

    auto *range = logs.findChild<QPushButton *>("journalDeleteRange");
    auto *filter = logs.findChild<QLineEdit *>("journalFilter");
    auto *pdf = logs.findChild<QPushButton *>("journalPdf");
    EXPECT_JOURNAL(range && range->isEnabled() && filter && pdf);
    auto cancelPicker = [&](int delay) {
        bool cancelled = false;
        QTimer cancel;
        cancel.setSingleShot(true);
        QObject::connect(&cancel, &QTimer::timeout, &logs, [&] {
            auto *picker = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!picker)
                return;
            if (auto *button = picker->findChild<QPushButton *>("journalDateCancel")) {
                cancelled = true;
                button->click();
            } else
                picker->reject();
        });
        cancel.start(delay);
        range->click();
        return cancelled;
    };
    auto waitForRow = [&](const QString &text) {
        QElapsedTimer time;
        time.start();
        while (time.elapsed() < 3000) {
            if (rows->rowCount() && rows->item(0, 3)->text() == text)
                return true;
            QEventLoop loop;
            QTimer::singleShot(20, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return false;
    };
    // Let both one-shot timers expire while the real date dialog is still open.
    // The unsubmitted type would hide DemoRow-084, which is a user operation.
    byType->click();
    filter->setText(note(84));
    EXPECT_JOURNAL(cancelPicker(360) && waitForRow(note(84)));
    EXPECT_JOURNAL(rows->rowCount() == 1 && byType->isChecked() && !pdf->isEnabled());
    byType->click();
    EXPECT_JOURNAL(pdf->isEnabled());
    filter->clear();
    EXPECT_JOURNAL(waitForRow(note(142)));
    EXPECT_JOURNAL(rows->rowCount() == 28 && rows->item(0, 3)->text() == note(142));
    store.log("系统", "late journal entry");
    EXPECT_JOURNAL(cancelPicker(1150) && waitForRow("late journal entry"));
    qInfo() << "PASS Windows journal deferred filter and live refresh after modal cancellation";
    return true;
#undef EXPECT_JOURNAL
}
#endif

static bool checkStatisticsActions(const QString &root) {
    Store store(QDir(root).filePath("statistics-actions.sqlite"));
    QSqlQuery sql(store.db);
    if (!store.error.isEmpty() ||
        !sql.exec("INSERT INTO event(stamp,source,kind) VALUES"
                  "('2026-01-01 00:00','10.0.0.1','统计'),('2026-01-02 23:59','10.0.0.1','统计'),"
                  "('2026-01-03 00:00','10.0.0.1','统计'),('2026-01-02 11:30','10.0.0.10','统计'),"
                  "('2026-01-01 00:00','10.0.0.1','告警'),('2026-01-01 00:00','10.0.0.1','逐帧')") ||
        !sql.exec("INSERT INTO hourly(hour,source,kind,class_id,amount) SELECT "
                  "substr(stamp,1,13),source,kind,161,3 FROM event "
                  "WHERE kind!='告警'"))
        return false;
    auto value = [&](const QString &query) {
        return sql.exec(query) && sql.next() ? sql.value(0).toInt() : -1;
    };
    auto intact = [&](int expected) {
        bool ok = value("SELECT count(*) FROM event WHERE kind='统计'") == expected &&
                  value("SELECT count(*) FROM hourly WHERE kind='统计'") == expected &&
                  value("SELECT count(*) FROM event WHERE kind='告警' AND ack=0") == 1 &&
                  value("SELECT count(*) FROM event WHERE kind='逐帧'") == 1 &&
                  value("SELECT amount FROM hourly WHERE kind='逐帧'") == 3;
        sql.finish();
        return ok;
    };
    Journal page(store, false);
    page.showStatistics();
    page.show();
    auto *del = page.findChild<QPushButton *>("statisticsDelete");
    auto *clear = page.findChild<QPushButton *>("statisticsClear");
    auto *from = page.findChild<QDateEdit *>("periodFrom");
    auto *until = page.findChild<QDateEdit *>("periodUntil");
    auto *source = page.findChild<QLineEdit *>("journalFilter");
    if (!del || !clear || !from || !until || !source || !intact(4))
        return false;
    auto confirm = [&](QPushButton *btn, QMessageBox::StandardButton answer,
                       std::function<void()> pending = {}) {
        bool seen = false;
        QObject lifetime;
        QTimer::singleShot(0, &lifetime, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            seen = box->defaultButton() == box->button(QMessageBox::No) &&
                   box->text().contains(btn == del ? "来源完全匹配 10.0.0.1" : "忽略当前筛选条件");
            if (pending)
                pending();
            if (auto *button = box->button(answer))
                button->click();
            else
                box->reject();
        });
        btn->click();
        return seen;
    };
    from->setDate(QDate(2026, 1, 1));
    until->setDate(QDate(2026, 1, 2));
    source->setText("10.0.0.1");
    page.refresh();
    if (!del->isVisible() || !clear->isVisible() || !confirm(del, QMessageBox::No) ||
        !confirm(clear, QMessageBox::No) || !intact(4))
        return false;
    if (!confirm(del, QMessageBox::Yes, [&] { store.permissions = 64; }) || !intact(4))
        return false;
    page.refresh();
    if (del->isVisible() || clear->isVisible() || del->isEnabled() || clear->isEnabled())
        return false;
    store.permissions = 127;
    from->setDate(QDate(2026, 1, 3));
    if (del->isEnabled() || clear->isEnabled())
        return false;
    from->setDate(QDate(2026, 1, 1));
    bool arrived = false;
    if (!confirm(clear, QMessageBox::Yes, [&] {
            arrived = store.ingest("10.0.0.2", {{"ControlType", "AIInfo"}, {"ObjectCount", 1},
                {"WorkMode", 1}, {"Object", QJsonObject{{"0", QJsonObject{{"Class", 161}, {"Count", 9}}}}}});
        }) || !arrived || !intact(5))
        return false;
    // A failure in the second table must roll back the first deletion.
    if (!sql.exec("CREATE TRIGGER fail_hourly BEFORE DELETE ON hourly BEGIN "
                  "SELECT RAISE(ABORT,'test rollback'); END") ||
        !confirm(del, QMessageBox::Yes) || !intact(5) || !sql.exec("DROP TRIGGER fail_hourly") ||
        !confirm(del, QMessageBox::Yes) || !intact(3) ||
        value("SELECT count(*) FROM event WHERE kind='统计' AND source='10.0.0.10'") != 1 ||
        value("SELECT count(*) FROM hourly WHERE kind='统计' AND source='10.0.0.10'") != 1 ||
        value("SELECT count(*) FROM event WHERE kind='统计' AND stamp='2026-01-03 00:00'") != 1 ||
        value("SELECT count(*) FROM hourly WHERE kind='统计' AND hour='2026-01-03 00'") != 1)
        return false;
    sql.finish();
    if (!confirm(clear, QMessageBox::Yes) || !intact(0))
        return false;
    page.showAlarm();
    return !del->isVisible() && !clear->isVisible() && intact(0);
}

static void cancelLogFileOpen() {
    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    if (!box || box->objectName() != "journalOpenResult" || !box->button(QMessageBox::Cancel))
        qFatal("Expected the log report open prompt");
    box->button(QMessageBox::Cancel)->click();
}

// A real 0.10 schema, including rows that do not have a verifiable channel.
static bool checkJournalChannels(const QString &root, const QDir &out) {
#define EXPECT_CHANNEL(expr)                                                                                 \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Channel check" << __LINE__ << #expr;                                             \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)
    const QString path = QDir(root).filePath("legacy.sqlite");
    const auto connection = QUuid::createUuid().toString();
    {
        auto old = QSqlDatabase::addDatabase("QSQLITE", connection);
        old.setDatabaseName(path);
        EXPECT_CHANNEL(old.open());
        QSqlQuery q(old);
        EXPECT_CHANNEL(q.exec(
            "CREATE TABLE diary(id INTEGER PRIMARY KEY,stamp TEXT,module TEXT,source TEXT,note TEXT)"));
        EXPECT_CHANNEL(
            q.exec("CREATE TABLE event(id INTEGER PRIMARY KEY,stamp TEXT,source TEXT,kind TEXT,frame TEXT,"
                   "data BLOB,ack INTEGER DEFAULT 0)"));
        EXPECT_CHANNEL(q.exec("CREATE TABLE hourly(hour TEXT,source TEXT,kind TEXT,class_id INTEGER,"
                              "amount INTEGER NOT NULL,PRIMARY KEY(hour,source,kind,class_id))"));
        EXPECT_CHANNEL(q.exec("CREATE INDEX legacy_source ON hourly(source)"));
        EXPECT_CHANNEL(q.exec("CREATE TRIGGER legacy_trigger BEFORE UPDATE ON hourly BEGIN SELECT 1; END"));
        EXPECT_CHANNEL(
            q.exec("INSERT INTO diary VALUES(48,datetime('now','localtime'),'系统','127.0.0.1','旧日志')"));
        EXPECT_CHANNEL(q.exec("INSERT INTO event VALUES(11,datetime('now','localtime'),'127.0.0.1','统计',"
                              "'123',x'7b7d',1)"));
        EXPECT_CHANNEL(q.exec("INSERT INTO hourly VALUES(strftime('%Y-%m-%d %H','now','localtime'),"
                              "'127.0.0.1','统计',161,71)"));
        // Force a migration error after adding columns. The old schema and contents must survive.
        EXPECT_CHANNEL(q.exec("CREATE TABLE hourly_channel_upgrade(dummy INTEGER)"));
        EXPECT_CHANNEL(!Store::initializeSchema(old).isEmpty() && !old.record("event").contains("channel") &&
                       !old.record("diary").contains("channel") && !old.record("hourly").contains("channel"));
        EXPECT_CHANNEL(q.exec("DROP TABLE hourly_channel_upgrade"));
    }
    QSqlDatabase::removeDatabase(connection);
    Store store(path);
    EXPECT_CHANNEL(store.error.isEmpty() && Store::initializeSchema(store.db).isEmpty());
    auto value = [&](const QString &query) -> qint64 {
        QSqlQuery sql(store.db);
        return sql.exec(query) && sql.next() ? sql.value(0).toLongLong() : -1;
    };
    EXPECT_CHANNEL(
        value("SELECT amount FROM hourly WHERE channel=0") == 71 &&
        value("SELECT id FROM event WHERE channel=0 AND frame='123' AND data=x'7b7d' AND ack=1") == 11 &&
        value("SELECT id FROM diary WHERE channel=0 AND operator_name IS NULL AND note='旧日志'") == 48 &&
        value("SELECT count(*) FROM sqlite_master WHERE name IN ('legacy_source','legacy_trigger')") == 2);
    Profile profile;
    profile.name = "测试档案";
    profile.ip = "127.0.0.1";
    profile.kind = "IPC";
    profile.data = 18089;
    EXPECT_CHANNEL(!profile.toJson().contains("ipcType") && profile.toJson()["data"].toInt() == 18089);
    for (const auto *kind : {"AI-Camera", "Littro-IPC"}) {
        profile.ipcType = kind;
        const auto roundTrip = Profile::fromJson(profile.toJson());
        EXPECT_CHANNEL(roundTrip.ipcType == kind && roundTrip.data == 18089 &&
                       roundTrip.validate().isEmpty());
    }
    profile.ipcType = "unknown";
    EXPECT_CHANNEL(!profile.validate().isEmpty());
    const QString first = "127.0.0.1", second = "127.0.0.10";
    auto receive = [&](const QString &ip, int channel, int amount) {
        // The reported Channel in this fixture is deliberately unrelated to the local binding.
        QJsonObject msg{{"ControlType", "AIInfo"},
                        {"WorkMode", 1},
                        {"Channel", 55},
                        {"ObjectCount", 1},
                        {"Object", QJsonObject{{"0", QJsonObject{{"Class", 161}, {"Count", amount}}}}}};
        return store.ingest(ip, msg, nullptr, channel);
    };
    EXPECT_CHANNEL(receive(first, 1, 3) && receive(first, 1, 4) && receive(first, 2, 13) &&
                   receive(second, 2, 23) && receive(first, 64, 33) && receive(first, 65, 1));
    EXPECT_CHANNEL(value("SELECT sum(amount) FROM hourly WHERE channel=1") == 7 &&
                   value("SELECT sum(amount) FROM hourly WHERE channel=0") == 72 &&
                   value("SELECT sum(amount) FROM hourly WHERE channel=2") == 36 &&
                   value("SELECT count(*) FROM event WHERE channel=55") == 0);
    auto exportFile = [&](QWidget &page, const QString &button, const QString &name) {
        auto *b = page.findChild<QPushButton *>(button);
        if (!b || !b->isEnabled() || !b->isVisible())
            return QByteArray{};
        QFile file(QDir(root).filePath(name));
        QObject guard;
        QTimer::singleShot(65, &guard, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                qFatal("Expected a journal export dialog");
            dialog->setDirectory(root);
            dialog->selectFile(file.fileName());
            if (auto *edit = dialog->findChild<QLineEdit *>("fileNameEdit"))
                edit->setText(file.fileName());
            QMetaObject::invokeMethod(dialog, "accept");
            if (button == "journalXlsx" || button == "journalPdf")
                QTimer::singleShot(10, &guard, cancelLogFileOpen);
            if (dialog->isVisible())
                dialog->reject();
        });
        b->click();
        if (!file.open(QIODevice::ReadOnly))
            return QByteArray{};
        const auto bytes = file.readAll();
        QSaveFile copy(out.filePath(name));
        if (!copy.open(QIODevice::WriteOnly) || copy.write(bytes) != bytes.size() || !copy.commit())
            return QByteArray{};
        return bytes;
    };
    Journal page(store, false);
    page.resize(1060, 650);
    page.showStatistics();
    page.show();
    QApplication::processEvents();
    auto *ch = page.findChild<QComboBox *>("cboxCh");
    auto *table = page.findChild<QTableWidget *>("journalTable");
    auto *address = page.findChild<QLineEdit *>("journalFilter");
    auto *erase = page.findChild<QPushButton *>("statisticsDelete");
    auto *search = page.findChild<QPushButton *>("eventQuery");
    EXPECT_CHANNEL(ch && table && address && erase && search && ch->isVisible() && ch->count() == 66 &&
                   ch->currentData().toInt() == -1 && table->rowCount() == 7);
    ch->setCurrentIndex(ch->findData(0));
    EXPECT_CHANNEL(table->rowCount() == 2 && table->item(0, 5)->text() == "未绑定通道");
    ch->setCurrentIndex(ch->findData(64));
    EXPECT_CHANNEL(table->rowCount() == 1 && table->item(0, 5)->text() == "通道 64");
    ch->setCurrentIndex(ch->findData(2));
    address->setText(second);
    search->click();
    EXPECT_CHANNEL(table->rowCount() == 1 && table->item(0, 1)->text() == second);
    address->setText(first);
    search->click();
    EXPECT_CHANNEL(table->rowCount() == 2 && page.grab().save(out.filePath("statistics-channel.png")));
    const auto counts = exportFile(page, "statisticsXlsx", "statistics-channel.xlsx");
    EXPECT_CHANNEL(counts.startsWith("PK") && counts.contains("设备通道") && counts.contains("A1:F3") &&
                   counts.contains(">13</t>") && counts.contains(">23</t>") && !counts.contains(">33</t>"));
    EXPECT_CHANNEL(exportFile(page, "statisticsPdf", "statistics-channel.pdf").startsWith("%PDF"));
    const auto csv = exportFile(page, "eventCsv", "statistics-channel.csv");
    EXPECT_CHANNEL(csv.contains("设备通道") && csv.count("AIInfo") == 2 && csv.count(",\"2\"\r\n") == 2);
    auto confirm = [&](std::function<void()> pending) {
        bool seen = false;
        QObject guard;
        QTimer::singleShot(10, &guard, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("Expected a statistics confirmation");
            seen = box->text().contains("通道 2") && box->text().contains("来源完全匹配 " + first) &&
                   box->defaultButton() == box->button(QMessageBox::No);
            if (pending)
                pending();
            box->button(QMessageBox::Yes)->click();
        });
        erase->click();
        return seen;
    };
    EXPECT_CHANNEL(confirm([&] { ch->setCurrentIndex(1); }) && value("SELECT count(*) FROM event") == 7);
    ch->setCurrentIndex(2);
    EXPECT_CHANNEL(confirm([&] { receive(first, 2, 99); }) && value("SELECT count(*) FROM event") == 8);
    EXPECT_CHANNEL(confirm({}) && value("SELECT count(*) FROM event") == 6 &&
                   value("SELECT sum(amount) FROM hourly WHERE channel=2") == 23 &&
                   value("SELECT sum(amount) FROM hourly WHERE channel=1") == 7 &&
                   value("SELECT sum(amount) FROM hourly WHERE channel=0") == 72);
    const auto alarm = store.alarm(first, 64);
    page.showAlarm(alarm);
    EXPECT_CHANNEL(alarm && ch->currentData() == -1 && table->rowCount() == 1 &&
                   table->item(0, 5)->text() == "通道 64");
    page.findChild<QPushButton *>("acknowledgeAlarm")->click();
    EXPECT_CHANNEL(value("SELECT count(*) FROM diary WHERE channel=64 AND module='告警'") == 2);
    page.hide();
    store.operatorName = "值班甲";
    store.log("设备控制", "通道二联动", first, 2);
    store.operatorName.clear();
    store.log("设备控制", "通道一同址", first, 1);
    store.log("视频", "通道二预览", first, 2);
    Journal logs(store, true);
    logs.resize(1024, 630);
    logs.show();
    QApplication::processEvents();
    auto *useChannel = logs.findChild<QCheckBox *>("ckLogCh");
    auto *useType = logs.findChild<QCheckBox *>("ckLogType");
    auto *channels = logs.findChild<QComboBox *>("cboxLogCh");
    auto *types = logs.findChild<QComboBox *>("cboxLogType");
    auto *modules = logs.findChild<QComboBox *>("journalCategory");
    auto *logsTable = logs.findChild<QTableWidget *>("journalTable");
    auto *more = logs.findChild<QToolButton *>("journalMore");
#ifdef Q_OS_WIN
    auto *logQuery = logs.findChild<QPushButton *>("journalQuery");
    EXPECT_CHANNEL(logQuery);
    const auto applyType = [logQuery] { logQuery->click(); };
#else
    const auto applyType = [] {};
#endif
    EXPECT_CHANNEL(more && more->isVisible() && !more->isChecked());
    EXPECT_CHANNEL(useChannel && useType && channels && types && modules && logsTable &&
                   types->count() == 4 && !useChannel->isVisible() && !channels->isVisible() &&
                   !modules->isVisible() && useType->isVisible() && types->isEnabled() &&
                   !useType->isChecked() && logsTable->rowCount() == 7);
    types->setCurrentIndex(3);
    EXPECT_CHANNEL(logsTable->rowCount() == 7 && !useType->isChecked());
    more->click();
    QApplication::processEvents();
    EXPECT_CHANNEL(useChannel->isVisible() && channels->isVisible() && modules->isVisible() &&
                   !channels->isEnabled());
    auto *filter = logs.findChild<QLineEdit *>("journalFilter");
    EXPECT_CHANNEL(filter && filter->isVisible() && logsTable->columnCount() == 7);
    filter->setText("值班甲");
    filter->returnPressed();
    EXPECT_CHANNEL(logsTable->rowCount() == 1 && logsTable->item(0, 6)->text() == "值班甲" &&
                   logsTable->item(0, 3)->text() == "通道二联动");
    filter->clear();
    useType->click();
    EXPECT_CHANNEL(types->isEnabled());
    const QList<int> expected{2, 2, 2, 1};
    for (int i = 0; i < 4; ++i) {
        types->setCurrentIndex(i);
        applyType();
        EXPECT_CHANNEL(logsTable->rowCount() == expected[i] &&
                       logsTable->item(0, 5)->text() == types->currentText());
    }
    types->setCurrentIndex(1);
    applyType();
    useChannel->click();
    EXPECT_CHANNEL(channels->isEnabled() && logsTable->rowCount() == 1 &&
                   logsTable->item(0, 3)->text() == "通道一同址");
    channels->setCurrentIndex(channels->findData(2));
    EXPECT_CHANNEL(logsTable->rowCount() == 1 && logsTable->item(0, 3)->text() == "通道二联动");
    modules->setCurrentIndex(modules->findData("视频"));
    EXPECT_CHANNEL(!logsTable->rowCount());
    modules->setCurrentIndex(0);
    EXPECT_CHANNEL(logs.grab().save(out.filePath("journal-channel.png")));
    more->click();
    QApplication::processEvents();
    EXPECT_CHANNEL(!useChannel->isVisible() && more->text().contains("已应用") && useChannel->isChecked() &&
                   logsTable->rowCount() == 1 && logsTable->item(0, 3)->text() == "通道二联动");
    EXPECT_CHANNEL(logs.grab().save(out.filePath("journal-collapsed.png")));
    more->click();
    QApplication::processEvents();
    EXPECT_CHANNEL(channels->isVisible() && channels->currentData() == 2);
    auto *outputMode = logs.findChild<QComboBox *>("journalOutputMode");
    EXPECT_CHANNEL(outputMode && outputMode->currentIndex() == 0 && logsTable->isColumnHidden(4));
    const auto original = exportFile(logs, "journalXlsx", "journal-original.xlsx");
    EXPECT_CHANNEL(original.startsWith("PK") && original.contains("A1:G2") && original.contains("本地日志") &&
                   original.contains("通道二联动") && !original.contains("通道一同址"));
    outputMode->setCurrentIndex(1);
    EXPECT_CHANNEL(!logsTable->isColumnHidden(4));
    const auto book = exportFile(logs, "journalXlsx", "journal-channel.xlsx");
    EXPECT_CHANNEL(book.startsWith("PK") && book.contains("A1:H2") && book.contains("值班甲") &&
                   book.contains("设备日志") && book.contains("通道二联动") && !book.contains("通道一同址"));
    EXPECT_CHANNEL(exportFile(logs, "journalPdf", "journal-channel.pdf").startsWith("%PDF"));
    const auto logCsv = exportFile(logs, "journalCsv", "journal-channel.csv");
    EXPECT_CHANNEL(logCsv.contains("通道二联动") && logCsv.contains(",\"2\",\"设备日志\"") &&
                   !logCsv.contains("通道二预览"));
    useType->click();
    applyType();
    EXPECT_CHANNEL(logsTable->rowCount() == 3 && types->isEnabled() && !useType->isChecked());
    useChannel->click();
    EXPECT_CHANNEL(logsTable->rowCount() == 10 && !channels->isEnabled());
    EXPECT_CHANNEL(value("SELECT count(*) FROM diary WHERE module='用户操作' AND note='导出本地日志' "
                         "AND channel=0") == 3);
    useChannel->click();
    useType->click();
    applyType();
    EXPECT_CHANNEL(logsTable->rowCount() == 1);
    auto clearLogs = [&](bool changed) {
        QObject guard;
        QTimer::singleShot(10, &guard, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("Expected log deletion confirmation");
            if (changed)
                channels->setCurrentIndex(channels->findData(1));
            box->button(QMessageBox::Yes)->click();
        });
        logs.findChild<QPushButton *>("journalClear")->click();
    };
    clearLogs(true);
    EXPECT_CHANNEL(value("SELECT count(*) FROM diary") == 10);
    channels->setCurrentIndex(channels->findData(2));
    clearLogs(false);
    EXPECT_CHANNEL(!logsTable->rowCount() && value("SELECT count(*) FROM diary WHERE channel=1") == 1 &&
                   value("SELECT count(*) FROM diary WHERE channel=2 AND module='视频'") == 1);
    logs.findChild<QPushButton *>("journalReset")->click();
    EXPECT_CHANNEL(!useChannel->isChecked() && !useType->isChecked() && logsTable->rowCount() == 9);
    auto *byDate = logs.findChild<QPushButton *>("journalDeleteRange");
    auto *clearAll = logs.findChild<QPushButton *>("journalClearAll");
    EXPECT_CHANNEL(byDate && clearAll && byDate->isVisible() && clearAll->isVisible());
    QSqlQuery history(store.db);
    EXPECT_CHANNEL(history.exec("INSERT INTO diary(stamp,module,source,note,channel) VALUES"
                                "('2024-02-28 23:59','系统','','保留首日前',0),"
                                "('2024-02-29 00:00','视频','','范围首日',2),"
                                "('2024-03-01 23:59:59.999','设备控制','','范围末日',1),"
                                "('2024-03-02 00:00','告警','','保留末日后',3)"));
    const auto inRange = [&] { return value("SELECT count(*) FROM diary WHERE note LIKE '范围%'"); };
    filter->setText("不可见测试范围");
    filter->returnPressed();
    EXPECT_CHANNEL(!logsTable->rowCount());
    auto eraseHistory = [&](bool all, bool acceptPicker, bool acceptDelete,
                            std::function<void()> action = {}) {
        bool picked = false, confirmed = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *dlg = QApplication::activeModalWidget();
            if (!dlg)
                return;
            if (dlg->objectName() == "journalDateDialog") {
                auto *start = dlg->findChild<QDateEdit *>("journalDateFrom");
                auto *end = dlg->findChild<QDateEdit *>("journalDateUntil");
                auto *ok = dlg->findChild<QPushButton *>("journalDateAccept");
                auto *cancel = dlg->findChild<QPushButton *>("journalDateCancel");
                if (!start || !end || !ok || !cancel)
                    qFatal("Missing date picker controls");
                end->setDate(QDate(2024, 3, 1));
                start->setDate(QDate(2024, 3, 2));
                const bool blocked = !ok->isEnabled();
                start->setDate(QDate(2024, 2, 29));
                picked = blocked && ok->isEnabled() && dlg->grab().save(out.filePath("journal-dates.png"));
                (acceptPicker ? ok : cancel)->click();
                return;
            }
            auto *box = qobject_cast<QMessageBox *>(dlg);
            if (!box)
                qFatal("Unexpected log deletion dialog");
            confirmed =
                box->defaultButton() == box->button(QMessageBox::No) &&
                box->text().contains("忽略当前筛选") &&
                (all ? box->text().contains("所有日期")
                     : (box->text().contains("2024-02-29 至 2024-03-01") && box->text().contains("共 2 条")));
            if (action)
                action();
            box->button(acceptDelete ? QMessageBox::Yes : QMessageBox::No)->click();
        });
        timer.start(20);
        (all ? clearAll : byDate)->click();
        return picked == !all && confirmed == (all || acceptPicker);
    };
    EXPECT_CHANNEL(eraseHistory(false, false, false) && eraseHistory(false, true, false) && inRange() == 2);
    EXPECT_CHANNEL(eraseHistory(false, true, true, [&] { store.permissions = 8; }) && inRange() == 2);
    store.permissions = 127;
    EXPECT_CHANNEL(history.exec("CREATE TRIGGER block_dates BEFORE DELETE ON diary BEGIN "
                                "SELECT RAISE(ABORT,'reject'); END") &&
                   eraseHistory(false, true, true) && inRange() == 2 &&
                   history.exec("DROP TRIGGER block_dates"));
    EXPECT_CHANNEL(eraseHistory(false, true, true) && inRange() == 0 &&
                   value("SELECT count(*) FROM diary WHERE note LIKE '保留%'") == 2);
    const auto remaining = value("SELECT count(*) FROM diary");
    EXPECT_CHANNEL(eraseHistory(true, false, false) && remaining == value("SELECT count(*) FROM diary"));
    EXPECT_CHANNEL(eraseHistory(true, false, true, [&] { store.log("系统", "临时追加"); }) &&
                   remaining + 1 == value("SELECT count(*) FROM diary"));
    EXPECT_CHANNEL(eraseHistory(true, false, true) && value("SELECT count(*) FROM diary") == 1 &&
                   value("SELECT count(*) FROM diary WHERE module='用户操作' AND note LIKE '%所有日期%'") ==
                       1 &&
                   value("SELECT count(*) FROM event WHERE kind='告警'") == 1);
    qInfo() << "PASS independent log dates, range boundaries, rollback, permissions, concurrent insert and "
               "clear all";
    logs.hide();
    QSqlQuery q(store.db);
    EXPECT_CHANNEL(q.exec("INSERT INTO event(stamp,source,kind,channel) VALUES"
                          "('2025-12-30 10:00','127.0.0.1','统计',4),"
                          "('2025-12-31 09:00','127.0.0.1','统计',4),"
                          "('2026-01-01 10:00','127.0.0.1','统计',4)"));
    EXPECT_CHANNEL(q.exec("INSERT INTO hourly(hour,source,kind,class_id,amount,channel) "
                          "SELECT substr(stamp,1,13),source,kind,161,"
                          "CASE substr(stamp,1,10) WHEN '2025-12-30' THEN 21 WHEN '2025-12-31' THEN 97 "
                          "ELSE 38 END,channel FROM event WHERE channel=4"));
    EXPECT_CHANNEL(q.exec(
        R"(UPDATE event SET data='{"ControlType":"AIInfo","WorkMode":1,"ObjectCount":1,"Object":{"0":{"Class":161,"Count":' ||
                             CASE substr(stamp,1,10) WHEN '2025-12-30' THEN 21 WHEN '2025-12-31' THEN 97
                             ELSE 38 END || '}}}' WHERE channel=4)"));
    page.showStatistics();
    page.show();
    ch->setCurrentIndex(4);
    auto *start = page.findChild<QDateEdit *>("periodFrom");
    auto *end = page.findChild<QDateEdit *>("periodUntil");
    auto *compare = page.findChild<QCheckBox *>("statisticsCompare");
    start->setDate(QDate(2025, 12, 30));
    end->setDate(QDate(2026, 1, 1));
    EXPECT_CHANNEL(compare && compare->isVisible() && !compare->isChecked() && table->rowCount() == 3);
    compare->click();
    QApplication::processEvents();
    EXPECT_CHANNEL(table->rowCount() == 2 && page.grab().save(out.filePath("statistics-compare.png")));
    const auto report = exportFile(page, "statisticsXlsx", "statistics-compare.xlsx");
    EXPECT_CHANNEL(report.contains("2025-12-30") && report.contains("2026-01-01") &&
                   !report.contains("2025-12-31") && !report.contains(">97</t>"));
    end->setDate(start->date());
    EXPECT_CHANNEL(table->rowCount() == 1);
    end->setDate(QDate(2026, 1, 1));
    bool twoDays = false;
    QTimer::singleShot(10, &page, [&] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            qFatal("Expected two-day confirmation");
        twoDays = box->text().contains("仅 2025-12-30 和 2026-01-01 两日") && box->text().contains("通道 4");
        box->button(QMessageBox::Yes)->click();
    });
    erase->click();
    EXPECT_CHANNEL(twoDays && !table->rowCount() &&
                   value("SELECT sum(amount) FROM hourly WHERE channel=4") == 97);
    compare->click();
    EXPECT_CHANNEL(table->rowCount() == 1 && table->item(0, 0)->text().startsWith("2025-12-31"));
    {
        QTcpServer server;
        EXPECT_CHANNEL(server.listen(QHostAddress::LocalHost, 0));
        TofuPage device;
        const int port = server.serverPort();
        int assigned = 0;
        page.bindHistory(&device,
                         [&](const QString &ip, int p) { return ip == first && p == port ? assigned : 0; });
        auto waitFor = [](std::function<bool()> ready) {
            QElapsedTimer elapsed;
            elapsed.start();
            while (!ready() && elapsed.elapsed() < 2000)
                QApplication::processEvents(QEventLoop::AllEvents, 10);
            return ready();
        };
        auto *read = page.findChild<QPushButton *>("statisticsReadDevice");
        auto *saved = page.findChild<QPushButton *>("statisticsDeviceCache");
        EXPECT_CHANNEL(read && saved && read->isVisible() && saved->isVisible() && read->isEnabled());
        saved->click();
        EXPECT_CHANNEL(!page.findChild<QDialog *>("statisticsHistoryDialog"));
        device.setAutoReconnect(false);
        device.connectDevice(first, port);
        EXPECT_CHANNEL(waitFor([&] { return server.hasPendingConnections(); }));
        auto *peer = server.nextPendingConnection();
        EXPECT_CHANNEL(peer);
        read->click(); // No bound channel.
        EXPECT_CHANNEL(!device.findChild<QDialog *>("tofuHistory"));
        assigned = 4;
        read->click(); // TCP alone is insufficient.
        auto *dlg = device.findChild<QDialog *>("tofuHistory");
        EXPECT_CHANNEL(dlg && !dlg->isVisible());
        device.setBandSession(first, true);
        assigned = 3;
        read->click();
        EXPECT_CHANNEL(!dlg->isVisible());
        assigned = 4;
        address->setText(second);
        read->click();
        EXPECT_CHANNEL(!dlg->isVisible());
        address->setText(first);
        read->click();
        auto *fetch = dlg->findChild<QPushButton *>("tofuHistoryRead");
        auto *result = dlg->findChild<QTableWidget *>("tofuHistoryRows");
        auto *status = dlg->findChild<QLabel *>("tofuHistoryStatus");
        EXPECT_CHANNEL(dlg->isVisible() && fetch && fetch->isVisible() && fetch->isEnabled() && result &&
                       status && !peer->readAll().contains("TargetCount"));
        auto *range = dlg->findChild<QCheckBox *>("tofuHistoryRange");
        auto *day = dlg->findChild<QDateEdit *>("tofuHistoryStart");
        auto *lastDay = dlg->findChild<QDateEdit *>("tofuHistoryEnd");
        EXPECT_CHANNEL(range && range->isVisible() && !range->isChecked() && day && lastDay &&
                       !lastDay->isVisible() && day->date() == QDate::currentDate());
#ifdef Q_OS_WIN
        auto *channels = dlg->findChild<QComboBox *>("tofuHistoryChannel");
        EXPECT_CHANNEL(channels && channels->isVisible() && channels->isEnabled() &&
                       channels->count() == 64 && channels->currentData().toInt() == 4);
        for (int i = 0; i < channels->count(); ++i)
            EXPECT_CHANNEL(channels->itemData(i).toInt() == i + 1);
        for (int i : {0, 63}) {
            channels->setCurrentIndex(i);
            EXPECT_CHANNEL(!fetch->isEnabled() && !day->isEnabled() && !range->isEnabled() &&
                           status->text().contains("通道 4"));
            fetch->click();
            EXPECT_CHANNEL(!peer->readAll().contains("TargetCount"));
        }
        channels->setCurrentIndex(3);
        EXPECT_CHANNEL(fetch->isEnabled() && day->isEnabled() && range->isEnabled());
#endif
        day->setDate(QDate(2025, 12, 31));
        const auto single = tofu::request(
            0x10, {{"ControlType", "TargetCount"}, {"StartDate", "20251231"}, {"EndDate", "20251231"}});
        fetch->click();
        QByteArray incoming;
        EXPECT_CHANNEL(!range->isEnabled() && waitFor([&] {
            incoming += peer->readAll();
            return incoming.contains(single);
        }));
#ifdef Q_OS_WIN
        EXPECT_CHANNEL(!channels->isEnabled());
#endif
        peer->write(tofu::request(0x10, {{"ControlType", "TargetCount"}, {"Content", QJsonArray{}}}));
        EXPECT_CHANNEL(waitFor([&] { return range->isEnabled(); }) &&
                       !store.db.tables().contains("device_hourly"));
        range->click();
        EXPECT_CHANNEL(lastDay->isVisible() && lastDay->date() == end->date() &&
                       day->date() == start->date());
        const auto packet = tofu::request(
            0x10, {{"ControlType", "TargetCount"}, {"StartDate", "20251230"}, {"EndDate", "20260101"}});
        auto query = [&] {
            QByteArray in;
            fetch->click();
            return !fetch->isEnabled() && waitFor([&] {
                in += peer->readAll();
                return in.contains(packet);
            }) && in.count(packet) == 1;
        };
        auto reply = [&](int amount) {
            QJsonArray hours;
            for (int i = 0; i < 24; ++i)
                hours.append(QString("%1,2,3,4").arg(amount));
            QJsonArray days;
            for (const auto &date : {"20260101", "20251231", "20251230"})
                days.append(QJsonObject{{"date", date}, {"count", hours}});
            peer->write(tofu::request(0x10, {{"ControlType", "TargetCount"}, {"Content", days}}));
            return waitFor([&] { return fetch->isEnabled() || status->text().contains("读取条件"); });
        };
        EXPECT_CHANNEL(query() && reply(2) && result->rowCount() == 72 &&
                       result->item(0, 6)->text() == first && result->item(0, 7)->text().toInt() == port &&
                       result->item(0, 8)->text() == "4");
#ifdef Q_OS_WIN
        EXPECT_CHANNEL(channels->isEnabled());
        channels->setCurrentIndex(0);
        EXPECT_CHANNEL(result->rowCount() == 0 && !fetch->isEnabled() &&
                       !dlg->findChild<QPushButton *>("tofuHistoryExport")->isEnabled());
        channels->setCurrentIndex(3);
        EXPECT_CHANNEL(fetch->isEnabled() && result->rowCount() == 0);
        qInfo() << "PASS Windows statistics date dialog 64 channels, paired selection, in-flight lock and result reset";
#endif
        EXPECT_CHANNEL(query() && reply(2) && query() && reply(5));
        EXPECT_CHANNEL(value("SELECT count(*) FROM device_hourly") == 72 &&
                       value("SELECT sum(c1) FROM device_hourly WHERE channel=4") == 360 &&
                       dlg->grab().save(out.filePath("statistics-device.png")));
        const auto live = exportFile(*dlg, "tofuHistoryExport", "statistics-device.csv");
        EXPECT_CHANNEL(live.count("\r\n") == 73 && live.contains("2025-12-31,23,5,2,3,4,127.0.0.1,"));
        EXPECT_CHANNEL(q.exec("CREATE TRIGGER fail_device BEFORE UPDATE ON device_hourly WHEN NEW.hour=22 "
                              "BEGIN SELECT RAISE(ABORT,'test rollback'); END"));
        EXPECT_CHANNEL(query() && reply(7) && !result->rowCount() && status->text().contains("保存失败") &&
                       value("SELECT sum(c1) FROM device_hourly") == 360 &&
                       q.exec("DROP TRIGGER fail_device"));
        EXPECT_CHANNEL(query());
        assigned = 2;
        EXPECT_CHANNEL(reply(9) && !result->rowCount() && !fetch->isEnabled());
        auto *target = dlg->findChild<QLabel *>("tofuHistoryContext");
        EXPECT_CHANNEL(target && target->text().isEmpty() && target->isHidden() && !range->isEnabled() &&
                       !day->isEnabled() && status->text().contains("重新勾选"));
        assigned = 4;
        device.stopAll();
        device.connectDevice(first, port);
        EXPECT_CHANNEL(waitFor([&] { return server.hasPendingConnections(); }));
        peer = server.nextPendingConnection();
        EXPECT_CHANNEL(peer && !fetch->isEnabled());
        device.setBandSession(first, true);
        EXPECT_CHANNEL(waitFor([&] { return status->text().contains("从统计页重新打开"); }) &&
                       !fetch->isEnabled() && !range->isEnabled() && target->text().isEmpty());
        fetch->click();
        EXPECT_CHANNEL(!peer->readAll().contains("TargetCount"));
        read->click();
        EXPECT_CHANNEL(fetch->isEnabled() && day->isEnabled() && range->isEnabled() && target->isVisible() &&
                       target->text().contains(first) && target->text().contains("通道 4") &&
                       !peer->readAll().contains("TargetCount"));
        dlg->close();
        device.stopAll();
        EXPECT_CHANNEL(value("SELECT sum(c1) FROM device_hourly") == 360 &&
                       value("SELECT sum(amount) FROM hourly WHERE channel=4") == 97 &&
                       value("SELECT count(*) FROM event WHERE channel=4") == 1);
        ch->setCurrentIndex(ch->findData(2));
        saved->click();
        EXPECT_CHANNEL(!page.findChild<QDialog *>("statisticsHistoryDialog"));
        ch->setCurrentIndex(ch->findData(4));
        compare->click();
        saved->click();
        auto *cached = page.findChild<QDialog *>("statisticsHistoryDialog");
        EXPECT_CHANNEL(cached && cached->isVisible());
        auto *history = cached->findChild<QTableWidget *>("statisticsHistoryRows");
        EXPECT_CHANNEL(history && history->rowCount() == 48 &&
                       cached->grab().save(out.filePath("statistics-history.png")));
        const auto file = exportFile(*cached, "statisticsHistoryExport", "statistics-history.csv");
        EXPECT_CHANNEL(file.count("\r\n") == 49 && file.contains("2025-12-30") &&
                       file.contains("2026-01-01") && !file.contains("2025-12-31") &&
                       file.contains("127.0.0.1") && file.contains(QByteArray::number(port)));
        cached->close();
        qInfo() << "PASS TargetCount bound channel, exact range, replay, replacement, rollback, changed "
                   "session, separate hourly reports and offline two-day export";
    }
    qInfo() << "PASS channel migration, rollback, same-address channels, precise deletion, four log types "
               "and reports";
    return true;
#undef EXPECT_CHANNEL
}
