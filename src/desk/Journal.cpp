#include "Journal.h"
#include "DeskPolicy.h"
#include "LogReport.h"
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <algorithm>

class Histogram : public QWidget {
  public:
    bool statistics = false;
    QMap<int, qint64> totals;
    QList<qint64> hours;
    Histogram() {
        setMinimumHeight(142);
        setMaximumHeight(202);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#393f48"));
        p.setRenderHint(QPainter::Antialiasing);
        const int mid = width() * 55 / 100;
        p.setPen(QColor("#eef4fa"));
        p.drawText(14, 23, "接收时段分布  ·  本地小时");
        p.drawText(mid + 18, 23, "类别计数  ·  原始 Class 编号");
        if (hours.isEmpty() || totals.isEmpty()) {
            p.drawText(rect(), Qt::AlignCenter, "当前筛选范围内没有类别数据");
            return;
        }
        qint64 peak = qMax<qint64>(1, *std::max_element(hours.cbegin(), hours.cend()));
        qreal step = (mid - 76) / 24.0;
        const int bottom = height() - 25;
        p.setPen(QColor("#bac5cf"));
        p.drawText(10, 50, QString::number(peak));
        p.drawLine(46, bottom, mid - 15, bottom);
        for (int i = 0; i < 24; i++) {
            int h = int((bottom - 36) * double(hours[i]) / peak);
            p.fillRect(QRectF(48 + i * step, bottom - h, qMax(2., step - 3), h), QColor("#46abc7"));
            if (i % 3 == 0)
                p.drawText(int(48 + i * step), bottom + 17, QString::number(i));
        }
        QList<int> sorted = totals.keys();
        std::sort(sorted.begin(), sorted.end(),
                  [&](int a, int b) { return totals.value(a) > totals.value(b); });
        const auto max = qMax<qint64>(1, totals.value(sorted.front()));
        const int n = qMin(5, int(sorted.size()));
        for (int i = 0; i < n; i++) {
            int y = 34 + i * ((height() - 34) / n);
            auto value = totals.value(sorted[i]);
            const auto name = statistics ? desk::classLabel(sorted[i]) : QString::number(sorted[i]);
            p.drawText(mid + 18, y + 13,
                       sorted[i] < 0 ? QString("未提供")
                                     : fontMetrics().elidedText(name, Qt::ElideRight, 70));
            int amount = int(qMax(1, width() - mid - 176) * double(value) / max);
            p.fillRect(mid + 92, y + 3, amount, 10, QColor(i % 2 ? "#399ad2" : "#47b5a8"));
            p.drawText(mid + 98 + amount, y + 13, QString::number(value));
        }
    }
};

Journal::Journal(Store &s, bool isLog, QWidget *parent) : QWidget(parent), store(s), logs(isLog) {
    setObjectName(logs ? "journalLogs" : "journalEvents");
    auto *main = new QHBoxLayout(this);
    main->setContentsMargins(5, 5, 5, 5);
    auto *v = new QVBoxLayout;
    main->addLayout(v, 1);
    const auto today = QDate::currentDate();
    from = new QDateEdit(today.addDays(-6));
    until = new QDateEdit(today);
    for (auto *d : {from, until}) {
        d->setCalendarPopup(true);
        d->setDisplayFormat("yyyy-MM-dd");
    }
    source = new QLineEdit;
    source->setPlaceholderText(logs ? "地址或日志关键词" : "来源地址");
    category = new QComboBox;
    if (logs)
        category->addItems({"所有模块", "系统", "设备档案", "视频", "设备控制", "告警", "地图", "ONVIF"});
    else
        category->addItems({"逐帧", "统计", "告警"});
    from->setObjectName("periodFrom");
    until->setObjectName("periodUntil");
    for (int i = 0; i < category->count(); ++i)
        category->setItemData(i, category->itemText(i));
    category->setObjectName("journalCategory");
    source->setObjectName("journalFilter");
    source->setClearButtonEnabled(true);
    auto *search = new QPushButton("查询");
    const QString keyPrefix = logs ? "journal" : "event";
    search->setObjectName(keyPrefix + "Query");
    search->setProperty("primary", true);
    auto *save = new QPushButton("导出 CSV");
    csvButton = save;
    save->setObjectName(keyPrefix + "Csv");
    if (logs) {
        auto *side = new QFrame;
        side->setObjectName("side");
        side->setFixedWidth(243);
        main->addWidget(side);
        auto *pane = new QVBoxLayout(side);
        pane->setSpacing(10);
        auto *head = new QLabel("日志查询");
        head->setAlignment(Qt::AlignCenter);
        head->setProperty("section", true);
        pane->addWidget(head);
        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->addRow("日志类型", category);
        fromEnabled = new QCheckBox("开始时间");
        untilEnabled = new QCheckBox("结束时间");
        fromEnabled->setObjectName("useFrom");
        untilEnabled->setObjectName("useUntil");
        form->addRow(fromEnabled, from);
        form->addRow(untilEnabled, until);
        for (auto *d : {from, until}) {
            d->setEnabled(false);
            d->setMinimumWidth(110);
        }
        connect(fromEnabled, &QCheckBox::toggled, from, &QWidget::setEnabled);
        connect(untilEnabled, &QCheckBox::toggled, until, &QWidget::setEnabled);
        pane->addLayout(form);
        pane->addWidget(source);
        auto *tools = new QGridLayout;
        auto button = [&](QString name, QString id, int row, int col) {
            auto *b = new QPushButton(name);
            b->setObjectName(id);
            tools->addWidget(b, row, col);
            return b;
        };
        tools->addWidget(search, 0, 0);
        auto *reset = button("重置", "journalReset", 0, 1);
        auto *print = button("打印", "journalPrint", 1, 0);
        auto *pdf = button("导出 PDF", "journalPdf", 1, 1);
        auto *excel = button("导出 Excel", "journalXlsx", 2, 1);
        tools->addWidget(save, 2, 0);
        auto *del = button("删除所选", "journalDelete", 3, 0);
        auto *clear = button("清空筛选结果", "journalClear", 3, 1);
        if (!(store.permissions & 64)) {
            del->hide();
            clear->hide();
        }
        pane->addLayout(tools);
        pane->addStretch();
        auto *hint = new QLabel("导出和打印包含符合条件的全部日志。日期未勾选时不限制该端。");
        hint->setWordWrap(true);
        hint->setStyleSheet("font-size:12px;color:#cad4df");
        pane->addWidget(hint);
        connect(reset, &QPushButton::clicked, this, [=] {
            QSignalBlocker block(category), start(from), end(until);
            from->setDate(QDate::currentDate().addDays(-6));
            until->setDate(QDate::currentDate());
            fromEnabled->setChecked(false);
            untilEnabled->setChecked(false);
            category->setCurrentIndex(0);
            source->clear();
            page = 0;
            refresh();
        });
        connect(print, &QPushButton::clicked, this, [this] { printLogs(false); });
        connect(pdf, &QPushButton::clicked, this, [this] { printLogs(true); });
        connect(excel, &QPushButton::clicked, this, [this] {
            if (!validRange()) {
                refresh();
                return;
            }
            const auto path =
                QFileDialog::getSaveFileName(this, "导出筛选日志", "logs.xlsx", "Excel (*.xlsx)");
            if (!path.isEmpty() && !LogReport::excel(path, query(true)))
                QMessageBox::warning(this, "导出失败", "未能生成 Excel，检查文件路径和可用空间。");
        });
        connect(del, &QPushButton::clicked, this, [this] { deleteLogs(false); });
        connect(clear, &QPushButton::clicked, this, [this] { deleteLogs(true); });
    } else {
        auto *filter = new QHBoxLayout;
        v->addLayout(filter);
        filter->addWidget(from);
        filter->addWidget(new QLabel("至"));
        filter->addWidget(until);
        filter->addWidget(category);
        filter->addWidget(source, 1);
        filter->addWidget(search);
        filter->addWidget(save);
    }
    summary = new QLabel;
    summary->setWordWrap(true);
    v->addWidget(summary);
    if (!logs) {
        statisticsTools = new QWidget;
        auto *actions = new QHBoxLayout(statisticsTools);
        actions->setContentsMargins(0, 0, 0, 0);
        auto *note = new QLabel("统计报表按本机接收小时、来源和类别汇总");
        note->setWordWrap(true);
        actions->addWidget(note, 1);
        auto output = [&](QString label, QString key, int mode) {
            auto *button = new QPushButton(label);
            button->setObjectName("statistics" + key);
            actions->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, mode] { outputStatistics(mode); });
        };
        output("打印", "Print", 0);
        output("导出 PDF", "Pdf", 1);
        output("导出 Excel", "Xlsx", 2);
        v->addWidget(statisticsTools);
        chart = new Histogram;
        v->addWidget(chart);
    }
    rows = new QTableWidget;
    rows->setObjectName("journalTable");
    rows->setColumnCount(logs ? 4 : 5);
    rows->setHorizontalHeaderLabels(
        logs ? QStringList{"本机时间", "模块", "来源", "日志内容"}
             : QStringList{"本机接收时间", "来源", "图号", "类别编号 × 数量", "确认"});
    rows->setSelectionBehavior(QAbstractItemView::SelectRows);
    rows->setSelectionMode(QAbstractItemView::SingleSelection);
    rows->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rows->verticalHeader()->hide();
    rows->setAlternatingRowColors(true);
    rows->setShowGrid(logs);
    rows->verticalHeader()->setDefaultSectionSize(25);
    rows->setColumnWidth(0, 195);
    rows->setColumnWidth(1, 130);
    rows->setColumnWidth(2, logs ? 136 : 115);
    rows->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    if (!logs)
        rows->setColumnWidth(4, 85);
    v->addWidget(rows, 1);
    if (logs) {
        detail = new QPlainTextEdit;
        detail->setReadOnly(true);
        detail->setMaximumHeight(65);
        detail->setPlaceholderText("选择一行查看完整日志内容");
        v->addWidget(detail);
        connect(rows, &QTableWidget::itemSelectionChanged, this, &Journal::showEvent);
    } else {
        detail = new QPlainTextEdit;
        detail->setReadOnly(true);
        detail->setMaximumHeight(105);
        detail->setPlaceholderText("选择记录查看原始 AIInfo 或通知详情");
        v->addWidget(detail);
        connect(rows, &QTableWidget::itemSelectionChanged, this, &Journal::showEvent);
    }
    auto *foot = new QHBoxLayout;
    auto *live = new QCheckBox("自动更新");
    live->setObjectName(keyPrefix + "Live");
    live->setChecked(true);
    foot->addWidget(live);
    if (!logs) {
        deleteStats = new QPushButton("按条件删除");
        clearStats = new QPushButton("清空统计");
        deleteStats->setObjectName("statisticsDelete");
        clearStats->setObjectName("statisticsClear");
        deleteStats->setToolTip("按起止日期及完整来源删除本机统计。来源留空时包含全部来源。");
        clearStats->setToolTip("清空本机所有日期、所有来源的统计，忽略当前筛选条件。");
        foot->addWidget(deleteStats);
        foot->addWidget(clearStats);
        connect(deleteStats, &QPushButton::clicked, this, [this] { deleteStatistics(false); });
        connect(clearStats, &QPushButton::clicked, this, [this] { deleteStatistics(true); });
        ack = new QPushButton("确认所选告警");
        ack->setObjectName("acknowledgeAlarm");
        ack->setEnabled(false);
        foot->addWidget(ack);
        connect(ack, &QPushButton::clicked, this, [this] {
            auto *item = rows->item(rows->currentRow(), 0);
            if (!item || !item->isSelected() || category->currentData().toString() != "告警")
                return;
            QSqlQuery q(store.db);
            q.prepare("UPDATE event SET ack=1 WHERE kind='告警' AND ack=0 AND id=?");
            const auto id = item->data(Qt::UserRole);
            q.addBindValue(id);
            if (!q.exec()) {
                summary->setText(q.lastError().text());
                return;
            }
            if (q.numRowsAffected() == 1)
                store.log("告警", "本地确认告警 #" + id.toString(),
                          rows->item(rows->currentRow(), 1)->text());
            refresh();
        });
        connect(category, &QComboBox::currentIndexChanged, ack,
                [this] { ack->setVisible(category->currentData().toString() == "告警"); });
        ack->hide();
    }
    prev = new QPushButton("上一页");
    next = new QPushButton("下一页");
    position = new QLabel;
    position->setObjectName("journalPosition");
    first = new QPushButton("首页");
    first->setObjectName(keyPrefix + "First");
    last = new QPushButton("末页");
    last->setObjectName(keyPrefix + "Last");
    destination = new QSpinBox;
    destination->setRange(1, 1);
    destination->setObjectName("journalDestination");
    jump = new QPushButton("跳转");
    jump->setObjectName(keyPrefix + "Jump");
    next->setObjectName(keyPrefix + "Next");
    prev->setObjectName(keyPrefix + "Previous");
    foot->addStretch();
    foot->addWidget(position);
    for (auto *b : {first, prev, next, last})
        foot->addWidget(b);
    foot->addWidget(destination);
    foot->addWidget(jump);
    connect(first, &QPushButton::clicked, this, [this] {
        page = 0;
        refresh();
    });
    connect(last, &QPushButton::clicked, this, [this] {
        page = destination->maximum() - 1;
        refresh();
    });
    connect(jump, &QPushButton::clicked, this, [this] {
        page = destination->value() - 1;
        refresh();
    });
    v->addLayout(foot);
    auto reset = [this] {
        page = 0;
        refresh();
    };
    connect(prev, &QPushButton::clicked, this, [this] {
        if (page > 0)
            --page;
        refresh();
    });
    connect(next, &QPushButton::clicked, this, [this] {
        ++page;
        refresh();
    });
    connect(category, &QComboBox::currentTextChanged, this, reset);
    for (auto *date : {from, until})
        connect(date, &QDateEdit::dateChanged, this, reset);
    if (logs)
        for (auto *box : {fromEnabled, untilEnabled})
            connect(box, &QCheckBox::toggled, this, reset);
    auto *typing = new QTimer(this);
    typing->setSingleShot(true);
    connect(typing, &QTimer::timeout, this, [this] {
        if (isVisible() && page == 0 && !QApplication::activeModalWidget())
            refresh();
    });
    connect(source, &QLineEdit::textChanged, this, [this, typing] {
        page = 0;
        if (statisticsTools && category->currentData().toString() == "统计") {
            statisticsTools->setEnabled(false);
            csvButton->setEnabled(false);
        }
        typing->start(220);
    });
    connect(search, &QPushButton::clicked, this, reset);
    connect(source, &QLineEdit::returnPressed, this, reset);
    connect(save, &QPushButton::clicked, this, &Journal::exportData);
    timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(900);
    connect(&s, &Store::appended, this, [=] {
        if (isVisible() && !page && live->isChecked() && !timer->isActive())
            timer->start();
    });
    connect(timer, &QTimer::timeout, this, [=] {
        if (live->isChecked() && isVisible() && page == 0 && !QApplication::activeModalWidget())
            refresh();
    });
    refresh();
}
void Journal::showStatistics() {
    if (logs)
        return;
    timer->stop();
    const auto today = QDate::currentDate();
    {
        QSignalBlocker mode(category), start(from), end(until), filter(source);
        category->setCurrentIndex(category->findData("统计"));
        from->setDate(today.addDays(-1));
        until->setDate(today);
        source->clear();
        page = 0;
    }
    refresh();
}
void Journal::showAlarm(qint64 id) {
    if (logs)
        return;
    timer->stop();
    {
        QSignalBlocker b(category), start(from), end(until);
        category->setCurrentIndex(category->findData("告警"));
        source->clear();
        page = 0;
        if (id) {
            QSqlQuery one(store.db);
            one.prepare("SELECT substr(stamp,1,10) FROM event WHERE kind='告警' AND id=?");
            one.addBindValue(id);
            if (!one.exec() || !one.next()) {
                refresh();
                summary->setText("找不到该告警记录");
                return;
            }
            auto date = QDate::fromString(one.value(0).toString(), Qt::ISODate);
            from->setDate(date);
            until->setDate(date);
            auto before = query(true, true, id);
            if (before.next())
                page = before.value(0).toInt() / 28;
        }
    }
    ack->show();
    refresh();
    if (!id)
        return;
    for (int i = 0; i < rows->rowCount(); ++i) {
        if (rows->item(i, 0)->data(Qt::UserRole).toLongLong() != id)
            continue;
        rows->setCurrentCell(i, 0);
        rows->selectRow(i);
        rows->scrollToItem(rows->item(i, 0));
        showEvent();
        return;
    }
    summary->setText("告警位置已更新，请重试");
}
bool Journal::validRange() const {
    return (logs && (!fromEnabled->isChecked() || !untilEnabled->isChecked())) ||
           from->date() <= until->date();
}
QSqlQuery Journal::query(bool all, bool countOnly, qint64 newerThan) {
    QSqlQuery q(store.db);
    QString sql = countOnly ? "SELECT COUNT(*)"
                  : logs    ? "SELECT id,stamp,module,source,note"
                            : "SELECT id,stamp,source,frame,data,ack";
    sql += logs ? " FROM diary WHERE 1=1" : " FROM event WHERE 1=1";
    if (!logs || fromEnabled->isChecked())
        sql += " AND stamp>=?";
    if (!logs || untilEnabled->isChecked())
        sql += " AND stamp<?";
    if (newerThan)
        sql += " AND id>?";
    if (!logs || category->currentIndex())
        sql += logs ? " AND module=?" : " AND kind=?";
    if (!source->text().isEmpty())
        sql += logs ? " AND (instr(source,?)>0 OR instr(note,?)>0)" : " AND instr(source,?)>0";
    if (!countOnly)
        sql += " ORDER BY id DESC";
    if (!all)
        sql += QString(" LIMIT 29 OFFSET %1").arg(page * 28);
    q.setForwardOnly(true);
    q.prepare(sql);
    if (!logs || fromEnabled->isChecked())
        q.addBindValue(from->date().toString(Qt::ISODate));
    if (!logs || untilEnabled->isChecked())
        q.addBindValue(until->date().addDays(1).toString(Qt::ISODate));
    if (newerThan)
        q.addBindValue(newerThan);
    if (!logs || category->currentIndex())
        q.addBindValue(category->currentData().toString());
    if (!source->text().isEmpty()) {
        q.addBindValue(source->text());
        if (logs)
            q.addBindValue(source->text());
    }
    q.exec();
    return q;
}
// Reports retain the date and source. The histogram combines matching hours across days.
QSqlQuery Journal::hourly(bool report) {
    QSqlQuery q(store.db);
    q.setForwardOnly(true);
    QString sql = report ? "SELECT class_id,hour || ':00',amount,source,"
                           "CASE class_id WHEN 161 THEN ? WHEN 162 THEN ? WHEN 163 THEN ? WHEN 164 THEN ? END"
                         : "SELECT substr(hour,12,2),class_id,SUM(amount)";
    sql += " FROM hourly WHERE hour>=? AND hour<? AND kind=?";
    if (!source->text().isEmpty())
        sql += " AND instr(source,?)>0";
    sql += report ? " ORDER BY hour DESC,source,class_id" : " GROUP BY substr(hour,12,2),class_id";
    q.prepare(sql);
    if (report)
        for (int id = 161; id <= 164; ++id)
            q.addBindValue(desk::classLabel(id));
    q.addBindValue(from->date().toString(Qt::ISODate));
    q.addBindValue(until->date().addDays(1).toString(Qt::ISODate));
    q.addBindValue(category->currentData().toString());
    if (!source->text().isEmpty())
        q.addBindValue(source->text());
    q.exec();
    return q;
}
void Journal::outputStatistics(int mode) {
    if (logs || category->currentData().toString() != "统计" || !validRange() ||
        !statisticsTools->isEnabled())
        return;
    const LogReport::Columns fields{"目标统计",
                                    {"类别", "接收时段（本机）", "计数", "来源", "类别编号与本机别名"}};
    bool ok = true;
    if (!mode) {
        QPrinter printer(QPrinter::HighResolution);
        printer.setPageOrientation(QPageLayout::Landscape);
        printer.setDocName(fields.name);
        QPrintPreviewDialog preview(&printer, this);
        preview.setWindowTitle("打印预览 · 目标统计");
        connect(&preview, &QPrintPreviewDialog::paintRequested, &preview,
                [&](QPrinter *target) { ok = LogReport::render(*target, hourly(true), fields); });
        preview.exec();
    } else {
        const bool pdf = mode == 1;
        const auto file =
            QFileDialog::getSaveFileName(this, "导出目标统计", pdf ? "目标统计.pdf" : "目标统计.xlsx",
                                         pdf ? "PDF (*.pdf)" : "Excel (*.xlsx)");
        if (file.isEmpty())
            return;
        ok = pdf ? LogReport::pdf(file, hourly(true), fields) : LogReport::excel(file, hourly(true), fields);
    }
    if (!ok)
        QMessageBox::warning(this, "输出失败", "请检查统计数据、文件路径或打印机状态。");
}
void Journal::deleteStatistics(bool all) {
    auto allowed = [this] {
        return !logs && category->currentData().toString() == "统计" && store.permissions == 127 &&
               validRange();
    };
    if (!allowed())
        return;
    const auto begin = from->date(), end = until->date();
    const QString address = source->text(), user = store.operatorName;
    // The original channel selector identifies one source. A partial address is
    // useful for searching but must not delete other sources with the same prefix.
    auto run = [&](QString sql, QString timeColumn) {
        sql += " WHERE kind='统计'";
        if (!all) {
            sql += " AND " + timeColumn + ">=? AND " + timeColumn + "<?";
            if (!address.isEmpty())
                sql += " AND source=?";
        }
        QSqlQuery q(store.db);
        q.prepare(sql);
        if (!all) {
            q.addBindValue(begin.toString(Qt::ISODate));
            q.addBindValue(end.addDays(1).toString(Qt::ISODate));
            if (!address.isEmpty())
                q.addBindValue(address);
        }
        q.exec();
        return q;
    };
    auto snapshot = [&] {
        auto q = run("SELECT count(*),max(id) FROM event", "stamp");
        if (!q.next())
            return QPair<qint64, qint64>{-1, -1};
        return qMakePair(q.value(0).toLongLong(), q.value(1).toLongLong());
    };
    const auto before = snapshot();
    if (before.first <= 0) {
        summary->setText(before.first < 0 ? "读取本机统计失败。"
                         : all || address.isEmpty() ? "没有可删除的本机统计。"
                                                   : "没有匹配的本机统计，请填写完整来源地址。");
        return;
    }
    const QString scope = all ? "所有日期、所有来源，忽略当前筛选条件"
                              : QString("%1 至 %2，%3").arg(
                                    begin.toString(Qt::ISODate), end.toString(Qt::ISODate),
                                    address.isEmpty() ? "所有来源" : "来源完全匹配 " + address);
    QMessageBox confirm(QMessageBox::Warning, all ? "清空全部本机统计" : "按条件删除本机统计",
                        QString("将永久删除 %1 条本机统计报文及对应的小时汇总。\n%2\n"
                                "告警和逐帧识别记录会保留。是否继续？").arg(before.first).arg(scope),
                        QMessageBox::Yes | QMessageBox::No, this);
    confirm.setTextFormat(Qt::PlainText);
    confirm.setDefaultButton(QMessageBox::No);
    if (confirm.exec() != QMessageBox::Yes || !allowed() || user != store.operatorName ||
        begin != from->date() || end != until->date() || address != source->text())
        return;
    if (!store.db.transaction()) {
        summary->setText(store.db.lastError().text());
        return;
    }
    // Do not include reports received while the confirmation box was open.
    if (snapshot() != before) {
        store.db.rollback();
        refresh();
        summary->setText("统计记录已变化，未删除。请重新确认。");
        return;
    }
    auto removed = run("DELETE FROM event", "stamp");
    if (!removed.isActive() || removed.numRowsAffected() != before.first ||
        !run("DELETE FROM hourly", "hour").isActive() || !store.db.commit()) {
        store.db.rollback();
        summary->setText("删除失败，统计数据未更改。");
        return;
    }
    store.log("系统", QString("删除本机统计 %1 条，%2").arg(before.first).arg(scope));
    page = 0;
    refresh();
}

void Journal::refresh() {
    bool stats = category->currentData().toString() == "统计",
         alarm = category->currentData().toString() == "告警";
    if (!logs) {
        for (auto *b : {deleteStats, clearStats}) {
            b->setVisible(stats && store.permissions == 127);
            b->setEnabled(stats && store.permissions == 127 && validRange());
        }
        statisticsTools->setVisible(stats);
        statisticsTools->setEnabled(false);
        csvButton->setText(stats ? "原始报文 CSV" : "导出 CSV");
        csvButton->setEnabled(!stats);
        rows->setColumnHidden(2, alarm);
        rows->setColumnHidden(4, !alarm);
        rows->horizontalHeaderItem(3)->setText(alarm ? "告警内容" : "类别编号 × 数量");
        ack->setVisible(alarm);
    }
    if (!validRange()) {
        rows->setRowCount(0);
        detail->clear();
        for (auto *b : {first, last, next, prev, jump})
            b->setEnabled(false);
        position->clear();
        summary->setText("开始日期不能晚于结束日期");
        if (chart)
            chart->hide();
        if (ack)
            ack->setEnabled(false);
        return;
    }
    auto counter = query(true, true);
    if (!counter.next()) {
        summary->setText(counter.lastError().text());
        return;
    }
    const auto count = counter.value(0).toLongLong();
    counter.finish();
    const int pages = int(qMax<qint64>(1, (count + 27) / 28));
    page = qBound(0, page, pages - 1);
    QSqlQuery q = query(false);
    if (q.lastError().isValid()) {
        summary->setText(q.lastError().text());
        return;
    }
    QSignalBlocker block(rows);
    const int start = 0;
    int total = 0;
    qint64 sum = 0;
    if (chart) {
        chart->statistics = stats;
        chart->setVisible(!alarm);
        chart->totals.clear();
        chart->hours = QList<qint64>(24, 0);
    }
    // Aggregate from the small hourly table. Never reparse a week's worth of frames on a UI refresh.
    if (chart && !alarm) {
        auto daily = hourly(false);
        if (!daily.isActive()) {
            summary->setText(daily.lastError().text());
            return;
        }
        while (daily.next()) {
            const int h = daily.value(0).toInt();
            const auto n = daily.value(2).toLongLong();
            if (h >= 0 && h < 24)
                chart->hours[h] += n;
            chart->totals[daily.value(1).toInt()] += n;
            sum += n;
        }
        if (stats) {
            statisticsTools->setEnabled(!chart->totals.isEmpty() && !daily.lastError().isValid());
            csvButton->setEnabled(count > 0);
        }
    }
    auto *old = rows->item(rows->currentRow(), 0);
    qlonglong oldId = old ? old->data(Qt::UserRole).toLongLong() : -1;
    int selected = -1;
    rows->setRowCount(0);
    if (detail)
        detail->clear();
    while (q.next()) {
        QStringList cells;
        bool visible = total >= start && total < start + 28;
        if (logs)
            cells = {q.value(1).toString(), q.value(2).toString(), q.value(3).toString(),
                     q.value(4).toString()};
        else {
            const auto details = QJsonDocument::fromJson(q.value(4).toByteArray()).object();
            const auto values = Store::counts(details, stats);
            const auto alarmText =
                details.value("ControlType") == "Alarm8089" ? "EB 92 04 设备告警图" : "0C 01 设备告警";
            QStringList labels;
            for (auto it = values.cbegin(); it != values.cend(); ++it) {
                if (visible)
                    labels << QString("%1 × %2")
                                  .arg(it.key() < 0 ? "未知"
                                       : stats      ? desk::classLabel(it.key())
                                                    : QString::number(it.key()))
                                  .arg(it.value());
            }
            cells = {q.value(1).toString(), q.value(2).toString(), q.value(3).toString(),
                     alarm ? alarmText : labels.join("    "),
                     alarm ? (q.value(5).toBool() ? "已确认" : "待确认") : "—"};
        }
        if (visible) {
            int row = rows->rowCount();
            rows->insertRow(row);
            for (int i = 0; i < cells.size(); ++i)
                rows->setItem(row, i, new QTableWidgetItem(cells[i]));
            rows->item(row, 0)->setData(Qt::UserRole, q.value(0));
            if (q.value(0).toLongLong() == oldId)
                selected = row;
        }
        ++total;
    }
    if (selected >= 0) {
        rows->setCurrentCell(selected, 0);
        rows->selectRow(selected);
    }
    block.unblock();
    showEvent();
    if (chart)
        chart->update();
    prev->setEnabled(page > 0);
    next->setEnabled(total > start + 28);
    first->setEnabled(page > 0);
    last->setEnabled(page + 1 < pages);
    jump->setEnabled(pages > 1);
    destination->setRange(1, pages);
    if (!destination->hasFocus())
        destination->setValue(page + 1);
    position->setText(
        QString("第 %1 / %2 页    共 %3 条").arg(count ? page + 1 : 0).arg(count ? pages : 0).arg(count));
    if (logs)
        summary->setText(QString("本页 %1 条记录  ·  每页 28 条").arg(rows->rowCount()));
    else if (alarm)
        summary->setText(QString("本页 %1 条设备告警  ·  确认状态仅保存在本机").arg(rows->rowCount()));
    else
        summary->setText(QString("本页 %1 条报文    筛选合计 %2 %3    ·    %4")
                             .arg(rows->rowCount())
                             .arg(sum)
                             .arg(stats ? "计数" : "目标框")
                             .arg(stats ? "按报文合计 161–164，重复上报会重复计入"
                                        : "同一目标跨帧重复计入，类别显示原始编号"));
}
void Journal::showEvent() {
    auto *item = rows->item(rows->currentRow(), 0);
    const bool selected = item && item->isSelected();
    auto *lastCell = rows->item(rows->currentRow(), logs ? 3 : 4);
    if (ack)
        ack->setEnabled(selected && lastCell && category->currentData().toString() == "告警" &&
                        lastCell->text() == "待确认");
    if (!selected || !lastCell) {
        detail->clear();
        return;
    }
    if (logs) {
        detail->setPlainText(rows->item(rows->currentRow(), 3)->text());
        return;
    }
    QSqlQuery q(store.db);
    q.prepare("SELECT data FROM event WHERE id=?");
    q.addBindValue(item->data(Qt::UserRole));
    if (q.exec() && q.next())
        detail->setPlainText(QString::fromUtf8(QJsonDocument::fromJson(q.value(0).toByteArray()).toJson()));
}
QString Journal::csv(QString s) {
    if (!s.trimmed().isEmpty() && QString("+-=@").contains(s.trimmed().front()))
        s.prepend('\'');
    return "\"" + s.replace("\"", "\"\"") + "\"";
}
void Journal::exportData() {
    if (!validRange()) {
        refresh();
        return;
    }
    const auto file =
        QFileDialog::getSaveFileName(this, "导出筛选结果", logs ? "logs.csv" : "events.csv", "CSV (*.csv)");
    if (file.isEmpty())
        return;
    if (!saveCsv(file))
        QMessageBox::warning(this, "导出失败", "数据库读取或写入失败。");
}
bool Journal::saveCsv(const QString &file) {
    if (!validRange())
        return false;
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    out.write("\xef\xbb\xbf");
    out.write(logs ? "ID,本机时间,模块,来源,内容\r\n" : "ID,本机时间,来源,图号,原始消息,已确认\r\n");
    auto q = query(true);
    while (q.next()) {
        QStringList fields;
        for (int i = 0; i < (logs ? 5 : 6); ++i)
            fields << csv(q.value(i).toString());
        out.write((fields.join(',') + "\r\n").toUtf8());
    }
    return !q.lastError().isValid() && out.commit();
}

void Journal::printLogs(bool pdf) {
    if (!validRange()) {
        refresh();
        return;
    }
    bool ok = false;
    if (pdf) {
        auto path = QFileDialog::getSaveFileName(this, "导出日志", "logs.pdf", "PDF (*.pdf)");
        if (path.isEmpty())
            return;
        ok = LogReport::pdf(path, query(true));
    } else {
        QPrinter printer(QPrinter::HighResolution);
        printer.setPageOrientation(QPageLayout::Landscape);
        printer.setDocName("TOFU6指挥系统 · 操作日志");
        QPrintPreviewDialog dialog(&printer, this);
        dialog.setObjectName("tablePreview");
        dialog.setWindowTitle("打印预览 · 操作日志");
        ok = true;
        connect(&dialog, &QPrintPreviewDialog::paintRequested, &dialog,
                [&](QPrinter *target) { ok = LogReport::render(*target, query(true)); });
        dialog.exec();
    }
    if (!ok)
        QMessageBox::warning(this, "输出失败", "请检查日志、文件路径或打印机状态。");
}

void Journal::deleteLogs(bool filtered) {
    if (!(store.permissions & 64))
        return;
    if (!logs || !validRange()) {
        refresh();
        return;
    }
    if (filtered)
        refresh();
    auto *selected = rows->item(rows->currentRow(), 0);
    if (!filtered && (!selected || !selected->isSelected())) {
        summary->setText("请先选择一条日志");
        return;
    }
    QList<qint64> ids;
    if (filtered) {
        auto q = query(true);
        while (q.next())
            ids << q.value(0).toLongLong();
        if (q.lastError().isValid()) {
            summary->setText(q.lastError().text());
            return;
        }
    } else
        ids << selected->data(Qt::UserRole).toLongLong();
    if (ids.isEmpty()) {
        summary->setText("没有符合筛选条件的日志");
        return;
    }
    const auto title = filtered ? "清空筛选结果" : "删除所选日志";
    const auto note =
        QString("将永久删除本机 %1 条日志。设备档案、告警和录像会保留。是否继续？").arg(ids.size());
    if (QMessageBox::question(this, title, note, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
        QMessageBox::Yes)
        return;
    if (!store.db.transaction()) {
        summary->setText(store.db.lastError().text());
        return;
    }
    QSqlQuery remove(store.db);
    remove.prepare("DELETE FROM diary WHERE id=?");
    for (auto id : ids) {
        remove.bindValue(0, id);
        if (!remove.exec()) {
            store.db.rollback();
            summary->setText(remove.lastError().text());
            return;
        }
    }
    if (!store.db.commit()) {
        store.db.rollback();
        summary->setText("日志删除失败");
        return;
    }
    refresh();
}
