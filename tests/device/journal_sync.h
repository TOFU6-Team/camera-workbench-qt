#pragma once
#include "desk/TargetDashboard.h"
#include "tofu/TargetHistory.h"
#include <QNetworkProxy>

// Optional independent comparison with two days of exported six-column legacy data.
// No legacy application, login or physical device is required.
static bool legacyDays(tofu::TargetHistory::Days &days) {
    const QString path = qEnvironmentVariable("TOFU6_STATS_REFERENCE");
    if (path.isEmpty()) {
        for (int i = 0; i < 2; ++i)
            for (int h = 0; h < 24; ++h)
                days[QDate(2024, 11, 20 + i)].append({h, i, i + h, i * h});
        return true;
    }
    const QString connection = "stats-reference-" + QUuid::createUuid().toString();
    auto cleanup = qScopeGuard([=] { QSqlDatabase::removeDatabase(connection); });
    auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
    db.setDatabaseName(path);
    db.setConnectOptions("QSQLITE_OPEN_READONLY");
    if (!db.open())
        return false;
    QSqlQuery read(db);
    if (!read.exec("SELECT SaveTime,VideoCh,Class1,Class2,Class3,Class4 FROM TargetStatistics "
                   "WHERE VideoCh=1 AND SaveTime>='2024-11-20' AND SaveTime<'2024-11-22' ORDER BY SaveTime"))
        return false;
    while (read.next()) {
        const auto stamp = QDateTime::fromString(read.value(0).toString(), "yyyy-MM-dd HH:mm:ss");
        auto &day = days[stamp.date()];
        if (!stamp.isValid() || stamp.time() != QTime(day.size(), 0) || read.value(1).toInt() != 1)
            return false;
        day.append(
            {read.value(2).toInt(), read.value(3).toInt(), read.value(4).toInt(), read.value(5).toInt()});
    }
    return !read.lastError().isValid() && days.size() == 2 && days.first().size() == 24 &&
           days.last().size() == 24;
}

static bool checkDeviceDays(const QString &root, const QDir &out) {
#define EXPECT_SYNC(e)                                                                                       \
    do {                                                                                                     \
        if (!(e)) {                                                                                          \
            qCritical() << "sync failed at" << __LINE__ << #e;                                               \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
    QSettings preferences;
    const auto old = preferences.value("desktop/dashboard");
    auto reset = qScopeGuard([&] {
        if (old.isValid())
            preferences.setValue("desktop/dashboard", old);
        else
            preferences.remove("desktop/dashboard");
    });
    preferences.setValue("desktop/dashboard", true);
    Store store(QDir(root).filePath("report-days.sqlite"));
    store.operatorName = "sync-test";
    auto waitFor = [](std::function<bool()> ready) {
        QElapsedTimer t;
        t.start();
        while (!ready() && t.elapsed() < 2500)
            qApp->processEvents(QEventLoop::AllEvents, 10);
        return ready();
    };
#ifdef Q_OS_WIN
    {
        TofuPage offline;
        Journal blank(store, false);
        blank.bindHistory(&offline, [](const QString &, int) { return 0; });
        blank.showStatistics();
        auto *channel = blank.findChild<QComboBox *>("cboxCh");
        EXPECT_SYNC(channel);
        for (int selected : {-1, 1}) {
            channel->setCurrentIndex(channel->findData(selected));
            EXPECT_SYNC(channel->currentData().toInt() == selected);
            for (auto name : {"statisticsReadDevice", "statisticsDelete", "statisticsXlsx",
                              "statisticsClear", "statisticsPdf", "statisticsPrint", "eventQuery"}) {
                auto *button = blank.findChild<QPushButton *>(name);
                EXPECT_SYNC(button && !button->isEnabled());
            }
        }
        qInfo() << "PASS Windows empty dashboard 7 disabled controls across 2 channels";
    }
    {
        const auto path = QDir(root).filePath("offline-scope.sqlite");
        Store local(path);
        Profile profile;
        profile.name = "Offline camera";
        profile.kind = "IPC";
        profile.ip = "127.0.0.1";
        EXPECT_SYNC(local.save(profile));
        QTcpServer camera;
        camera.setProxy(QNetworkProxy::NoProxy);
        EXPECT_SYNC(camera.listen(QHostAddress::LocalHost, 0));
        TofuPage data;
        data.setAutoReconnect(true);
        Journal stats(local, false);
        stats.bindHistory(&data, [&](const QString &host, int port) {
            return host == profile.ip && port == camera.serverPort() ? 1 : 0;
        });
        stats.resize(735, 410);
        stats.showStatistics();
        stats.show();
        auto *view = stats.findChild<desk::TargetDashboard *>("targetDashboard");
        auto *channel = stats.findChild<QComboBox *>("cboxCh");
        auto *live = stats.findChild<QCheckBox *>("eventLive");
        auto find = [&](const char *name) { return stats.findChild<QPushButton *>(name); };
        auto *query = find("eventQuery"), *read = find("statisticsReadDevice");
        EXPECT_SYNC(view && live && live->isChecked() && channel && query && read);
        auto disabled = [&] {
            for (auto name : {"statisticsReadDevice", "statisticsDelete", "statisticsXlsx",
                              "statisticsClear", "statisticsPdf", "statisticsPrint", "eventQuery"})
                if (!find(name) || find(name)->isEnabled())
                    return false;
            return true;
        };
        for (int choice : {-1, 1}) {
            channel->setCurrentIndex(channel->findData(choice));
            EXPECT_SYNC(channel->currentData().toInt() == choice && disabled());
        }
        data.connectDevice(profile.ip, camera.serverPort());
        EXPECT_SYNC(data.connectedPort() == camera.serverPort() && !data.pairedDataReady() && disabled());
        EXPECT_SYNC(waitFor([&] { return camera.hasPendingConnections(); }));
        auto *peer = camera.nextPendingConnection();
        EXPECT_SYNC(peer && !data.pairedDataReady() && disabled());
        data.setBandSession(profile.ip, true);
        EXPECT_SYNC(data.pairedDataReady() && read->isEnabled() && query->isEnabled());
        data.setBandSession(profile.ip, false);
        EXPECT_SYNC(!data.pairedDataReady() && disabled());
        data.setBandSession(profile.ip, true);
        EXPECT_SYNC(data.pairedDataReady() && read->isEnabled() && query->isEnabled());
        peer->abort();
        EXPECT_SYNC(waitFor([&] { return !data.pairedDataReady() && disabled(); }));
        EXPECT_SYNC(data.connectedPort() == camera.serverPort());
        data.stopAll();
        qInfo() << "PASS Windows offline profile and unpaired TCP stay disabled, paired session and retry";

        live->click();
        {
            Store writer(path);
            const QJsonObject object{{"Class", 161}, {"Count", 100}};
            EXPECT_SYNC(writer.ingest(profile.ip, {{"ControlType", "AIInfo"}, {"ObjectCount", 1},
                                                   {"WorkMode", 1}, {"Object", QJsonObject{{"01", object}}}},
                                      nullptr, 1));
        }
        EXPECT_SYNC(!live->isChecked() && disabled());
        live->click();
        EXPECT_SYNC(waitFor([&] { return query->isEnabled() && view->data().classes[0] == 100; }));
        EXPECT_SYNC(!read->isEnabled() && find("statisticsXlsx")->isEnabled());
        auto *source = stats.findChild<QLineEdit *>("journalFilter");
        EXPECT_SYNC(source);
        source->setText("127.0.0.2");
        QDialog blocker(&stats);
        QTimer::singleShot(360, &blocker, &QDialog::reject);
        blocker.exec();
        EXPECT_SYNC(waitFor([&] { return !view->data().query.received; }));
        EXPECT_SYNC(!find("statisticsXlsx")->isEnabled() && query->isEnabled());
        source->clear();
        EXPECT_SYNC(waitFor([&] { return view->data().classes[0] == 100; }));
        qInfo() << "PASS Windows empty dashboard receives second-session counts and deferred filters";
    }
    {
        desk::TargetDashboard compact;
        compact.resize(465, 388);
        auto header = [&](const QString &start) {
            desk::TargetDashboard::Data values;
            values.setRange(start, "2026-12-28", false);
            compact.display(values);
            return compact.grab(QRect(0, 64, compact.width() / 3, 40)).toImage();
        };
        const auto early = header("2024-01-01");
        const auto recent = header("2026-12-22");
        EXPECT_SYNC(!early.isNull() && !recent.isNull());
        if (compact.fontMetrics().inFont('2'))
            EXPECT_SYNC(early != recent);
        EXPECT_SYNC(compact.grab().save(out.filePath("statistics-compact-range.png")));
        qInfo() << "PASS Windows compact dashboard date range header";
    }
#endif
    QSqlQuery q(store.db);
    EXPECT_SYNC(store.error.isEmpty() && q.exec("INSERT INTO event(stamp,source,kind,channel) VALUES"
                                                "('2024-11-21 02:00','127.0.0.1','统计',1),"
                                                "('2024-11-21 02:00','127.0.0.10','统计',1),"
                                                "('2024-11-21 02:00','127.0.0.1','统计',2),"
                                                "('2024-11-21 02:00','127.0.0.1','告警',1),"
                                                "('2024-11-21 02:00','127.0.0.1','逐帧',1)"));
    EXPECT_SYNC(q.exec("INSERT INTO hourly(hour,source,kind,class_id,amount,channel) "
                       "SELECT substr(stamp,1,13),source,kind,161,70,channel FROM event WHERE kind!='告警'"));
    auto scalar = [&](QString sql) {
        QSqlQuery probe(store.db);
        return probe.exec(sql) && probe.next() ? probe.value(0).toLongLong() : -1;
    };
    tofu::TargetHistory::Days days;
    EXPECT_SYNC(legacyDays(days));
    const QString ip = "127.0.0.1";
    QTcpServer server;
    EXPECT_SYNC(server.listen(QHostAddress::LocalHost, 0));
    TofuPage device;
    device.setAutoReconnect(false);
    const auto port = server.serverPort();
    int assigned = 1;
    Journal page(store, false);
    page.bindHistory(&device, [&](const QString &s, int p) { return s == ip && p == port ? assigned : 0; });
    page.resize(1150, 695);
    page.showStatistics();
    page.show();
    device.connectDevice(ip, port);
    EXPECT_SYNC(waitFor([&] { return server.hasPendingConnections(); }));
    auto *peer = server.nextPendingConnection();
    device.setBandSession(ip, true);
    auto *view = page.findChild<desk::TargetDashboard *>("targetDashboard");
    auto *source = page.findChild<QLineEdit *>("journalFilter");
    auto *channel = page.findChild<QComboBox *>("cboxCh");
    auto *from = page.findChild<QDateEdit *>("periodFrom");
    auto *until = page.findChild<QDateEdit *>("periodUntil");
    auto find = [&](const char *name) { return page.findChild<QPushButton *>(name); };
    auto *read = find("statisticsReadDevice"), *erase = find("statisticsDelete"),
         *clear = find("statisticsClear");
    EXPECT_SYNC(read->isEnabled() && find("eventQuery")->isEnabled() && erase->isEnabled() &&
                clear->isEnabled());
    from->setDate(days.firstKey());
    until->setDate(days.lastKey());
    channel->setCurrentIndex(channel->findData(1));
    source->setText(ip);
    find("eventQuery")->click();
    EXPECT_SYNC(peer && view && view->isVisible() && view->data().classes[0] == 70 &&
                read->text() == "上载 AI 数据");
    auto *dlg = device.targetHistory();
    auto *apply = dlg->findChild<QPushButton *>("statisticsApplyDevice");
    auto *fetch = dlg->findChild<QPushButton *>("tofuHistoryRead");
    auto *range = dlg->findChild<QCheckBox *>("tofuHistoryRange");
    auto *status = dlg->findChild<QLabel *>("tofuHistoryStatus");
    store.permissions = 16;
    page.refresh();
    read->click();
    EXPECT_SYNC(!apply->isVisible() && !erase->isVisible() && !clear->isVisible());
    dlg->close();
    store.permissions = 127;
    page.refresh();
    read->click();
    EXPECT_SYNC(dlg->isVisible() && apply->isVisible() && !apply->isEnabled() && !range->isChecked());
    range->click();
    const auto packet = tofu::request(
        0x10, {{"ControlType", "TargetCount"}, {"StartDate", "20241120"}, {"EndDate", "20241121"}});
    auto fetchDays = [&](const tofu::TargetHistory::Days &group) {
        QByteArray received;
        fetch->click();
        if (apply->isEnabled() || !waitFor([&] {
                received += peer->readAll();
                return received.contains(packet);
            }))
            return false;
        QJsonArray payload;
        for (auto it = group.constBegin(); it != group.constEnd(); ++it) {
            QJsonArray hours;
            for (const auto &c : it.value())
                hours.append(QString("%1,%2,%3,%4").arg(c[0]).arg(c[1]).arg(c[2]).arg(c[3]));
            payload.append(QJsonObject{{"date", it.key().toString("yyyyMMdd")}, {"count", hours}});
        }
        peer->write(tofu::request(0x10, {{"ControlType", "TargetCount"}, {"Content", payload}}));
        return waitFor([&] { return fetch->isEnabled(); });
    };
    auto confirm = [&](QPushButton *button, bool yes, std::function<void()> before = {}) {
        QObject lifetime;
        bool seen = false;
        QTimer::singleShot(10, &lifetime, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("missing report confirmation");
            seen = box->defaultButton() == box->button(QMessageBox::No);
            if (button == apply) {
                seen &= box->text().contains(ip) && box->text().contains("通道 1") &&
                        box->grab().save(out.filePath("statistics-sync-confirm.png"));
            }
            if (before)
                before();
            box->button(yes ? QMessageBox::Yes : QMessageBox::No)->click();
        });
        button->click();
        return seen;
    };
    const auto synced = [&] { return scalar("SELECT count(*) FROM hourly WHERE kind='设备日统计'"); };
    EXPECT_SYNC(fetchDays(days) && apply->isEnabled() && !synced() &&
                dlg->grab().save(out.filePath("statistics-sync.png")));
    EXPECT_SYNC(confirm(apply, false) && !synced());
    EXPECT_SYNC(confirm(apply, true, [&] { store.permissions = 16; }) && !synced());
    store.permissions = 127;
    EXPECT_SYNC(confirm(apply, true, [&] { assigned = 2; }) && !synced());
    assigned = 1;
    read->click();
    range->click();
    EXPECT_SYNC(fetchDays(days) && confirm(apply, true) && synced() == 192);
    EXPECT_SYNC(confirm(apply, true) && synced() == 192 && view->isVisible());
    std::array<qint64, 4> totals{};
    for (const auto &c : days.last())
        for (int i = 0; i < 4; ++i)
            totals[i] += c[i];
    EXPECT_SYNC(view->data().classes == totals);
    EXPECT_SYNC(page.grab().save(out.filePath("statistics-synced.png")));
    bool same = false;
    QTimer::singleShot(20, &page, [&] {
        auto *modal = QApplication::activeModalWidget();
        auto *table = modal ? modal->findChild<QTableView *>("statisticsHourlyRows") : nullptr;
        if (!table)
            qFatal("missing hour table");
        auto *model = table->model();
        same = model->columnCount() == 6 && model->rowCount() == 48;
        int row = 0;
        for (auto it = days.constBegin(); it != days.constEnd(); ++it) {
            for (int h = 0; h < 24; ++h) {
                auto get = [&](int c) { return model->index(47 - row, c).data(); };
                same &= get(0).toString() ==
                            it.key().toString(Qt::ISODate) + QString(" %1:00:00").arg(h, 2, 10, QChar('0')) &&
                        get(1).toInt() == 1;
                for (int i = 0; i < 4; ++i)
                    same &= get(i + 2).toInt() == it.value()[h][i];
                ++row;
            }
        }
        same &= modal->grab().save(out.filePath("statistics-synced-table.png"));
        modal->findChild<QPushButton *>("statisticsHourlyClose")->click();
    });
    find("statisticsHourly")->click();
    EXPECT_SYNC(same);
    if (qEnvironmentVariableIsSet("TOFU6_STATS_REFERENCE"))
        qInfo() << "PASS original six-column TargetStatistics 48 x 6 cells via loopback, read-only reference";
    tofu::TargetHistory::Days changed;
    changed[days.lastKey()] = QList<tofu::TargetHistory::Row>(24, {7, 8, 9, 10});
    EXPECT_SYNC(
        fetchDays(changed) &&
        q.exec("CREATE TRIGGER fail_sync BEFORE INSERT ON hourly "
               "WHEN NEW.kind='设备日统计' AND NEW.class_id=163 BEGIN SELECT RAISE(ABORT,'rollback'); END"));
    EXPECT_SYNC(confirm(apply, true) && status->text().contains("失败") && synced() == 192 &&
                view->data().classes == totals && q.exec("DROP TRIGGER fail_sync"));
    EXPECT_SYNC(confirm(apply, true) && view->data().classes[0] == 168 && synced() == 192);
    changed.last().removeLast();
    EXPECT_SYNC(fetchDays(changed) && !apply->isEnabled() && synced() == 192);
    dlg->close();
    device.stopAll();
    EXPECT_SYNC(from->date() == days.lastKey() && until->date() == days.lastKey());
    from->setDate(days.firstKey());
    auto *comparison = page.findChild<QCheckBox *>("statisticsCompare");
    EXPECT_SYNC(!comparison->isChecked());
    comparison->click();
    find("eventQuery")->click();
    EXPECT_SYNC(view->data().classes[0] == 168);
    auto *rows = page.findChild<QTableWidget *>("journalTable");
    EXPECT_SYNC(rows && view->isVisible());
    source->setText("  " + ip + "  ");
    find("eventQuery")->click();
    EXPECT_SYNC(view->data().classes[0] == 168 && rows->rowCount() == 1);
    source->setText("127.0");
    find("eventQuery")->click();
    EXPECT_SYNC(view->data().classes[0] == 238 && rows->rowCount() == 2);
    source->setText("   ");
    find("eventQuery")->click();
    EXPECT_SYNC(!view->data().classes[0] && !rows->rowCount());
    source->clear();
    find("eventQuery")->click();
    EXPECT_SYNC(view->data().classes[0] == 238);
    channel->setCurrentIndex(channel->findData(-1));
    EXPECT_SYNC(view->data().classes[0] == 308);
    source->setText("  " + ip + "  ");
    channel->setCurrentIndex(channel->findData(1));
    find("eventQuery")->click();
    auto removeDay = [&](bool choose, bool yes, std::function<void()> before = {}) {
        QObject guard;
        bool selected = false, approved = false;
        QTimer::singleShot(10, &guard, [&] {
            auto *picker = QApplication::activeModalWidget();
            auto *date = picker ? picker->findChild<QDateEdit *>("statisticsDeleteDate") : nullptr;
            if (!date)
                qFatal("missing day selector");
            selected =
                date->date() == days.lastKey() && picker->grab().save(out.filePath("statistics-day.png"));
            if (choose)
                QTimer::singleShot(20, &guard, [&] {
                    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                    if (!box)
                        qFatal("missing delete confirmation");
                    approved = box->text().contains("2024-11-21") && box->text().contains(ip) &&
                               box->defaultButton() == box->button(QMessageBox::No);
                    if (before)
                        before();
                    box->button(yes ? QMessageBox::Yes : QMessageBox::No)->click();
                });
            picker->findChild<QPushButton *>(choose ? "statisticsDateOk" : "statisticsDateCancel")->click();
        });
        erase->click();
        return selected && choose == approved;
    };
    EXPECT_SYNC(removeDay(false, false) && removeDay(true, false) && synced() == 192);
    EXPECT_SYNC(removeDay(true, true, [&] { store.permissions = 16; }) && synced() == 192);
    store.permissions = 127;
    page.refresh();
    EXPECT_SYNC(removeDay(true, true) && synced() == 96 && !view->data().query.received &&
                view->data().comparison.received);
    EXPECT_SYNC(scalar("SELECT count(*) FROM event") == 5 &&
                scalar("SELECT sum(amount) FROM hourly "
                       "WHERE kind='统计'") == 210 &&
                scalar("SELECT count(*) FROM device_hourly") == 48);
    source->clear();
    channel->setCurrentIndex(channel->findData(-1));
    find("eventQuery")->click();
    EXPECT_SYNC(view->data().classes[0] == 140 && confirm(clear, false) && synced() == 96);
    EXPECT_SYNC(confirm(clear, true,
                        [&] {
                            if (!q.exec("UPDATE hourly SET amount=80 WHERE kind='统计' AND channel=2"))
                                qFatal("failed to simulate concurrent update");
                        }) &&
                synced() == 96);
    EXPECT_SYNC(confirm(clear, true) && !synced() && !view->data().query.received &&
                !view->data().comparison.received && scalar("SELECT count(*) FROM event") == 5 &&
                scalar("SELECT count(*) FROM device_hourly") == 48);
    EXPECT_SYNC(find("eventQuery")->isEnabled());
    EXPECT_SYNC(q.exec("UPDATE hourly SET amount=amount+4 WHERE kind='统计' AND channel=2"));
    find("eventQuery")->click();
    EXPECT_SYNC(view->data().classes[0] == 4 &&
                scalar("SELECT sum(amount) FROM hourly WHERE kind='逐帧'") == 70);
    page.findChild<QCheckBox *>("statisticsDetails")->click();
    EXPECT_SYNC(page.findChild<QTableWidget *>("journalTable")->rowCount() == 3);
    qInfo()
        << "PASS dashboard day sync, duplicate and partial replay, six-column query, rollback, confirmation,"
           " permissions, date delete, clear, concurrent changes, later increments and raw record protection";
    return true;
#undef EXPECT_SYNC
}
