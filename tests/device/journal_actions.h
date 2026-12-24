#pragma once
#include "desk/Journal.h"

static bool checkStatisticsActions(const QString &root) {
    Store store(QDir(root).filePath("statistics-actions.sqlite"));
    QSqlQuery sql(store.db);
    if (!store.error.isEmpty() ||
        !sql.exec("INSERT INTO event(stamp,source,kind) VALUES"
                  "('2026-01-01 00:00','10.0.0.1','统计'),('2026-01-02 23:59','10.0.0.1','统计'),"
                  "('2026-01-03 00:00','10.0.0.1','统计'),('2026-01-02 11:30','10.0.0.10','统计'),"
                  "('2026-01-01 00:00','10.0.0.1','告警'),('2026-01-01 00:00','10.0.0.1','逐帧')") ||
        !sql.exec("INSERT INTO hourly SELECT substr(stamp,1,13),source,kind,161,3 FROM event "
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
