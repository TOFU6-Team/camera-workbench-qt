#include "Journal.h"
#include "ConsoleStyle.h"
#include "DeskPolicy.h"
#include "LogReport.h"
#include "JournalOutput.h"
#include "Language.h"
#include "Operators.h"
#include "TargetDashboard.h"
#include "TargetSheet.h"
#include "TargetLedger.h"
#include "tofu/TargetHistory.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <QHostAddress>
#include <algorithm>

namespace {
// Old and new diary rows use the same module names. Retain the original module
// and classify it without scanning free-form text or rewriting historical logs.
const QString logTypeSql =
    "CASE WHEN module IN ('告警','报警日志') THEN '报警日志' "
    "WHEN module IN ('设备控制','ONVIF','设备日志') THEN '设备日志' "
    "WHEN module IN ('设备档案','地图','用户操作') THEN '用户操作' ELSE '运行日志' END";
// Keep the physical columns stable for row selection, deletion and the detail pane.
void formatLogTable(QTableWidget *table, bool original) {
    table->setProperty("originalLog", original);
    const QStringList labels =
        original ? QStringList{"时间", "序号", "备注", "内容", "通道", "类型", "用户"}
                 : QStringList{"本机时间", "模块", "来源", "日志内容", "通道", "日志类型", "用户"};
    auto *head = table->horizontalHeader();
    head->setMinimumSectionSize(original ? 50 : 72);
    const QList<int> order = original ? QList<int>{1, 0, 6, 4, 5, 3, 2} : QList<int>{0, 6, 4, 5, 1, 2, 3};
    const QList<int> widths =
        original ? QList<int>{160, 60, 90, 400, 100, 100, 120} : QList<int>{195, 88, 126, 260, 82, 90, 94};
    table->setColumnHidden(4, false);
    for (int i = 0; i < order.size(); ++i) {
        head->moveSection(head->visualIndex(order[i]), i);
        table->horizontalHeaderItem(i)->setText(ui::text(labels[i]));
        if (i != 3)
            table->setColumnWidth(i, widths[i]);
    }
    table->setColumnHidden(4, original);
    table->setAlternatingRowColors(!original);
}
QString channelColumn(const Store &store) {
    return store.postgres() ? "CASE channel WHEN 0 THEN '未绑定' ELSE CAST(channel AS TEXT) END"
                            : "CASE channel WHEN 0 THEN '未绑定' ELSE channel END";
}

QString sourceFilter(const QString &input) {
    const auto trimmed = input.trimmed();
    // Never widen a whitespace-only filter to all sources, including on deletion.
    return trimmed.isEmpty() ? input : trimmed;
}
QString sourceClause(bool dashboard, const QString &source) {
    // Qt also accepts abbreviated IPv4 (e.g. 127.0). Preserve fragment searches,
    // but don't pick up .10 when searching for a complete .1 device address.
    const QHostAddress address(source);
    const bool complete =
        address.protocol() == QAbstractSocket::IPv6Protocol ||
        (address.protocol() == QAbstractSocket::IPv4Protocol && address.toString() == source);
    return dashboard && complete ? " AND source=?" : " AND instr(source,?)>0";
}
QString channelLabel(int n) {
    if (n < 0)
        return ui::text("全部通道");
    return n ? ui::text("通道 %1").arg(n) : ui::text("未绑定通道");
}

// Match full local calendar days with half-open bounds on the indexed timestamp.
QString dateClause(const QString &column, bool compare) {
    const QString span = "(" + column + ">=? AND " + column + "<?)";
    return compare ? " AND (" + span + " OR " + span + ")" : " AND " + span;
}

void bindDates(QSqlQuery &q, const QDate &from, const QDate &until, bool compare) {
    q.addBindValue(from.toString(Qt::ISODate));
    if (compare) {
        q.addBindValue(from.addDays(1).toString(Qt::ISODate));
        q.addBindValue(until.toString(Qt::ISODate));
    }
    q.addBindValue(until.addDays(1).toString(Qt::ISODate));
}
} // namespace

class Histogram : public QWidget {
  public:
    desk::TargetDashboard *dashboard = nullptr;
    QHBoxLayout *filter = nullptr;
    QVector<QPushButton *> outputs;
    std::function<void(bool)> arrange;
    bool original = false;
    void enableOutput(bool enabled) {
        for (auto *button : outputs)
            button->setEnabled(enabled && (button != outputs.last() || original));
    }
    QCheckBox *details = nullptr;
    QLabel *untilLabel = nullptr;
    bool statistics = false;
    QMap<int, qint64> totals;
    QList<qint64> hours, secondHours;
    QString dayOne, dayTwo;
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
        const QColor blue("#46abc7"), gold("#edb45a");
        const bool split = !secondHours.isEmpty();
        if (split) {
            p.fillRect(14, 12, 10, 10, blue);
            p.drawText(30, 23, dayOne);
            p.fillRect(150, 12, 10, 10, gold);
            p.drawText(166, 23, dayTwo);
        } else
            p.drawText(14, 23, ui::text("接收时段分布  ·  本地小时"));
        p.drawText(mid + 18, 23, ui::text(split ? "两日类别合计" : "类别计数  ·  原始 Class 编号"));
        if (hours.isEmpty() || totals.isEmpty()) {
            p.drawText(rect(), Qt::AlignCenter, ui::text("当前筛选范围内没有类别数据"));
            return;
        }
        qint64 peak = qMax<qint64>(1, *std::max_element(hours.cbegin(), hours.cend()));
        if (split)
            peak = qMax(peak, *std::max_element(secondHours.cbegin(), secondHours.cend()));
        qreal step = (mid - 76) / 24.0;
        const int bottom = height() - 25;
        p.setPen(QColor("#bac5cf"));
        p.drawText(10, 50, QString::number(peak));
        p.drawLine(46, bottom, mid - 15, bottom);
        for (int i = 0; i < 24; i++) {
            const auto bar = [&](qint64 count, bool second, QColor color) {
                const auto h = count ? qMax(1., (bottom - 36) * double(count) / peak) : 0.;
                const auto w = split ? step / 2 : step;
                p.fillRect(QRectF(48 + i * step + (second ? w : 0), bottom - h, qMax(2., w - 2), h), color);
            };
            bar(hours[i], false, blue);
            if (split)
                bar(secondHours[i], true, gold);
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
                       sorted[i] < 0 ? ui::text("未提供")
                                     : fontMetrics().elidedText(name, Qt::ElideRight, 70));
            int amount = int(qMax(1, width() - mid - 176) * double(value) / max);
            p.fillRect(mid + 92, y + 3, amount, 10, QColor(i % 2 ? "#399ad2" : "#47b5a8"));
            p.drawText(mid + 98 + amount, y + 13, QString::number(value));
        }
    }
};

Journal::Journal(Store &s, bool isLog, QWidget *parent, bool loadNow)
    : QWidget(parent), store(s), logs(isLog) {
    setObjectName(logs ? "journalLogs" : "journalEvents");
    auto *main = new QHBoxLayout(this);
    main->setContentsMargins(5, 5, 5, 5);
    auto *v = new QVBoxLayout;
    main->addLayout(v, 1);
    const auto today = QDate::currentDate();
    from = new QDateEdit(logs ? today : today.addDays(-6));
    until = new QDateEdit(logs ? today.addDays(1) : today);
    for (auto *d : {from, until}) {
        d->setCalendarPopup(true);
        d->setDisplayFormat("yyyy-MM-dd");
    }
    source = new QLineEdit;
    source->setPlaceholderText(logs ? "用户、地址或日志关键词" : "来源地址");
    category = new QComboBox;
    if (logs)
        category->addItems(
            {"所有模块", "系统", "设备档案", "视频", "设备控制", "告警", "地图", "ONVIF", "用户操作"});
    else
        category->addItems({"逐帧", "统计", "告警"});
    from->setObjectName("periodFrom");
    until->setObjectName("periodUntil");
    for (int i = 0; i < category->count(); ++i)
        category->setItemData(i, category->itemText(i));
    category->setObjectName("journalCategory");
    channel = new QComboBox;
    channel->setObjectName(logs ? "cboxLogCh" : "cboxCh");
    if (!logs)
        channel->addItem(channelLabel(-1), -1);
    for (int i = 1; i <= VideoPage::ChannelCount; ++i)
        channel->addItem(channelLabel(i), i);
    channel->addItem(channelLabel(0), 0);
    source->setObjectName("journalFilter");
    source->setClearButtonEnabled(true);
    auto *search = new QPushButton("查询");
    searchButton = search;
    const QString keyPrefix = logs ? "journal" : "event";
    search->setObjectName(keyPrefix + "Query");
    search->setProperty("primary", true);
    auto *save = new QPushButton("导出 CSV");
    csvButton = save;
    save->setObjectName(keyPrefix + "Csv");
    QComboBox *outputMode = nullptr;
    if (logs) {
        auto *side = new QFrame;
        side->setObjectName("side");
        side->setFixedWidth(ui::english() ? 278 : 243);
        main->addWidget(side);
        auto *pane = new QVBoxLayout(side);
        pane->setSpacing(6);
        auto *extended = new QWidget;
        auto *extra = new QVBoxLayout(extended);
        extra->setContentsMargins(0, 0, 0, 0);
        auto *filters = new QFormLayout;
        filters->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        useChannel = new QCheckBox("设备通道");
        useChannel->setObjectName("ckLogCh");
        useType = new QCheckBox(ui::english() ? "Log Type" : "日志类型");
        useType->setObjectName("ckLogType");
        logType = new QComboBox;
        logType->setObjectName("cboxLogType");
        for (auto type : {"运行日志", "设备日志", "报警日志", "用户操作"})
            logType->addItem(type, type);
        filters->addRow(useChannel, channel);
        form->addRow(useType, logType);
        filters->addRow("模块", category);
        channel->setEnabled(false);
        // Original controls accept a value before their checkboxes are selected.
        // Only the checkboxes determine whether a condition enters the query.
        connect(useChannel, &QCheckBox::toggled, channel, &QWidget::setEnabled);
        fromEnabled = new QCheckBox(ui::english() ? "Start Date" : "开始时间");
        untilEnabled = new QCheckBox(ui::english() ? "End Date" : "结束时间");
        fromEnabled->setObjectName("useFrom");
        untilEnabled->setObjectName("useUntil");
        form->addRow(fromEnabled, from);
        form->addRow(untilEnabled, until);
        outputMode = new QComboBox;
        outputMode->setObjectName("journalOutputMode");
        outputMode->addItems({"原版格式", "完整明细"});
        outputMode->setToolTip(
            "原版表格隐藏通道，报表保留通道。完整明细另含模块、来源和毫秒。CSV 始终导出完整明细。");
        filters->addRow("显示与输出", outputMode);
        for (auto *d : {from, until})
            d->setMinimumWidth(110);
        connect(fromEnabled, &QCheckBox::toggled, untilEnabled, &QCheckBox::setChecked);
        connect(untilEnabled, &QCheckBox::toggled, fromEnabled, &QCheckBox::setChecked);
        pane->addLayout(form);
        extra->addLayout(filters);
        extra->addWidget(source);
        auto *extraTools = new QGridLayout;
        auto *tools = new QGridLayout;
        tools->setVerticalSpacing(3);
        auto button = [&](QString name, QString id, int row, int col) {
            auto *b = new QPushButton(name);
            b->setObjectName(id);
            (row < 3 ? tools : extraTools)->addWidget(b, row % 3, col);
            return b;
        };
        tools->addWidget(search, 0, 0);
        auto *print = button("打印", "journalPrint", 0, 1);
        auto *pdf = button("PDF", "journalPdf", 1, 0);
        auto *excel = button("XLS", "journalXlsx", 1, 1);
        auto *reset = button("重置", "journalReset", 4, 0);
        extraTools->addWidget(save, 1, 1);
        auto *range = button("删除", "journalDeleteRange", 2, 0);
        auto *everything = button(ui::english() ? "Clear All" : "清空", "journalClearAll", 2, 1);
        auto *del = button("删除所选", "journalDelete", 3, 0);
        auto *clear = button("清空筛选结果", "journalClear", 3, 1);
        range->setToolTip(ui::text("按日期删除…"));
        everything->setToolTip(ui::text("清空全部日志"));
        search->setIcon(console::symbol(console::Search));
        print->setIcon(console::symbol(console::Printer));
        pdf->setIcon(console::symbol(console::PdfFile));
        excel->setIcon(console::symbol(console::Workbook));
        range->setIcon(console::symbol(console::Remove));
        everything->setIcon(console::symbol(console::Trash));
        connect(range, &QPushButton::clicked, this, [this] { deleteLogRange(false); });
        connect(everything, &QPushButton::clicked, this, [this] { deleteLogRange(true); });
        if (!(store.permissions & 64)) {
            range->hide();
            everything->hide();
            del->hide();
            clear->hide();
        }
        pane->addLayout(tools);
        logActions = {save, print, pdf, excel, del, clear};
        pendingNotice = new QLabel(ui::english() ? "Filters changed. Click Search." : "筛选条件已改，请点查询。");
        pendingNotice->setWordWrap(true);
        pendingNotice->hide();
        pane->addWidget(pendingNotice);
        auto *more = new QToolButton;
        more->setObjectName("journalMore");
        more->setCheckable(true);
        more->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        more->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        pane->addWidget(more);
        extra->addLayout(extraTools);
        pane->addWidget(extended);
        extended->hide();
        pane->addStretch();
        auto indicate = [=] {
            const bool active = useChannel->isChecked() || category->currentIndex() || !source->text().isEmpty();
            more->setArrowType(more->isChecked() ? Qt::DownArrow : Qt::RightArrow);
            if (more->isChecked())
                more->setText(ui::text("收起更多筛选与操作"));
            else if (active)
                more->setText(ui::text("更多筛选与操作（已应用）"));
            else if (outputMode->currentIndex())
                more->setText(ui::english() ? "More options · Full details" : "更多筛选与操作 · 完整明细");
            else
                more->setText(ui::text("更多筛选与操作"));
        };
        connect(more, &QToolButton::toggled, extended, &QWidget::setVisible);
        connect(more, &QToolButton::toggled, this, indicate);
        connect(useChannel, &QCheckBox::toggled, this, indicate);
        connect(category, &QComboBox::currentIndexChanged, this, indicate);
        connect(source, &QLineEdit::textChanged, this, indicate);
        connect(outputMode, &QComboBox::currentIndexChanged, this, indicate);
        indicate();
        for (auto *b : {excel, pdf, print, save})
            b->setToolTip("导出和打印包含符合条件的全部日志。开始和结束日期同步启用。");
        connect(reset, &QPushButton::clicked, this, [=] {
            QSignalBlocker block(category), start(from), end(until);
            from->setDate(QDate::currentDate());
            until->setDate(QDate::currentDate().addDays(1));
            fromEnabled->setChecked(false);
            untilEnabled->setChecked(false);
            useChannel->setChecked(false);
            useType->setChecked(false);
            channel->setCurrentIndex(0);
            logType->setCurrentIndex(0);
            category->setCurrentIndex(0);
            source->clear();
            indicate();
            submitQuery();
        });
        connect(print, &QPushButton::clicked, this, [this] { printLogs(false); });
        connect(pdf, &QPushButton::clicked, this, [this] { printLogs(true); });
        connect(outputMode, &QComboBox::currentIndexChanged, this, [this, excel](int index) {
            formatLogTable(rows, index == 0);
            excel->setText(index ? "XLSX" : "XLS");
            refresh();
        });
        connect(excel, &QPushButton::clicked, this, [this] {
            if (!validRange() || pendingFilter())
                return refresh();
            journal::output(this, store, journal::Output::Excel, rows->property("originalLog").toBool(),
                            [this](bool count) { return query(true, count); });
        });
        connect(del, &QPushButton::clicked, this, [this] { deleteLogs(false); });
        connect(clear, &QPushButton::clicked, this, [this] { deleteLogs(true); });
    } else {
        auto *filter = new QHBoxLayout;
        v->addLayout(filter);
        chart = new Histogram;
        chart->filter = filter;
        filter->addWidget(from);
        filter->addWidget(chart->untilLabel = new QLabel("至"));
        filter->addWidget(until);
        compare = new QCheckBox("双日对比");
        compare->setObjectName("statisticsCompare");
        compare->setToolTip("只查询、导出或按条件删除所选两天的统计，跳过中间日期。");
        filter->addWidget(compare);
        filter->addWidget(category);
        filter->addWidget(channel);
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
        auto *note = new QLabel("统计报表按本机接收小时、通道、来源和类别汇总");
        note->setWordWrap(true);
        actions->addWidget(note, 1);
        auto output = [&](QString label, QString key, int mode) {
            auto *button = new QPushButton(label);
            button->setObjectName("statistics" + key);
            chart->outputs << button;
            actions->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, mode] { outputStatistics(mode); });
        };
        output("打印", "Print", 0);
        output("导出 PDF", "Pdf", 1);
        output("导出 Excel", "Xlsx", 2);
        statisticsBar = new QWidget;
        auto *bar = new QHBoxLayout(statisticsBar);
        bar->setContentsMargins(0, 0, 0, 0);
        chart->details = new QCheckBox("报文明细");
        chart->details->setObjectName("statisticsDetails");
        bar->addWidget(chart->details);
        bar->addWidget(statisticsTools, 1);
        readDevice = new QPushButton("读取设备记录…");
        readDevice->setObjectName("statisticsReadDevice");
        readDevice->setEnabled(false);
        bar->addWidget(readDevice);
        auto *saved = new QPushButton("已存设备记录…");
        saved->setObjectName("statisticsDeviceCache");
        connect(saved, &QPushButton::clicked, this, &Journal::viewDeviceHistory);
        bar->addWidget(saved);
        v->addWidget(statisticsBar);
        chart->dashboard = new desk::TargetDashboard;
        v->addWidget(chart->dashboard, 1);
        v->addWidget(chart);
    }
    rows = new QTableWidget;
    rows->setObjectName("journalTable");
    rows->setColumnCount(logs ? 7 : 6);
    rows->setHorizontalHeaderLabels(
        logs ? QStringList{"本机时间", "模块", "来源", "日志内容", "通道", "日志类型", "用户"}
             : QStringList{"本机接收时间", "来源", "图号", "类别编号 × 数量", "确认", "通道"});
    rows->setSelectionBehavior(QAbstractItemView::SelectRows);
    rows->setSelectionMode(QAbstractItemView::SingleSelection);
    rows->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rows->verticalHeader()->hide();
    rows->setAlternatingRowColors(true);
    rows->setShowGrid(logs);
    rows->verticalHeader()->setDefaultSectionSize(25);
    rows->setColumnWidth(0, 195);
    rows->setColumnWidth(1, logs ? 88 : 130);
    rows->setColumnWidth(2, logs ? 126 : 115);
    rows->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    rows->setColumnWidth(4, 82);
    rows->setColumnWidth(5, 90);
    rows->horizontalHeader()->moveSection(logs ? 4 : 5, 1);
    if (logs) {
        formatLogTable(rows, true);
    }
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
        deleteStats->setToolTip("按日期、通道及完整来源删除本机统计。来源留空时包含全部来源。");
        clearStats->setToolTip("清空所有日期、通道和来源的本机统计，忽略当前筛选条件。");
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
                store.log("告警", "本地确认告警 #" + id.toString(), rows->item(rows->currentRow(), 1)->text(),
                          item->data(Qt::UserRole + 1).toInt());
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
    foot->addWidget(first);
    foot->addWidget(prev);
#ifdef Q_OS_WIN
    if (logs) {
        for (int i = 1; i <= 5; ++i) {
            auto *number = new QPushButton;
            number->setObjectName(QString("journalPage%1").arg(i));
            number->setCheckable(true);
            number->setStyleSheet("QPushButton { padding: 1px 3px; min-width: 0; }");
            number->hide();
            pageNumbers << number;
            foot->addWidget(number);
            connect(number, &QPushButton::clicked, this, [this, number] {
                page = number->text().toInt() - 1;
                refresh();
            });
        }
    }
#endif
    foot->addWidget(next);
    foot->addWidget(last);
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
    if (!logs) {
        auto *side = new QFrame;
        side->setObjectName("statisticsSide");
        side->setFixedWidth(ui::english() ? 240 : 210);
        auto *controls = new QVBoxLayout(side);
        controls->setContentsMargins(5, 7, 5, 7);
        auto *options = new QGridLayout;
        auto *queryLabel = new QLabel, *comparisonLabel = new QLabel;
        options->addWidget(new QLabel("设备通道"), 0, 0);
        options->addWidget(queryLabel, 1, 0);
        options->addWidget(comparisonLabel, 2, 0);
        options->setColumnStretch(1, 1);
        controls->addLayout(options);
        auto *buttons = new QGridLayout;
        controls->addLayout(buttons);
        auto *extras = new QVBoxLayout;
        controls->addLayout(extras);
        controls->addStretch();
        main->addWidget(side);
        side->hide();
        auto *print = chart->outputs[0], *pdf = chart->outputs[1], *excel = chart->outputs[2];
        auto *sheet = new QPushButton("小时统计表…");
        sheet->setObjectName("statisticsHourly");
        chart->outputs << sheet;
        controls->insertWidget(2, sheet);
        connect(sheet, &QPushButton::clicked, this, [this] { outputStatistics(3); });
        auto *saved = statisticsBar->findChild<QPushButton *>("statisticsDeviceCache");
        auto *actions = static_cast<QHBoxLayout *>(statisticsTools->layout());
        auto *bar = static_cast<QHBoxLayout *>(statisticsBar->layout());
        // Move the actual controls. The journal and dashboard must share one filter,
        // one permission check and one action per click.
        chart->arrange = [=](bool active) {
            queryLabel->setText(ui::text(compare->isChecked() ? "查询日" : "结束日期"));
            comparisonLabel->setText(ui::text(compare->isChecked() ? "对比日" : "开始日期"));
            if (chart->original == active)
                return;
            chart->original = active;
            pdf->setText(ui::text(active ? "PDF" : "导出 PDF"));
            excel->setText(ui::text(active ? "XLS" : "导出 Excel"));
            deleteStats->setText(ui::text(active ? "删除" : "按条件删除"));
            clearStats->setText(ui::text(active ? "清空" : "清空统计"));
            chart->untilLabel->setVisible(!active);
            if (active) {
                options->addWidget(channel, 0, 1);
                options->addWidget(until, 1, 1);
                options->addWidget(from, 2, 1);
                options->addWidget(compare, 3, 0, 1, 2);
                options->addWidget(source, 4, 0, 1, 2);
                int i = 0;
                for (auto *button : {search, print, pdf, excel, deleteStats, clearStats}) {
                    buttons->addWidget(button, i / 2, i % 2);
                    ++i;
                }
                for (auto *control : QList<QWidget *>{readDevice, saved, save, chart->details, category})
                    extras->addWidget(control);
            } else {
                auto *filter = chart->filter;
                filter->insertWidget(0, from);
                for (auto *control :
                     QList<QWidget *>{until, compare, category, channel, source, search, save})
                    filter->addWidget(control, control == source ? 1 : 0);
                for (auto *button : {print, pdf, excel})
                    actions->addWidget(button);
                bar->insertWidget(0, chart->details);
                bar->addWidget(readDevice);
                bar->addWidget(saved);
                foot->insertWidget(1, deleteStats);
                foot->insertWidget(2, clearStats);
            }
            side->setVisible(active);
            for (auto *control : QList<QWidget *>{from, until, channel, category, source, search, save, print,
                                                  pdf, excel, readDevice, saved})
                control->show();
        };
    }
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
    connect(channel, &QComboBox::currentIndexChanged, this, reset);
    if (compare) {
        connect(compare, &QCheckBox::toggled, this, reset);
        connect(chart->details, &QCheckBox::toggled, this, reset);
    }
    auto filterChanged = [this] {
#ifdef Q_OS_WIN
        // Keep the last Search result during paging, auto-refresh and navigation.
        if (logs) {
            updateLogActions();
            return;
        }
#endif
        submitQuery();
    };
    for (auto *date : {from, until})
        connect(date, &QDateEdit::dateChanged, this, filterChanged);
    if (logs) {
        connect(logType, &QComboBox::currentIndexChanged, this, filterChanged);
        for (auto *box : {fromEnabled, untilEnabled, useType})
            connect(box, &QCheckBox::toggled, this, filterChanged);
        connect(useChannel, &QCheckBox::toggled, this, reset);
    }
    auto *typing = new QTimer(this);
    typing->setSingleShot(true);
    // A modal dialog can outlast either one-shot timer. Keep at most one
    // pending refresh per timer, without applying an unsubmitted log filter.
    auto refreshWhenReady = [this](QTimer *trigger) {
        if (!isVisible() || page != 0)
            return;
        if (auto *modal = QApplication::activeModalWidget(); modal && modal != window()) {
            trigger->start();
            return;
        }
        refresh();
    };
    connect(typing, &QTimer::timeout, this, [=] { refreshWhenReady(typing); });
    connect(source, &QLineEdit::textChanged, this, [this, typing] {
        page = 0;
        if (statisticsTools && category->currentData().toString() == "统计") {
            statisticsTools->setEnabled(false);
            chart->enableOutput(false);
            csvButton->setEnabled(false);
        }
        typing->start(220);
    });
    connect(search, &QPushButton::clicked, this, &Journal::submitQuery);
    connect(source, &QLineEdit::returnPressed, this, &Journal::submitQuery);
    connect(save, &QPushButton::clicked, this, &Journal::exportData);
    timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(900);
    connect(&s, &Store::appended, this, [=] {
        if (!logs && isVisible() && !searchButton->isEnabled())
            updateDashboardActions();
        if (isVisible() && !page && live->isChecked() && !timer->isActive())
            timer->start();
    });
    connect(timer, &QTimer::timeout, this, [=] {
        if (live->isChecked())
            refreshWhenReady(timer);
    });
#ifdef Q_OS_WIN
    if (!logs && !store.serverSchema()) {
        // A separate SQLite session cannot emit this Store's appended signal.
        // Poll only the database version while an empty dashboard cannot be queried.
        auto *watch = new QTimer(this);
        connect(watch, &QTimer::timeout, this, [this, live, version = qint64(-1)]() mutable {
            if (!isVisible() || !chart->original || !live->isChecked() || searchButton->isEnabled() ||
                QApplication::activeModalWidget())
                return;
            QSqlQuery probe(store.db);
            if (!probe.exec("PRAGMA data_version") || !probe.next() || probe.value(0).toLongLong() == version)
                return;
            version = probe.value(0).toLongLong();
            probe.finish();
            updateDashboardActions();
            if (searchButton->isEnabled())
                refresh();
        });
        watch->start(1200);
    }
#endif
    if (loadNow)
        refresh();
}
void Journal::updateDashboardActions(bool allowPair) {
#ifdef Q_OS_WIN
    const bool active = allowPair && historyDevice && historyDevice->pairedDataReady();
    readDevice->setEnabled(historyDevice && (!chart->original || active));
    if (!chart->original) {
        searchButton->setEnabled(true);
        return;
    }
    // Deletion can target a different day. A blank visible day does not mean
    // that the local ledger is empty.
    QSqlQuery local(store.db);
    const bool hasReports = local.exec("SELECT 1 FROM " + desk::targets::reportSource() + " LIMIT 1") &&
                            local.next();
    // Clearing a dashboard keeps local counters. Later increments can arrive
    // through a second database session without emitting Store::appended.
    auto exists = [&](const QString &sql) { return local.exec(sql) && local.next(); };
    searchButton->setEnabled(active || hasReports ||
                             exists("SELECT 1 FROM hourly WHERE kind IN ('统计','报表已清') LIMIT 1"));
    for (auto *button : {deleteStats, clearStats})
        button->setEnabled(hasReports && store.permissions == 127 && validRange());
#else
    Q_UNUSED(allowPair)
#endif
}
// The device does not attach a channel or a request ID. Resolve the live session
// before sending and again before committing a complete response.
void Journal::bindHistory(TofuPage *device, std::function<int(const QString &, int)> resolve) {
    if (!readDevice || !device || !resolve || historyDevice)
        return;
    historyDevice = device;
    readDevice->setEnabled(true);
#ifdef Q_OS_WIN
    updateDashboardActions();
    connect(device, &TofuPage::positionSession, this, [this](const QString &host, int port) {
        // resetBand announces loss before the old host is cleared.
        const bool paired = !host.isEmpty() && port > 0;
        if (chart->original && readDevice->isEnabled() != paired)
            updateDashboardActions(paired);
    });
    connect(device, &QObject::destroyed, this, [this] {
        historyDevice.clear();
        updateDashboardActions(false);
    });
#endif
    connect(readDevice, &QPushButton::clicked, this, [this, device = QPointer<TofuPage>(device), resolve] {
        if (!device || !validRange()) {
            refresh();
            return;
        }
        const auto ip = device->currentHost(), user = store.operatorName;
        const int port = device->connectedPort(), ch = resolve(ip, port);
        auto valid = [self = QPointer<Journal>(this), device, resolve, ip, port, ch, user] {
            if (!self || !device || !self->isVisible() || !Operators::allowed(self->store.permissions, 5) ||
                self->store.operatorName != user || self->category->currentData() != "统计" || ch < 1 ||
                ch > VideoPage::ChannelCount || !port || ip.isEmpty())
                return false;
            const auto address = self->source->text().trimmed();
            return (self->selectedChannel() < 0 || self->selectedChannel() == ch) &&
                   (address.isEmpty() || address == ip) && device->currentHost() == ip &&
                   device->connectedPort() == port && resolve(ip, port) == ch;
        };
        auto persist = [this, valid, ip, port, ch](const tofu::TargetHistory::Days &days) {
            if (!valid() || !store.db.transaction())
                return false;
            QSqlQuery q(store.db);
            bool ok =
                (store.serverSchema() ||
                 q.exec(
                     "CREATE TABLE IF NOT EXISTS device_hourly("
                     "source TEXT NOT NULL,port INTEGER NOT NULL,channel INTEGER NOT NULL,"
                     "day TEXT NOT NULL,hour INTEGER NOT NULL,c1 INTEGER NOT NULL,c2 INTEGER NOT NULL,"
                     "c3 INTEGER NOT NULL,c4 INTEGER NOT NULL,PRIMARY KEY(source,port,channel,day,hour))")) &&
                q.prepare(
                    QStringLiteral("INSERT INTO device_hourly(source,port,channel,day,hour,c1,c2,c3,c4)"
                                   " VALUES(?,?,?,?,?,?,?,?,?) ") +
                    (store.mysql()
                         ? "ON DUPLICATE KEY UPDATE c1=VALUES(c1),c2=VALUES(c2),c3=VALUES(c3),c4=VALUES(c4)"
                         : "ON CONFLICT(source,port,channel,day,hour)"
                           " DO UPDATE SET c1=excluded.c1,c2=excluded.c2,c3=excluded.c3,c4=excluded.c4"));
            for (auto day = days.cbegin(); ok && day != days.cend(); ++day) {
                for (int hour = 0; ok && hour < 24; ++hour) {
                    q.bindValue(0, ip);
                    q.bindValue(1, port);
                    q.bindValue(2, ch);
                    q.bindValue(3, day.key().toString(Qt::ISODate));
                    q.bindValue(4, hour);
                    for (int index = 0; index < 4; ++index)
                        q.bindValue(5 + index, day.value().at(hour)[index]);
                    ok = q.exec();
                }
            }
            if (ok && valid() && store.db.commit())
                return true;
            store.db.rollback();
            return false;
        };
        if (!valid()) {
            summary->setText(ui::text("请连接已绑定的设备，并选择对应通道和完整 IP，或清除筛选。"));
            return;
        }
        tofu::TargetHistory::Apply submit;
        if (chart->original && store.permissions == 127) {
            const auto dbName = store.db.connectionName();
            submit = [this, valid, device, ip, port, ch, dbName](const tofu::TargetHistory::Days &days,
                                                                 const std::function<bool()> &current) {
                const auto allowed = [=] {
                    return current() && valid() && store.permissions == 127 && chart->original &&
                           desk::TargetDashboard::enabled() && store.db.connectionName() == dbName;
                };
                if (!allowed())
                    return ui::text("条件、权限或报表已变化。未修改报表，请重新确认。");
                bool applied = false;
                const auto result = desk::targets::synchronize(device->targetHistory(), store, ip, port, ch,
                                                               days, allowed, applied);
                if (allowed()) {
                    if (applied) {
                        const QSignalBlocker a(from), b(until), c(compare), d(channel), e(source);
                        from->setDate(days.firstKey());
                        until->setDate(days.lastKey());
                        compare->setChecked(days.size() == 2);
                        channel->setCurrentIndex(channel->findData(ch));
                        source->setText(ip);
                        page = 0;
                    }
                    refresh();
                }
                return result;
            };
        }
        if (!device->targetHistory()->openChannel(ip, port, ch, VideoPage::ChannelCount,
                                                  qMin(from->date(), until->date()),
                                                  qMax(from->date(), until->date()), valid, persist, submit))
            summary->setText(
                ui::text("请确认同一设备已登录并接通数据通道。查询进行中请稍候，中断后请重连。"));
    });
}

void Journal::viewDeviceHistory() {
    if (!validRange() || !Operators::allowed(store.permissions, 5))
        return;
    const QString ip = source->text().trimmed();
    const int ch = selectedChannel();
    const QString empty = ui::text("所选日期、来源和通道没有已存设备记录。");
    if (!store.db.tables().contains("device_hourly")) {
        summary->setText(empty);
        return;
    }
    QString sql = "SELECT day,hour,c1,c2,c3,c4,source,port,channel FROM device_hourly WHERE 1=1";
    sql += dateClause("day", comparing());
    if (!ip.isEmpty())
        sql += " AND source=?";
    if (ch >= 0)
        sql += " AND channel=?";
    QSqlQuery q(store.db);
    q.prepare(sql + " ORDER BY day,channel,source,port,hour LIMIT 8785");
    bindDates(q, from->date(), until->date(), comparing());
    if (!ip.isEmpty())
        q.addBindValue(ip);
    if (ch >= 0)
        q.addBindValue(ch);
    if (!q.exec())
        return summary->setText(q.lastError().text());
    QList<QStringList> results;
    QByteArray bytes("Date,Hour,Class1,Class2,Class3,Class4,DeviceIP,DataPort,Channel\r\n");
    while (q.next()) {
        QStringList cells, escaped;
        for (int col = 0; col < 9; ++col) {
            cells << q.value(col).toString();
            escaped << csv(cells.last());
        }
        results.append(cells);
        bytes += (escaped.join(',') + "\r\n").toUtf8();
    }
    if (q.lastError().isValid())
        return summary->setText(q.lastError().text());
    if (results.isEmpty())
        return summary->setText(empty);
    if (results.size() > 8784)
        return summary->setText(ui::text("超过 8784 行，请缩短日期范围或指定来源和通道。"));
    auto *dialog = new QDialog(this);
    dialog->setObjectName("statisticsHistoryDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("已存设备小时记录");
    dialog->resize(920, 520);
    auto *body = new QVBoxLayout(dialog);
    auto *table = new QTableWidget(int(results.size()), 9);
    table->setObjectName("statisticsHistoryRows");
    table->setHorizontalHeaderLabels(
        {"日期", "小时", "Class1", "Class2", "Class3", "Class4", "来源", "数据端口", "通道"});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(6, QHeaderView::ResizeToContents);
    for (int row = 0; row < results.size(); ++row)
        for (int col = 0; col < 9; ++col)
            table->setItem(row, col, new QTableWidgetItem(results.at(row).at(col)));
    body->addWidget(table);
    auto *save = new QPushButton("导出 CSV…");
    save->setObjectName("statisticsHistoryExport");
    body->addWidget(save, 0, Qt::AlignRight);
    connect(save, &QPushButton::clicked, dialog, [this, dialog, bytes, user = store.operatorName] {
        const auto path = QFileDialog::getSaveFileName(dialog, ui::text("导出设备小时统计"),
                                                       "device-hourly.csv", "CSV (*.csv)");
        if (!path.isEmpty() && user == store.operatorName && Operators::allowed(store.permissions, 5) &&
            !tofu::writeFile(path, bytes, false))
            QMessageBox::warning(dialog, "导出失败", "设备记录导出失败。");
    });
    dialog->show();
}

void Journal::showStatistics() {
    if (logs)
        return;
    timer->stop();
    const auto today = QDate::currentDate();
    {
        QSignalBlocker mode(category), start(from), end(until), filter(source), channels(channel);
        const QSignalBlocker compareBlock(compare);
        const QSignalBlocker detailsBlock(chart->details);
        chart->details->setChecked(false);
        compare->setChecked(desk::TargetDashboard::enabled());
        channel->setCurrentIndex(0);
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
        QSignalBlocker b(category), start(from), end(until), channels(channel);
        channel->setCurrentIndex(0);
        category->setCurrentIndex(category->findData("告警"));
        source->clear();
        page = 0;
        if (id) {
            QSqlQuery one(store.db);
            one.prepare("SELECT substr(stamp,1,10) FROM event WHERE kind='告警' AND id=?");
            one.addBindValue(id);
            if (!one.exec() || !one.next()) {
                refresh();
                summary->setText(ui::text("找不到该告警记录"));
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
    summary->setText(ui::text("告警位置已更新，请重试"));
}
Journal::LogFilter Journal::editedFilter() const {
    return {fromEnabled->isChecked() ? from->date() : QDate(),
            untilEnabled->isChecked() ? until->date() : QDate(),
            useType->isChecked() ? logType->currentData().toString() : QString()};
}
bool Journal::pendingFilter() const {
    if (!logs)
        return false;
    const auto edit = editedFilter();
    return edit.start != applied.start || edit.end != applied.end || edit.type != applied.type;
}
void Journal::updateLogActions() {
    const bool pending = pendingFilter();
    pendingNotice->setVisible(pending);
    for (auto *button : logActions)
        button->setEnabled(!pending && validRange());
}
void Journal::submitQuery() {
    if (logs)
        applied = editedFilter();
    page = 0;
    refresh();
}
bool Journal::validRange() const {
    if (logs)
        return !applied.start.isValid() || !applied.end.isValid() || applied.start <= applied.end;
    return (desk::TargetDashboard::enabled() && comparing()) || from->date() <= until->date();
}
int Journal::selectedChannel() const {
    return logs && !useChannel->isChecked() ? -1 : channel->currentData().toInt();
}
bool Journal::comparing() const {
    return compare && compare->isChecked() && category->currentData() == "统计" &&
           from->date() != until->date();
}
QSqlQuery Journal::query(bool all, bool countOnly, qint64 newerThan) {
    QSqlQuery q(store.db);
    const auto bound = selectedChannel();
    const bool byType = logs && !applied.type.isEmpty();
    const auto term = !logs && chart->original ? sourceFilter(source->text()) : source->text();
    QString sql = countOnly ? "SELECT COUNT(*)"
                  : logs ? "SELECT id,stamp,module,source,note," + channelColumn(store) + "," + logTypeSql +
                               ",operator_name"
                         : "SELECT id,stamp,source,frame,data,ack," + channelColumn(store);
    sql += logs ? " FROM diary WHERE 1=1" : " FROM event WHERE 1=1";
    if (logs) {
        if (applied.start.isValid())
            sql += " AND stamp>=?";
        if (applied.end.isValid())
            sql += " AND stamp<?";
    } else
        sql += dateClause("stamp", comparing());
    if (newerThan)
        sql += " AND id>?";
    if (!logs || category->currentIndex())
        sql += logs ? " AND module=?" : " AND kind=?";
    if (bound >= 0)
        sql += " AND channel=?";
    if (byType)
        sql += " AND " + logTypeSql + "=?";
    if (!term.isEmpty())
        sql += logs ? " AND (instr(source,?)>0 OR instr(note,?)>0 OR instr(operator_name,?)>0)"
                    : sourceClause(chart->original, term);
    if (!countOnly)
        sql += " ORDER BY id DESC";
    if (!all)
        sql += QString(" LIMIT 29 OFFSET %1").arg(page * 28);
    if (store.postgres())
        sql.replace("instr(", "strpos(");
    q.setForwardOnly(!store.postgres());
    q.prepare(sql);
    if (logs) {
        if (applied.start.isValid())
            q.addBindValue(applied.start.toString(Qt::ISODate));
        if (applied.end.isValid())
            q.addBindValue(applied.end.addDays(1).toString(Qt::ISODate));
    } else
        bindDates(q, from->date(), until->date(), comparing());
    if (newerThan)
        q.addBindValue(newerThan);
    if (!logs || category->currentIndex())
        q.addBindValue(category->currentData().toString());
    if (bound >= 0)
        q.addBindValue(bound);
    if (byType)
        q.addBindValue(applied.type);
    if (!term.isEmpty()) {
        q.addBindValue(term);
        if (logs) {
            q.addBindValue(term);
            q.addBindValue(term);
        }
    }
    q.exec();
    return q;
}
// Reports retain the date, source and channel. The histogram combines matching hours across days.
QSqlQuery Journal::hourly(bool report) {
    QSqlQuery q(store.db);
    const bool sheet = report && chart->original;
    q.setForwardOnly(!sheet);
    const int bound = selectedChannel();
    QString sql = report
                      ? "SELECT class_id,hour || ':00',amount,source,"
                        "CASE class_id WHEN 161 THEN ? WHEN 162 THEN ? WHEN 163 THEN ? WHEN 164 THEN ? END," +
                            channelColumn(store)
                      : QStringLiteral("SELECT substr(hour,12,2),class_id,SUM(amount),") +
                            (comparing() ? "substr(hour,1,10)" : "MIN(substr(hour,1,10))");
    if (sheet) {
        sql = store.mysql() ? "SELECT CONCAT(hour,':00:00'),channel" : "SELECT hour || ':00:00',channel";
        for (int id = 161; id <= 164; ++id)
            sql += QString(",SUM(CASE WHEN class_id=%1 THEN amount ELSE 0 END)").arg(id);
    } else if (store.mysql())
        sql.replace("hour || ':00'", "CONCAT(hour,':00')");
    // Only the dashboard uses device days. Detail rows, CSV and their hourly
    // exports are always computed from the local receiver's records.
    const bool dashboard = chart->original && category->currentData() == "统计";
    const auto term = dashboard ? sourceFilter(source->text()) : source->text();
    sql += dashboard ? " FROM " + desk::targets::reportSource() + " WHERE 1=1"
                     : QStringLiteral(" FROM hourly WHERE kind=?");
    sql += dateClause("hour", comparing());
    if (!term.isEmpty())
        sql += sourceClause(dashboard, term);
    if (bound >= 0)
        sql += " AND channel=?";
    sql += sheet    ? " AND class_id BETWEEN 161 AND 164 GROUP BY hour,channel ORDER BY hour DESC,channel"
           : report ? " ORDER BY hour DESC,channel,source,class_id"
                    : " GROUP BY substr(hour,12,2),class_id";
    if (!report && comparing())
        sql += ",substr(hour,1,10)";
    if (store.postgres())
        sql.replace("instr(", "strpos(");
    q.prepare(sql);
    if (report && !sheet)
        for (int id = 161; id <= 164; ++id)
            q.addBindValue(desk::classLabel(id));
    if (!dashboard)
        q.addBindValue(category->currentData().toString());
    bindDates(q, from->date(), until->date(), comparing());
    if (!term.isEmpty())
        q.addBindValue(term);
    if (bound >= 0)
        q.addBindValue(bound);
    q.exec();
    return q;
}
void Journal::outputStatistics(int mode) {
    if (logs || category->currentData().toString() != "统计" || !validRange() ||
        !statisticsTools->isEnabled())
        return;
    if (!Operators::allowed(store.permissions, 5))
        return;
    if (chart->original) {
        const auto start = from->date(), end = until->date();
        const auto address = source->text();
        const auto ch = selectedChannel();
        const bool split = comparing();
        desk::outputTargetSheet(
            this, store, mode, start, end, split, [this] { return hourly(true); },
            [=] {
                return chart->original && category->currentData() == "统计" && from->date() == start &&
                       until->date() == end && source->text() == address && selectedChannel() == ch &&
                       comparing() == split;
            });
        return;
    }
    const LogReport::Columns fields{
        "目标统计", {"类别", "接收时段（本机）", "计数", "来源", "类别编号与本机别名", "设备通道"}};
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
    const int bound = selectedChannel();
    const bool split = comparing();
    if (chart->original) {
        const auto valid = [=] {
            return allowed() && chart->original && desk::TargetDashboard::enabled() &&
                   begin == from->date() && end == until->date() && bound == selectedChannel() &&
                   user == store.operatorName && split == comparing() && address == source->text();
        };
        const auto result = desk::targets::erase(this, store, all, end, sourceFilter(address), bound, valid);
        refresh();
        if (!result.isEmpty())
            summary->setText(result);
        return;
    }
    // Search accepts partial addresses, destructive actions require an exact match.
    auto run = [&](QString sql, QString timeColumn) {
        // Reset any dashboard baseline when its underlying local total is deleted.
        sql += timeColumn == "hour" ? " WHERE kind IN ('统计','报表已清')" : " WHERE kind='统计'";
        if (!all) {
            sql += dateClause(timeColumn, split);
            if (!address.isEmpty())
                sql += " AND source=?";
            if (bound >= 0)
                sql += " AND channel=?";
        }
        QSqlQuery q(store.db);
        q.prepare(sql);
        if (!all) {
            bindDates(q, begin, end, split);
            if (!address.isEmpty())
                q.addBindValue(address);
            if (bound >= 0)
                q.addBindValue(bound);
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
        summary->setText(ui::text(before.first < 0           ? "读取本机统计失败。"
                                  : all || address.isEmpty() ? "没有可删除的本机统计。"
                                                             : "没有匹配的本机统计，请填写完整来源地址。"));
        return;
    }
    const auto scopeText = [&](bool display) {
        const auto caption = [display](const QString &s) { return display ? ui::text(s) : s; };
        if (all)
            return caption("所有日期、所有通道和所有来源，忽略当前筛选条件");
        const auto channelName = display     ? channelLabel(bound)
                                 : bound < 0 ? QString("全部通道")
                                 : bound     ? QString("通道 %1").arg(bound)
                                             : QString("未绑定通道");
        return caption(split ? "仅 %1 和 %2 两日，%3，%4" : "%1 至 %2，%3，%4")
            .arg(begin.toString(Qt::ISODate), end.toString(Qt::ISODate), channelName,
                 address.isEmpty() ? caption("所有来源") : caption("来源完全匹配 ") + address);
    };
    const QString scope = scopeText(false); // Audit records retain their original language.
    QMessageBox confirm(QMessageBox::Warning, ui::text(all ? "清空全部本机统计" : "按条件删除本机统计"),
                        ui::text("将永久删除 %1 条本机统计报文及对应的小时汇总。\n%2\n"
                                 "告警和逐帧识别记录会保留。是否继续？")
                            .arg(before.first)
                            .arg(scopeText(true)),
                        QMessageBox::Yes | QMessageBox::No, this);
    confirm.setTextFormat(Qt::PlainText);
    confirm.setDefaultButton(QMessageBox::No);
    if (confirm.exec() != QMessageBox::Yes || !allowed() || user != store.operatorName ||
        begin != from->date() || end != until->date() || address != source->text() ||
        bound != selectedChannel() || split != comparing())
        return;
    if (!store.db.transaction()) {
        summary->setText(store.db.lastError().text());
        return;
    }
    // Do not include reports received while the confirmation box was open.
    if (snapshot() != before) {
        store.db.rollback();
        refresh();
        summary->setText(ui::text("统计记录已变化，未删除。请重新确认。"));
        return;
    }
    auto removed = run("DELETE FROM event", "stamp");
    if (!removed.isActive() || removed.numRowsAffected() != before.first ||
        !run("DELETE FROM hourly", "hour").isActive() || !store.db.commit()) {
        store.db.rollback();
        summary->setText(ui::text("删除失败，统计数据未更改。"));
        return;
    }
    store.log("用户操作", QString("删除本机统计 %1 条，%2").arg(before.first).arg(scope), {},
              all ? 0 : bound);
    page = 0;
    refresh();
}

void Journal::refresh() {
    if (logs)
        updateLogActions();
    bool stats = category->currentData().toString() == "统计",
         alarm = category->currentData().toString() == "告警";
    const bool configured = !logs && stats && desk::TargetDashboard::enabled();
    const bool dashboard = configured && !chart->details->isChecked();
    if (!logs) {
        chart->arrange(dashboard);
        readDevice->setText(
            ui::text(dashboard && store.permissions == 127 ? "上载 AI 数据" : "读取设备记录…"));
        readDevice->setToolTip(ui::text(dashboard && store.permissions == 127
                                            ? "读取当前已登录通道的设备记录，确认后按日应用到仪表盘。"
                                            : "按设备日期读取小时计数，单独保存。"));
        deleteStats->setToolTip(
            ui::text(dashboard ? "另选一天，移除匹配通道和完整来源的报表计数。报文明细保留。"
                               : "按日期、通道及完整来源删除本机统计。来源留空时包含全部来源。"));
        clearStats->setToolTip(ui::text(dashboard
                                            ? "清空所有日期、通道和来源的报表计数。报文明细保留。"
                                            : "清空所有日期、通道和来源的本机统计，忽略当前筛选条件。"));
        chart->details->setVisible(configured);
        chart->untilLabel->setText(ui::text(comparing() ? "与" : "至"));
        if (!dashboard || !validRange())
            chart->dashboard->hide();
        for (auto *widget :
             QList<QWidget *>{rows, detail, first, last, prev, next, destination, jump, position})
            widget->setVisible(!dashboard);
        compare->setVisible(stats);
        for (auto *b : {deleteStats, clearStats}) {
            b->setVisible(stats && store.permissions == 127);
            b->setEnabled(stats && store.permissions == 127 && validRange());
        }
        statisticsBar->setVisible(stats && !dashboard);
        updateDashboardActions();
        chart->enableOutput(false);
        statisticsTools->setEnabled(false);
        csvButton->setText(ui::text(stats ? "原始报文 CSV" : "导出 CSV"));
        csvButton->setEnabled(!stats);
        rows->setColumnHidden(2, alarm);
        rows->setColumnHidden(4, !alarm);
        rows->horizontalHeaderItem(3)->setText(ui::text(alarm ? "告警内容" : "类别编号 × 数量"));
        ack->setVisible(alarm);
    }
    if (!validRange()) {
        rows->setRowCount(0);
        detail->clear();
        for (auto *b : {first, last, next, prev, jump})
            b->setEnabled(false);
        for (auto *number : pageNumbers)
            number->hide();
        position->clear();
        summary->setText(ui::text("开始日期不能晚于结束日期"));
        if (chart)
            chart->hide();
        if (ack)
            ack->setEnabled(false);
        return;
    }
    auto counter = query(true, true);
    if (!counter.next()) {
        if (dashboard)
            chart->dashboard->hide();
        summary->setText(counter.lastError().text());
        return;
    }
    const auto count = counter.value(0).toLongLong();
    counter.finish();
    const int pages = int(qMax<qint64>(1, (count + 27) / 28));
    page = qBound(0, page, pages - 1);
    QSqlQuery q = query(false);
    if (q.lastError().isValid()) {
        if (dashboard)
            chart->dashboard->hide();
        summary->setText(q.lastError().text());
        return;
    }
    QSignalBlocker block(rows);
    const int start = 0;
    int total = 0;
    qint64 sum = 0;
    if (chart) {
        chart->statistics = stats;
        chart->setVisible(!alarm && !dashboard);
        chart->totals.clear();
        chart->hours = QList<qint64>(24, 0);
        chart->secondHours = QList<qint64>(comparing() ? 24 : 0, 0);
        chart->dayOne = from->date().toString(Qt::ISODate);
        chart->dayTwo = until->date().toString(Qt::ISODate);
    }
    // Aggregate from the small hourly table. Never reparse a week's worth of frames on a UI refresh.
    if (chart && !alarm) {
        desk::TargetDashboard::Data series;
        auto daily = hourly(false);
        if (!daily.isActive()) {
            chart->dashboard->hide();
            summary->setText(daily.lastError().text());
            return;
        }
        while (daily.next()) {
            const int h = daily.value(0).toInt();
            const auto n = daily.value(2).toLongLong();
            const bool lastDay = comparing() && daily.value(3).toString() == chart->dayTwo;
            if (dashboard)
                series.add(h, daily.value(1).toInt(), n, comparing() && !lastDay);
            if (h >= 0 && h < 24) {
                if (lastDay)
                    chart->secondHours[h] += n;
                else
                    chart->hours[h] += n;
            }
            chart->totals[daily.value(1).toInt()] += n;
            sum += n;
        }
        if (dashboard) {
            if (daily.lastError().isValid()) {
                chart->dashboard->hide();
                summary->setText(daily.lastError().text());
                return;
            }
            series.setRange(chart->dayOne, chart->dayTwo, comparing());
            chart->dashboard->display(series);
            chart->dashboard->show();
        }
        if (stats) {
            const bool available = !chart->totals.isEmpty() && !daily.lastError().isValid() &&
                                   Operators::allowed(store.permissions, 5);
            statisticsTools->setEnabled(available);
            chart->enableOutput(available);
            csvButton->setEnabled(count > 0 && Operators::allowed(store.permissions, 5));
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
        const int number = q.value(logs ? 5 : 6).toInt();
        if (logs && rows->property("originalLog").toBool())
            cells = {q.value(1).toString().left(19), q.value(0).toString(), QString(),
                     q.value(4).toString(),          channelLabel(number),  ui::text(q.value(6).toString()),
                     q.value(7).toString()};
        else if (logs)
            cells = {q.value(1).toString(), q.value(2).toString(), q.value(3).toString(),
                     q.value(4).toString(), channelLabel(number),  ui::text(q.value(6).toString()),
                     q.value(7).toString()};
        else {
            const auto details = QJsonDocument::fromJson(q.value(4).toByteArray()).object();
            const auto values = Store::counts(details, stats);
            auto alarmText = ui::text(
                details.value("ControlType") == "Alarm8089" ? "EB 92 04 设备告警图" : "0C 01 设备告警");
            if (alarm && details.value("ControlType") == "Alarm8089") {
                const auto skipped = details.value("SnapshotSkipped").toString();
                if (skipped == "interval")
                    alarmText += (ui::english() ? QString(" · Skipped (%1 s interval)") : QString(" · %1 秒间隔内未存图"))
                                     .arg(details.value("SnapshotGapSeconds").toInt());
                else if (skipped == "disabled")
                    alarmText += ui::english() ? " · Snapshots off" : " · 抓图已关闭";
                else if (details.value("Saved").isBool() && !details.value("Saved").toBool())
                    alarmText += ui::english() ? " · Save failed" : " · 存图失败";
            }
            QStringList labels;
            for (auto it = values.cbegin(); it != values.cend(); ++it) {
                if (visible)
                    labels << QString("%1 × %2")
                                  .arg(it.key() < 0 ? ui::text("未知")
                                       : stats      ? desk::classLabel(it.key())
                                                    : QString::number(it.key()))
                                  .arg(it.value());
            }
            cells = {q.value(1).toString(),
                     q.value(2).toString(),
                     q.value(3).toString(),
                     alarm ? alarmText : labels.join("    "),
                     alarm ? ui::text(q.value(5).toBool() ? "已确认" : "待确认") : "—",
                     channelLabel(number)};
        }
        if (visible) {
            int row = rows->rowCount();
            rows->insertRow(row);
            for (int i = 0; i < cells.size(); ++i)
                rows->setItem(row, i, new QTableWidgetItem(cells[i]));
            if (logs && rows->property("originalLog").toBool())
                for (int i = 0; i < cells.size(); ++i)
                    rows->item(row, i)->setTextAlignment(Qt::AlignCenter);
            if (alarm)
                rows->item(row, 4)->setData(Qt::UserRole, !q.value(5).toBool());
            rows->item(row, 0)->setData(Qt::UserRole, q.value(0));
            rows->item(row, 0)->setData(Qt::UserRole + 1, number);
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
    jump->setEnabled(pages > 1 || (!pageNumbers.isEmpty() && count));
    const int firstNumber = qBound(1, page - 1, qMax(1, pages - 4));
    for (int i = 0; i < pageNumbers.size(); ++i) {
        auto *button = pageNumbers.at(i);
        button->setText(QString::number(firstNumber + i));
        button->setChecked(firstNumber + i == page + 1);
        button->setFixedWidth(qMax(27, button->fontMetrics().horizontalAdvance(button->text()) + 12));
        button->setVisible(count && firstNumber + i <= pages);
    }
    destination->setRange(1, pages);
    if (!destination->hasFocus())
        destination->setValue(page + 1);
    position->setText(
        ui::text("第 %1 / %2 页    共 %3 条").arg(count ? page + 1 : 0).arg(count ? pages : 0).arg(count));
    if (logs)
        summary->setText(ui::text("本页 %1 条记录  ·  每页 28 条").arg(rows->rowCount()));
    else if (alarm)
        summary->setText(ui::text("本页 %1 条设备告警  ·  确认状态仅保存在本机").arg(rows->rowCount()));
    else if (dashboard)
        summary->setText(ui::text(comparing()
                                      ? "合计、小时分布和类别占比只显示查询日。小时趋势对比两天。"
                                      : "按所选日期汇总。已应用的设备日统计优先，报文明细单独保留。"));
    else
        summary->setText(ui::text("本页 %1 条报文    筛选合计 %2 %3    ·    %4")
                             .arg(rows->rowCount())
                             .arg(sum)
                             .arg(ui::text(stats ? "计数" : "目标框"))
                             .arg(ui::text(stats ? "按报文合计 161–164，重复上报会重复计入"
                                                 : "同一目标跨帧重复计入，类别显示原始编号")));
}
void Journal::showEvent() {
    auto *item = rows->item(rows->currentRow(), 0);
    const bool selected = item && item->isSelected();
    auto *lastCell = rows->item(rows->currentRow(), logs ? 3 : 4);
    if (ack)
        ack->setEnabled(selected && lastCell && category->currentData().toString() == "告警" &&
                        lastCell->data(Qt::UserRole).toBool());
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
    const auto user = store.operatorName;
    const bool stats = !logs && category->currentData() == "统计";
    const auto file =
        QFileDialog::getSaveFileName(this, "导出筛选结果", logs ? "logs.csv" : "events.csv", "CSV (*.csv)");
    if (file.isEmpty() ||
        (stats && (store.operatorName != user || !Operators::allowed(store.permissions, 5) ||
                   category->currentData() != "统计")))
        return;
    if (!saveCsv(file))
        QMessageBox::warning(this, "导出失败", "数据库读取或写入失败。");
}
bool Journal::saveCsv(const QString &file) {
    if (!validRange() || pendingFilter() ||
        (!logs && category->currentData() == "统计" && !Operators::allowed(store.permissions, 5)))
        return false;
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    out.write("\xef\xbb\xbf");
    out.write(logs ? "ID,本机时间,模块,来源,内容,设备通道,日志类型,用户\r\n"
                   : "ID,本机时间,来源,图号,原始消息,已确认,设备通道\r\n");
    auto q = query(true);
    while (q.next()) {
        QStringList fields;
        for (int i = 0; i < (logs ? 8 : 7); ++i)
            fields << csv(q.value(i).toString());
        out.write((fields.join(',') + "\r\n").toUtf8());
    }
    return !q.lastError().isValid() && out.commit();
}

void Journal::printLogs(bool pdf) {
    if (!validRange() || pendingFilter())
        return refresh();
    journal::output(this, store, pdf ? journal::Output::Pdf : journal::Output::Print,
                    rows->property("originalLog").toBool(),
                    [this](bool count) { return query(true, count); });
}

void Journal::deleteLogs(bool filtered) {
    if (!(store.permissions & 64) || pendingFilter())
        return;
    if (!logs || !validRange()) {
        refresh();
        return;
    }
    if (filtered)
        refresh();
    auto *selected = rows->item(rows->currentRow(), 0);
    if (!filtered && (!selected || !selected->isSelected())) {
        summary->setText(ui::text("请先选择一条日志"));
        return;
    }
    auto scope = [&]() {
        return QVariantList{
            store.operatorName,        selectedChannel(), category->currentData(),  useType->isChecked(),
            logType->currentData(),    source->text(),    fromEnabled->isChecked(), from->date(),
            untilEnabled->isChecked(), until->date()};
    };
    const auto requestedScope = scope();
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
        summary->setText(ui::text("没有符合筛选条件的日志"));
        return;
    }
    const auto title = ui::text(filtered ? "清空筛选结果" : "删除所选日志");
    const auto note =
        ids.size() == 1
            ? ui::text("将永久删除本机 1 条日志。设备档案、告警和录像会保留。是否继续？")
            : ui::text("将永久删除本机 %1 条日志。设备档案、告警和录像会保留。是否继续？").arg(ids.size());
    if (QMessageBox::question(this, title, note, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
            QMessageBox::Yes ||
        !(store.permissions & 64) || pendingFilter() || requestedScope != scope())
        return;
    if (!store.db.transaction()) {
        summary->setText(store.db.lastError().text());
        return;
    }
    QSqlQuery remove(store.db);
    const int bound = selectedChannel();
    remove.prepare(bound >= 0 ? "DELETE FROM diary WHERE id=? AND channel=?"
                              : "DELETE FROM diary WHERE id=?");
    if (bound >= 0)
        remove.bindValue(1, bound);
    for (auto id : ids) {
        remove.bindValue(0, id);
        if (!remove.exec() || remove.numRowsAffected() != 1) {
            store.db.rollback();
            summary->setText(remove.lastError().isValid() ? remove.lastError().text()
                                                          : "日志已变化，未删除。");
            return;
        }
    }
    if (!store.db.commit()) {
        store.db.rollback();
        summary->setText(ui::text("日志删除失败"));
        return;
    }
    refresh();
}

// The original date picker and clear-all command are independent of the report filters.
void Journal::deleteLogRange(bool all) {
    const auto user = store.operatorName;
    auto authorized = [&] { return logs && (store.permissions & 64) && store.operatorName == user; };
    if (!authorized())
        return;
    QDate firstDay = QDate::currentDate(), lastDay = firstDay.addDays(1);
    if (!all) {
        QDialog picker(this);
        picker.setObjectName("journalDateDialog");
        picker.setWindowTitle(ui::text("按日期删除日志"));
        auto *form = new QFormLayout(&picker);
        auto *start = new QDateEdit(firstDay);
        auto *end = new QDateEdit(lastDay);
        start->setObjectName("journalDateFrom");
        end->setObjectName("journalDateUntil");
        for (auto *edit : {start, end}) {
            edit->setDisplayFormat("yyyy-MM-dd");
            edit->setCalendarPopup(true);
            edit->setMinimumWidth(180);
        }
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->addRow("开始时间", start);
        form->addRow("结束时间", end);
        auto *hint = new QLabel;
        form->addRow(hint);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto *ok = buttons->button(QDialogButtonBox::Ok);
        auto *cancel = buttons->button(QDialogButtonBox::Cancel);
        ok->setObjectName("journalDateAccept");
        cancel->setObjectName("journalDateCancel");
        ok->setText(ui::text("确定"));
        cancel->setText(ui::text("取消"));
        form->addRow(buttons);
        auto validate = [=] {
            ok->setEnabled(start->date() <= end->date());
            hint->setText(ui::text(ok->isEnabled() ? "包含首尾两天，忽略日志页的筛选条件。"
                                                   : "开始日期不能晚于结束日期"));
        };
        validate();
        for (auto *edit : {start, end})
            connect(edit, &QDateEdit::dateChanged, &picker, validate);
        connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
        if (picker.exec() != QDialog::Accepted || !authorized() || start->date() > end->date())
            return;
        firstDay = start->date();
        lastDay = end->date();
    }
    auto run = [&](const QString &action) {
        QSqlQuery q(store.db);
        q.prepare(action + " FROM diary WHERE 1=1" + (all ? QString() : dateClause("stamp", false)));
        if (!all)
            bindDates(q, firstDay, lastDay, false);
        q.exec();
        return q;
    };
    auto snapshot = [&]() {
        auto q = run("SELECT count(*),max(id)");
        if (!q.next())
            return QPair<qint64, qint64>{-1, -1};
        return qMakePair(q.value(0).toLongLong(), q.value(1).toLongLong());
    };
    const auto before = snapshot();
    if (before.first <= 0) {
        summary->setText(ui::text(before.first ? "读取日志失败。" : "没有符合筛选条件的日志"));
        return;
    }
    const QString scope = all ? ui::text("所有日期的全部本机日志")
                              : ui::text("%1 至 %2 的全部本机日志（含首尾两天）")
                                    .arg(firstDay.toString(Qt::ISODate), lastDay.toString(Qt::ISODate));
    const QString title = ui::text(all ? "清空全部日志" : "按日期删除日志");
    const QString msg =
        ui::text("%1，共 %2 条。\n忽略当前筛选条件，删除后无法撤销。是否继续？").arg(scope).arg(before.first);
    if (QMessageBox::warning(this, title, msg, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
            QMessageBox::Yes ||
        !authorized())
        return;
    if (!store.db.transaction()) {
        summary->setText(store.db.lastError().text());
        return;
    }
    if (snapshot() != before) {
        store.db.rollback();
        refresh();
        summary->setText(ui::text("日志已变化，未删除。"));
        return;
    }
    auto removed = run("DELETE");
    if (!removed.isActive() || removed.numRowsAffected() != before.first || !store.db.commit()) {
        store.db.rollback();
        summary->setText(ui::text("日志删除失败"));
        return;
    }
    store.log("用户操作", QString("已删除%1，共 %2 条。").arg(scope).arg(before.first));
    page = 0;
    refresh();
}
