#include "Journal.h"
#include <algorithm>

class Histogram : public QWidget {
  public:
    QMap<int, qint64> totals;
    QList<qint64> hours;
    Histogram() {
        setMinimumHeight(142);
        setMaximumHeight(202);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#f0f5f7"));
        p.setRenderHint(QPainter::Antialiasing);
        const int mid = width() * 55 / 100;
        p.setPen(QColor("#29485b"));
        p.drawText(14, 23, "接收时段分布  ·  本地小时");
        p.drawText(mid + 18, 23, "类别计数  ·  原始 Class 编号");
        if (hours.isEmpty() || totals.isEmpty()) {
            p.drawText(rect(), Qt::AlignCenter, "当前筛选范围内没有类别数据");
            return;
        }
        qint64 peak = qMax<qint64>(1, *std::max_element(hours.cbegin(), hours.cend()));
        qreal step = (mid - 76) / 24.0;
        const int bottom = height() - 25;
        p.setPen(QColor("#708897"));
        p.drawText(10, 50, QString::number(peak));
        p.drawLine(46, bottom, mid - 15, bottom);
        for (int i = 0; i < 24; i++) {
            int h = int((bottom - 36) * double(hours[i]) / peak);
            p.fillRect(QRectF(48 + i * step, bottom - h, qMax(2., step - 3), h), QColor("#118678"));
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
            p.drawText(mid + 18, y + 13, sorted[i] < 0 ? QString("未提供") : QString::number(sorted[i]));
            int amount = int(qMax(1, width() - mid - 176) * double(value) / max);
            p.fillRect(mid + 92, y + 3, amount, 10, QColor(i % 2 ? "#399ad2" : "#117d76"));
            p.drawText(mid + 98 + amount, y + 13, QString::number(value));
        }
    }
};

Journal::Journal(Store &s, bool isLog, QWidget *parent) : QWidget(parent), store(s), logs(isLog) {
    auto *v = new QVBoxLayout(this);
    auto *filter = new QHBoxLayout;
    v->addLayout(filter);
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
    auto *search = new QPushButton("筛选");
    auto *save = new QPushButton("导出 CSV");
    filter->addWidget(from);
    filter->addWidget(new QLabel("至"));
    filter->addWidget(until);
    filter->addWidget(category);
    filter->addWidget(source, 1);
    filter->addWidget(search);
    filter->addWidget(save);
    summary = new QLabel;
    summary->setWordWrap(true);
    v->addWidget(summary);
    if (!logs) {
        chart = new Histogram;
        v->addWidget(chart);
    }
    rows = new QTableWidget;
    rows->setColumnCount(logs ? 4 : 5);
    rows->setHorizontalHeaderLabels(
        logs ? QStringList{"本机时间", "模块", "来源", "日志内容"}
             : QStringList{"本机接收时间", "来源", "图号", "类别编号 × 数量", "确认"});
    rows->setSelectionBehavior(QAbstractItemView::SelectRows);
    rows->setSelectionMode(QAbstractItemView::SingleSelection);
    rows->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rows->verticalHeader()->hide();
    rows->setAlternatingRowColors(true);
    rows->setShowGrid(false);
    rows->setColumnWidth(0, 195);
    rows->setColumnWidth(1, 130);
    rows->setColumnWidth(2, 115);
    rows->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    if (!logs)
        rows->setColumnWidth(4, 85);
    v->addWidget(rows, 1);
    if (!logs) {
        detail = new QPlainTextEdit;
        detail->setReadOnly(true);
        detail->setMaximumHeight(105);
        detail->setPlaceholderText("选择记录查看原始 AIInfo 或通知详情");
        v->addWidget(detail);
        connect(rows, &QTableWidget::itemSelectionChanged, this, &Journal::showEvent);
    }
    auto *foot = new QHBoxLayout;
    auto *live = new QCheckBox("自动更新");
    live->setChecked(true);
    foot->addWidget(live);
    if (!logs) {
        auto *ack = new QPushButton("确认所选告警");
        foot->addWidget(ack);
        connect(ack, &QPushButton::clicked, this, [this] {
            auto *item = rows->item(rows->currentRow(), 0);
            if (!item || category->currentText() != "告警")
                return;
            QSqlQuery q(store.db);
            q.prepare("UPDATE event SET ack=1 WHERE kind='告警' AND id=?");
            q.addBindValue(item->data(Qt::UserRole));
            if (q.exec()) {
                store.log("告警", "本地确认告警");
                refresh();
            }
        });
        connect(category, &QComboBox::currentTextChanged, ack,
                [ack](const QString &text) { ack->setVisible(text == "告警"); });
        ack->hide();
    }
    prev = new QPushButton("上一页");
    next = new QPushButton("下一页");
    position = new QLabel;
    foot->addStretch();
    foot->addWidget(prev);
    foot->addWidget(position);
    foot->addWidget(next);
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
        if (live->isChecked() && isVisible())
            refresh();
    });
    refresh();
}
void Journal::showAlarm() {
    category->setCurrentText("告警");
    refresh();
}
QSqlQuery Journal::query(bool all) {
    QSqlQuery q(store.db);
    QString sql = logs ? "SELECT id,stamp,module,source,note FROM diary"
                       : "SELECT id,stamp,source,frame,data,ack FROM event";
    sql += " WHERE stamp>=? AND stamp<?";
    if (!logs || category->currentIndex())
        sql += logs ? " AND module=?" : " AND kind=?";
    if (!source->text().isEmpty())
        sql += logs ? " AND (instr(source,?)>0 OR instr(note,?)>0)" : " AND instr(source,?)>0";
    sql += " ORDER BY id DESC";
    if (!all)
        sql += QString(" LIMIT 29 OFFSET %1").arg(page * 28);
    q.setForwardOnly(true);
    q.prepare(sql);
    q.addBindValue(from->date().toString(Qt::ISODate));
    q.addBindValue(until->date().addDays(1).toString(Qt::ISODate));
    if (!logs || category->currentIndex())
        q.addBindValue(category->currentText());
    if (!source->text().isEmpty()) {
        q.addBindValue(source->text());
        if (logs)
            q.addBindValue(source->text());
    }
    q.exec();
    return q;
}
void Journal::refresh() {
    bool stats = category->currentText() == "统计", alarm = category->currentText() == "告警";
    QSqlQuery q = query(false);
    if (q.lastError().isValid()) {
        summary->setText(q.lastError().text());
        return;
    }
    const int start = 0;
    int total = 0;
    qint64 sum = 0;
    if (chart) {
        chart->setVisible(!alarm);
        chart->totals.clear();
        chart->hours = QList<qint64>(24, 0);
    }
    // Aggregate from the small hourly table. Never reparse a week's worth of frames on a UI refresh.
    if (chart && !alarm) {
        QSqlQuery daily(store.db);
        QString sql = "SELECT substr(hour,12,2),class_id,SUM(amount) FROM hourly "
                      "WHERE hour>=? AND hour<? AND kind=?";
        if (!source->text().isEmpty())
            sql += " AND instr(source,?)>0";
        daily.prepare(sql + " GROUP BY substr(hour,12,2),class_id");
        daily.addBindValue(from->date().toString(Qt::ISODate));
        daily.addBindValue(until->date().addDays(1).toString(Qt::ISODate));
        daily.addBindValue(category->currentText());
        if (!source->text().isEmpty())
            daily.addBindValue(source->text());
        if (!daily.exec()) {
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
            const auto values =
                Store::counts(QJsonDocument::fromJson(q.value(4).toByteArray()).object(), stats);
            QStringList labels;
            for (auto it = values.cbegin(); it != values.cend(); ++it) {
                if (visible)
                    labels << QString("%1 × %2")
                                  .arg(it.key() < 0 ? "未知" : QString::number(it.key()))
                                  .arg(it.value());
            }
            cells = {q.value(1).toString(), q.value(2).toString(), q.value(3).toString(),
                     alarm ? "0C 01 设备告警" : labels.join("    "),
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
    if (selected >= 0)
        rows->selectRow(selected);
    if (chart)
        chart->update();
    prev->setEnabled(page > 0);
    next->setEnabled(total > start + 28);
    position->setText(QString("第 %1 页").arg(page + 1));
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
    if (!item)
        return;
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
    const auto file =
        QFileDialog::getSaveFileName(this, "导出筛选结果", logs ? "logs.csv" : "events.csv", "CSV (*.csv)");
    if (file.isEmpty())
        return;
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, "导出失败", out.errorString());
        return;
    }
    out.write("\xef\xbb\xbf");
    out.write(logs ? "ID,本机时间,模块,来源,内容\r\n" : "ID,本机时间,来源,图号,原始消息,已确认\r\n");
    auto q = query(true);
    while (q.next()) {
        QStringList fields;
        for (int i = 0; i < (logs ? 5 : 6); ++i)
            fields << csv(q.value(i).toString());
        out.write((fields.join(',') + "\r\n").toUtf8());
    }
    if (q.lastError().isValid() || !out.commit())
        QMessageBox::warning(this, "导出失败", "数据库读取或写入失败。");
}
