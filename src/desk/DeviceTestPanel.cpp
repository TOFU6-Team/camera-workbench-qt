#include "DeviceTestPanel.h"
#include "Language.h"
#include "Store.h"
#include "simulation/Isolation.h"
#include "simulation/MotionCheck.h"
#include "simulation/SimDevice.h"
#include <QtWidgets>
#include <utility>

namespace {
QTableWidget *table(const char *name, QStringList headers, int stretch) {
    auto *view = new QTableWidget(0, headers.size());
    view->setObjectName(name);
    for (auto &text : headers)
        text = ui::text(text);
    view->setHorizontalHeaderLabels(headers);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setAlternatingRowColors(true);
    view->setWordWrap(false);
    view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    view->verticalHeader()->hide();
    view->verticalHeader()->setDefaultSectionSize(qMax(26, view->fontMetrics().height() + 8));
    auto *head = view->horizontalHeader();
    head->setMinimumSectionSize(48);
    head->setSectionResizeMode(QHeaderView::ResizeToContents);
    head->setResizeContentsPrecision(50);
    head->setSectionResizeMode(stretch, QHeaderView::Stretch);
    return view;
}

void cell(QTableWidget *view, int row, int column, const QString &text) {
    auto *item = view->item(row, column);
    if (!item) {
        item = new QTableWidgetItem;
        view->setItem(row, column, item);
    }
    item->setText(text);
    item->setToolTip(text);
}

QPushButton *button(const char *name, const QString &label) {
    auto *b = new QPushButton(ui::text(label));
    b->setAutoDefault(false);
    b->setObjectName(name);
    return b;
}
} // namespace

DeviceTestPanel::DeviceTestPanel(Store &s, QWidget *parent) : QWidget(parent), store(s) {
    setObjectName("deviceTestPanel");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);
    notice = new QLabel(ui::text("勾选测试项，按实际观察手动记录。不会连接设备或发送指令，退出软件后记录清空。"));
    notice->setObjectName("deviceTestNotice");
    notice->setWordWrap(true);
    layout->addWidget(notice);

    controls = new QHBoxLayout;
    refresh = button("deviceTestRefresh", "刷新");
    start = button("deviceTestStart", "开始测试");
    start->setProperty("primary", true);
    stop = button("deviceTestStop", "停止测试");
    status = new QLabel;
    status->setObjectName("deviceTestStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    controls->addWidget(refresh);
    controls->addWidget(status, 1);
    controls->addWidget(start);
    controls->addWidget(stop);
    layout->addLayout(controls);

    auto *split = new QSplitter(Qt::Horizontal);
    split->setChildrenCollapsible(false);
    deviceList = table("deviceTestDevices", {"设备", "地址", "状态"}, 0);
    deviceList->setAccessibleName(ui::text("设备列表"));
    deviceList->horizontalHeaderItem(2)->setToolTip(ui::text("档案启用状态，不代表设备在线。"));
    items = table("deviceTestItems", {"编号", "测试项", "状态", "结果"}, 1);
    items->setAccessibleName(ui::text("测试项"));
    items->setSelectionMode(QAbstractItemView::NoSelection);
    items->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    items->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    items->horizontalHeader()->setStretchLastSection(true);
    manualSteps = {ui::text("初始化"), ui::text("上"), ui::text("下"), ui::text("左"), ui::text("右"),
                   ui::text("变焦 +"), ui::text("变焦 -"), ui::text("聚焦 +"), ui::text("聚焦 -"),
                   ui::text("预置位 100")};
    for (int i = 0; i < manualSteps.size(); ++i)
        checked.append(i);
    simulationSteps = {ui::text("初始化"), ui::text("上"), ui::text("下"), ui::text("左"), ui::text("右"),
                       ui::text("变焦加"), ui::text("变焦减"), ui::text("预置位回调"), ui::text("定位误差")};
    auto *pane = new QWidget;
    auto *checks = new QVBoxLayout(pane);
    checks->setContentsMargins(0, 0, 0, 0);
    checks->setSpacing(2);
    mode = new QTabBar;
    mode->setObjectName("deviceTestMode");
    mode->addTab(ui::text("手动记录"));
    mode->addTab(ui::text("仿真自动核验"));
    mode->hide();
    checks->addWidget(mode);
    checks->addWidget(items);
    split->addWidget(deviceList);
    split->addWidget(pane);
    split->setSizes({320, 540});
    layout->addWidget(split, 7);

    auto *actions = new QHBoxLayout;
    progress = new QProgressBar;
    progress->setObjectName("deviceTestProgress");
    progress->setFormat(ui::text("已记录 %v / %m"));
    progress->setAlignment(Qt::AlignCenter);
    pass = button("deviceTestPass", "正常");
    fail = button("deviceTestFail", "异常");
    unknown = button("deviceTestUnknown", "未确认");
    actions->addWidget(progress, 1);
    actions->addWidget(pass);
    actions->addWidget(fail);
    actions->addWidget(unknown);
    layout->addLayout(actions);

    auto *tabs = new QTabWidget;
    tabs->setObjectName("deviceTestTabs");
    summary = table("deviceTestSummary", {"设备", "结果", "正常", "异常编号", "未确认", "未完成"}, 0);
    log = table("deviceTestLog", {"时间", "设备", "项目", "进度/结果"}, 1);
    tabs->addTab(summary, ui::text("测试汇总"));
    tabs->addTab(log, ui::text("测试日志"));
    layout->addWidget(tabs, 4);

    connect(refresh, &QPushButton::clicked, this, &DeviceTestPanel::reload);
    connect(&store, &Store::devicesChanged, this, &DeviceTestPanel::reload);
    connect(deviceList, &QTableWidget::itemSelectionChanged, this, &DeviceTestPanel::updateView);
    connect(mode, &QTabBar::currentChanged, this, &DeviceTestPanel::updateView);
    connect(items, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (item->column() != 0)
            return;
        if (!recording && mode->currentIndex() == 0) {
            checked.clear();
            for (int i = 0; i < manualSteps.size(); ++i)
                if (items->item(i, 0)->checkState() == Qt::Checked)
                    checked.append(i);
            ++revision;
        }
        updateView();
    });
    connect(start, &QPushButton::clicked, this, [this] { begin(false); });
    connect(stop, &QPushButton::clicked, this, [this] { halt(ui::text("已停止")); });
    connect(pass, &QPushButton::clicked, this, [this] { mark(Verdict::Pass); });
    connect(fail, &QPushButton::clicked, this, [this] { mark(Verdict::Fail); });
    connect(unknown, &QPushButton::clicked, this, [this] { mark(Verdict::Unknown); });
    reload();
}

void DeviceTestPanel::enablePractice(SimDevice &server, int profileId, std::function<bool()> available) {
    if (check || !isolation::simulated() || !profileId || !available)
        return;
    notice->setText(ui::text("自动核验仅向本机虚拟相机发包，结束时恢复姿态与预置位。聚焦无回报，未验证。结果不代表实机。手动记录不发包。"));
    start->setText(ui::text("手动记录"));
    automatic = button("deviceTestSimulate", "仿真自动核验");
    controls->insertWidget(controls->indexOf(stop), automatic);
    canTest = [this, profileId, available = std::move(available), control = server.devicePort(),
               data = server.tofuPort()] {
        const auto *d = selection();
        return d && d->enabled && d->id == profileId && d->kind == "GSS" && d->address == "127.0.0.1" &&
               d->control == control && d->data == data && available();
    };
    check = new MotionCheck(server, canTest, this);
    mode->show();
    mode->setCurrentIndex(1);
    connect(automatic, &QPushButton::clicked, this, [this] { begin(true); });
    connect(check, &MotionCheck::passed, this, [this](const QString &detail) {
        mark(Verdict::Pass, detail);
    });
    connect(check, &MotionCheck::failed, this, [this](const QString &reason) {
        mark(Verdict::Fail, reason);
    });
    auto *guard = new QTimer(this);
    connect(guard, &QTimer::timeout, this, [this] {
        if (!isVisible())
            return;
        automatic->setEnabled(!recording && canTest());
        if (recording && runs.last().practice && !canTest())
            stopPractice();
    });
    guard->start(150);
    updateView();
}

void DeviceTestPanel::stopPractice() {
    if (recording && runs.last().practice)
        halt(ui::text("仿真核验已中止"));
}

void DeviceTestPanel::hideEvent(QHideEvent *event) {
    stopPractice();
    QWidget::hideEvent(event);
}

DeviceTestPanel::Device DeviceTestPanel::Device::fromProfile(const Profile &p) {
    // Keep historical rows independent of editable stream paths, endpoints and notes.
    auto snapshot = QJsonDocument(p.toJson()).toJson(QJsonDocument::Compact);
    return {p.id, p.name, p.ip, p.kind, p.enabled, p.control, p.data,
            QCryptographicHash::hash(snapshot, QCryptographicHash::Sha256)};
}

bool DeviceTestPanel::Device::matches(const Device &other) const {
    return id == other.id && profileStamp == other.profileStamp;
}

bool DeviceTestPanel::confirmSelection() {
    // Another connection to the workspace does not emit this Store's devicesChanged.
    if (const auto *selected = selection()) {
        for (const auto &p : store.profiles())
            if (p.id == selected->id && selected->matches(Device::fromProfile(p)))
                return true;
    }
    const auto reason = ui::text(recording ? "设备档案已变化，已停止记录。" : "档案已变化，请重新选择设备。");
    halt(reason);
    reload();
    status->setText(reason);
    return false;
}

const DeviceTestPanel::Device *DeviceTestPanel::selection() const {
    const auto rows = deviceList->selectionModel()->selectedRows();
    if (rows.size() != 1 || rows.first().row() >= devices.size())
        return nullptr;
    return &devices.at(rows.first().row());
}

const DeviceTestPanel::Run *DeviceTestPanel::latest(bool practice) const {
    if (const auto *d = selection())
        for (auto it = runs.crbegin(); it != runs.crend(); ++it)
            if (it->practice == practice && (practice || it->revision == revision) && it->device.matches(*d))
                return &*it;
    return nullptr;
}

void DeviceTestPanel::reload() {
    const auto *selected = selection();
    const int previous = selected ? selected->id : -1;
    // Preselect only on first population. A removed device must never hand
    // the next Start click to the first remaining row.
    int row = devices.isEmpty() ? 0 : -1;
    {
        QSignalBlocker block(deviceList);
        devices.clear();
        deviceList->setRowCount(0);
        for (const auto &p : store.profiles()) {
            const int i = deviceList->rowCount();
            if (p.id == previous)
                row = i;
            devices.append(Device::fromProfile(p));
            deviceList->insertRow(i);
            cell(deviceList, i, 0, p.name);
            cell(deviceList, i, 1, p.ip);
            cell(deviceList, i, 2, ui::text(p.enabled ? "启用" : "停用"));
            deviceList->item(i, 0)->setData(Qt::UserRole, p.id);
        }
        if (row >= 0 && !devices.isEmpty())
            deviceList->selectRow(row);
        else
            deviceList->setCurrentCell(-1, -1);
    }
    updateView();
}

QString DeviceTestPanel::caption(Verdict answer) {
    if (answer == Verdict::Pass)
        return ui::text("正常");
    return ui::text(answer == Verdict::Fail ? "异常" : "未确认");
}

void DeviceTestPanel::updateView() {
    const auto *device = selection();
    if (recording && (!device || !runs.last().device.matches(*device))) {
        halt(ui::text("设备档案已变化，已停止记录。"));
        status->setText(ui::text("设备档案已变化，已停止记录。"));
        return;
    }
    const bool simulation = recording ? runs.last().practice : check && mode->currentIndex() == 1;
    const auto *run = latest(simulation);
    const int done = run ? run->answers.size() : 0;
    const auto &steps = simulation ? simulationSteps : manualSteps;
    const int count = simulation ? steps.size() : checked.size();
    mode->setEnabled(!recording);
    mode->setTabText(0, ui::text("手动记录 · %1 项").arg(checked.size()));
    mode->setTabText(1, ui::text("仿真核验 · %1 项").arg(simulationSteps.size()));
    deviceList->setEnabled(!recording);
    refresh->setEnabled(!recording);
    start->setEnabled(device && !recording && !checked.isEmpty());
    if (automatic)
        automatic->setEnabled(!recording && canTest());
    stop->setEnabled(recording);
    for (auto *b : {pass, fail, unknown})
        b->setEnabled(recording && !simulation);
    // Qt uses the 0..0 range for a busy animation, not an empty checklist.
    progress->setRange(0, qMax(1, count));
    progress->setFormat(count ? ui::text("已记录 %v / %m") : ui::text("已记录 0 / 0"));
    progress->setValue(done);
    if (devices.isEmpty())
        status->setText(ui::text("未读到设备，请检查档案后刷新。"));
    else if (recording && simulation)
        status->setText(ui::text("仿真核验 %1 / %2 · %3").arg(done + 1).arg(count).arg(steps.at(done)));
    else if (recording) {
        const int index = run->plan.at(done);
        status->setText(ui::text("请记录第 %1 项 · %2").arg(index + 1).arg(steps.at(index)));
    } else if (run && simulation)
        status->setText(run->reason.isEmpty() ? ui::text("%1 项仿真核验通过，聚焦未验证").arg(count) : run->reason);
    else if (run)
        status->setText(ui::text(run->stopped ? "已停止。再次开始将新建一轮记录。" : "本轮记录完成。"));
    else if (!count)
        status->setText(ui::text("请至少勾选一项。"));
    else
        status->setText(ui::text("请选择设备并开始测试。"));

    QSignalBlocker block(items);
    items->setRowCount(steps.size());
    for (int i = 0; i < steps.size(); ++i) {
        const int index = simulation ? i : checked.indexOf(i);
        const bool current = recording && index == done;
        const bool recorded = index >= 0 && index < done;
        cell(items, i, 0, QString::number(i + 1));
        auto *number = items->item(i, 0);
        auto flags = number->flags();
        flags.setFlag(Qt::ItemIsUserCheckable, !simulation && !recording);
        number->setFlags(flags);
        if (simulation)
            number->setData(Qt::CheckStateRole, {});
        else
            number->setCheckState(index < 0 ? Qt::Unchecked : Qt::Checked);
        cell(items, i, 1, steps.at(i));
        const auto state = index < 0               ? "未勾选"
                           : recorded              ? "已记录"
                           : current && simulation ? "仿真中"
                           : current               ? "待记录"
                           : run && (run->stopped || simulation) ? "未完成"
                                                   : "待检";
        cell(items, i, 2, ui::text(state));
        cell(items, i, 3, recorded ? caption(run->answers.at(index)) : QStringLiteral("—"));
        for (int column = 0; column < items->columnCount(); ++column) {
            auto *item = items->item(i, column);
            auto font = items->font();
            font.setBold(current);
            item->setFont(font);
        }
        if (current)
            items->scrollToItem(items->item(i, 1));
    }
}

void DeviceTestPanel::begin(bool practice) {
    const auto *device = selection();
    if (recording || !device || (!practice && checked.isEmpty()) ||
        (practice && (!check || !isVisible() || !canTest())) || !confirmSelection())
        return;
    // Store physical row IDs, not sequential answer numbers. A later change of
    // the manual checkboxes must never relabel an earlier run.
    QList<int> plan;
    if (practice) {
        for (int i = 0; i < simulationSteps.size(); ++i)
            plan.append(i);
    } else {
        plan = checked;
    }
    runs.append({*device, plan, {}, false, practice, {}, revision});
    recording = true;
    {
        QSignalBlocker block(mode);
        mode->setCurrentIndex(practice ? 1 : 0);
    }
    summary->insertRow(summary->rowCount());
    updateSummary();
    appendLog(ui::text(practice ? "仿真自动核验" : "开始测试"), ui::text(practice ? "仿真中" : "记录中"));
    updateView();
    if (practice)
        check->start();
}

void DeviceTestPanel::mark(Verdict answer, const QString &detail) {
    if (!recording || runs.last().practice != !detail.isEmpty() || !confirmSelection())
        return;
    auto &run = runs.last();
    const int index = run.plan.at(run.answers.size());
    run.answers.append(answer);
    recording = run.answers.size() < run.plan.size();
    if (run.practice && answer == Verdict::Fail) {
        recording = false;
        run.reason = detail;
    }
    const auto &steps = run.practice ? simulationSteps : manualSteps;
    appendLog(steps.at(index), detail.isEmpty() ? caption(answer) : caption(answer) + " · " + detail);
    updateSummary();
    updateView();
}

void DeviceTestPanel::halt(const QString &reason) {
    if (!recording)
        return;
    recording = false;
    runs.last().stopped = true;
    if (runs.last().practice) {
        check->cancel();
        runs.last().reason = reason;
    }
    appendLog(ui::text("停止测试"), reason);
    updateSummary();
    updateView();
}

void DeviceTestPanel::updateSummary() {
    const auto &run = runs.last();
    const int row = summary->rowCount() - 1;
    const int passed = run.answers.count(Verdict::Pass);
    const int pending = run.answers.count(Verdict::Unknown);
    QStringList errors;
    for (int i = 0; i < run.answers.size(); ++i)
        if (run.answers.at(i) == Verdict::Fail)
            errors.append(QString::number(run.plan.at(i) + 1));
    const auto result = recording && run.practice ? "仿真中"
                        : recording          ? "记录中"
                        : run.stopped      ? "已停止"
                        : !errors.isEmpty() ? "异常"
                        : pending          ? "未确认"
                                           : "正常";
    cell(summary, row, 0, run.practice ? ui::text("仿真 · %1").arg(run.device.name) : run.device.name);
    summary->item(row, 0)->setToolTip(run.device.name + "\n" + run.device.address);
    cell(summary, row, 1, ui::text(result));
    cell(summary, row, 2, QString::number(passed));
    cell(summary, row, 3, errors.isEmpty() ? QStringLiteral("—") : errors.join(", "));
    cell(summary, row, 4, QString::number(pending));
    cell(summary, row, 5, QString::number(run.plan.size() - run.answers.size()));
    summary->scrollToBottom();
}

void DeviceTestPanel::appendLog(const QString &step, const QString &result) {
    const auto &run = runs.last();
    const int row = log->rowCount();
    log->insertRow(row);
    cell(log, row, 0, QTime::currentTime().toString("HH:mm:ss"));
    cell(log, row, 1, run.practice ? ui::text("仿真 · %1").arg(run.device.name) : run.device.name);
    log->item(row, 1)->setToolTip(run.device.name + "\n" + run.device.address);
    cell(log, row, 2, step);
    cell(log, row, 3, QString("%1 / %2 · %3").arg(run.answers.size()).arg(run.plan.size()).arg(result));
    log->scrollToBottom();
}
