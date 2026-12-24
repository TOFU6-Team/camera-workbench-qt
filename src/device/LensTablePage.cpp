#include "LensTablePage.h"
#include "LensTable.h"
#include "desk/ConsoleStyle.h"
#include <QtSql>
#include <QtWidgets>

using tofu::FirmwareTransfer;

namespace {
// The original compares the weighted first four version fields to 2023.
int blockSize(const QString &fw) {
    if (!QRegularExpression(R"(^[0-9]\.[0-9]\.[0-9]\.[0-9]$)").match(fw).hasMatch())
        return 0;
    return QString(fw).remove('.').toInt() > 2023 ? 1024 : 512;
}
} // namespace

LensTablePage::LensTablePage() {
    setObjectName("lensTablePage");
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(10);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *picker = new QHBoxLayout;
    picker->addWidget(kind = new QComboBox);
    kind->setObjectName("lensTableType");
    kind->addItems(LensTable::types());
    auto button = [this](const QString &name, const QString &text) {
        auto *b = new QPushButton(text, this);
        b->setObjectName("lensTable" + name);
        return b;
    };
    picker->addWidget(choose = button("Choose", "选择 TXT…"));
    picker->addStretch();
    form->addRow("倍率表类型", picker);
    form->addRow("转换结果", file = new QLabel);
    file->setWordWrap(true);
    file->setObjectName("lensTableSummary");
    file->setTextFormat(Qt::PlainText);
    form->addRow("当前设备", address = new QLabel);
    address->setTextFormat(Qt::PlainText);
    form->addRow("本机回连地址", local = new QComboBox);
    local->setObjectName("lensTableLocal");
    local->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    layout->addWidget(sample = new QTableWidget(0, 2), 1);
    sample->setObjectName("lensTablePreview");
    sample->setHorizontalHeaderLabels({"转换后焦距 / 聚焦值", "对应代码"});
    sample->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    sample->setEditTriggers(QAbstractItemView::NoEditTriggers);
    sample->setMinimumHeight(100);
    auto *notes = new QLabel(
        "预览前 100 行。模拟只在本机核对分块和接收摘要。升级会改写设备校准表，需核对机型、镜头和原始备份。");
    notes->setWordWrap(true);
    layout->addWidget(notes);
    auto *actions = new QHBoxLayout;
    actions->addWidget(test = button("Test", "模拟传输"));
    actions->addStretch();
    actions->addWidget(cancel = button("Cancel", "取消传输"));
    actions->addWidget(update = button("Upgrade", "倍率表升级…"));
    layout->addLayout(actions);
    layout->addWidget(progress = new QProgressBar);
    progress->setObjectName("lensTableProgress");
    layout->addWidget(status = new QLabel);
    status->setWordWrap(true);
    status->setObjectName("lensTableStatus");
    status->setTextFormat(Qt::PlainText);
    connect(local, &QComboBox::currentIndexChanged, this, [this] { buttons(); });
    connect(kind, &QComboBox::currentIndexChanged, this, [this] { clearFile(); });
    connect(choose, &QPushButton::clicked, this, &LensTablePage::pick);
    connect(test, &QPushButton::clicked, this, [this] { start(true); });
    connect(update, &QPushButton::clicked, this, [this] { start(false); });
    connect(cancel, &QPushButton::clicked, this, [this] {
        if (!transfer.awaitingInstall())
            transfer.cancel("已取消传输，已发送的分块无法撤回。");
    });
    connect(&transfer, &FirmwareTransfer::command, this, [this](int code, const QByteArray &data) {
        buttons();
        if (online)
            emit request(preparedFor, code, data);
    });
    connect(&transfer, &FirmwareTransfer::progress, progress, &QProgressBar::setValue);
    connect(&transfer, &FirmwareTransfer::finished, this,
            [this](const QString &problem, qint64 size, int count, const QByteArray &) {
                const bool remote = online;
                online = false;
                const QString text =
                    !problem.isEmpty()
                        ? problem
                        : (remote ? QString("设备已应答，校准效果需实机核验") : QString("模拟收发一致")) +
                              QString("（%1 字节，%2 块）").arg(size).arg(count);
                status->setText(text);
                buttons();
                if (remote)
                    emit complete(text);
            });
    clearFile();
    setSession({}, {}, false);
}

void LensTablePage::clearFile() {
    ++revision;
    scratch.reset();
    payload = {};
    preparedFor.clear();
    chosen.clear();
    preparedKind = rows = 0;
    sample->setRowCount(0);
    progress->setValue(0);
    file->setText("尚未选择文件");
    status->setText(kind->currentIndex() < 3 ? "每行填写十进制数值 = 十六进制代码。"
                                             : "每行填写十六进制聚焦值 = 对应代码。");
    buttons();
}

void LensTablePage::setSession(const QString &ip, const QByteArray &version, bool ready) {
    const auto v = version.size() == 51 ? QString::fromLatin1(version.mid(1, 7)) : QString();
    if (host != ip || fw != v) {
        ++revision;
        host = ip;
        fw = v;
        block = blockSize(fw);
        local->clear();
        if (!host.isEmpty())
            local->addItems(FirmwareTransfer::interfaces(ip));
        if (local->count() > 1)
            local->setCurrentIndex(-1);
        if (!transfer.active() && !preparedFor.isEmpty() && preparedFor != host) {
            const QString last = status->text();
            clearFile();
            if (host.isEmpty())
                status->setText(last);
        }
    }
    idle = ready;
    address->setText(host.isEmpty() ? "未登录，可在本机模拟"
                     : !block       ? host + "   固件版本无法识别，暂不可升级"
                                    : QString("%1   固件 %2   每块 %3 字节").arg(host, fw).arg(block));
    buttons();
}

void LensTablePage::buttons() {
    const bool free = !transfer.active();
    const bool valid = scratch && preparedKind == kind->currentIndex() + 1 && rows > 0;
    choose->setEnabled(free);
    kind->setEnabled(free);
    test->setEnabled(valid && free);
    cancel->setEnabled(!free && !transfer.awaitingInstall());
    local->setEnabled(free && local->count());
    update->setEnabled(valid && free && idle && block && !host.isEmpty() && !local->currentText().isEmpty() &&
                       preparedFor == host);
}

void LensTablePage::pick() {
    if (transfer.active())
        return;
    const auto token = revision;
    QFileDialog browse(this, "选择倍率表", {}, "倍率表 (*.txt);;所有文件 (*)");
    browse.setOption(QFileDialog::DontUseNativeDialog);
    browse.setFileMode(QFileDialog::ExistingFile);
    browse.setObjectName("lensTablePicker");
    if (!browse.exec() || revision != token || browse.selectedFiles().isEmpty())
        return;
    clearFile();
    chosen = browse.selectedFiles().first();
    scratch = std::make_unique<QTemporaryDir>();
    const QString dst = scratch->filePath("table.db");
    const QString problem = scratch->isValid() ? LensTable::convert(chosen, kind->currentIndex(), dst, rows)
                                               : QString("无法建立临时目录");
    if (!problem.isEmpty() || rows < 1) {
        clearFile();
        status->setText(problem.isEmpty() ? "未找到有效数据" : problem);
        console::showTip(this, status->text());
        return;
    }
    preparedFor = host;
    preparedKind = kind->currentIndex() + 1;
    const QFileInfo db(dst);
    payload = {dst, db.size(), db.lastModified(), preparedKind, block ? block : 512};
    file->setText(QString("%1   %2 行   table.db   %3 字节")
                      .arg(QFileInfo(chosen).fileName())
                      .arg(rows)
                      .arg(payload.size));
    preview();
    buttons();
}

void LensTablePage::preview() {
    const auto id = QUuid::createUuid().toString();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", id);
        db.setConnectOptions("QSQLITE_OPEN_READONLY");
        db.setDatabaseName(payload.path);
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec("SELECT focus,code FROM lsp_focus ORDER BY rowid LIMIT 100")) {
                while (query.next()) {
                    const int row = sample->rowCount();
                    sample->insertRow(row);
                    for (int col : {0, 1})
                        sample->setItem(row, col, new QTableWidgetItem(query.value(col).toString()));
                }
            }
        }
    }
    QSqlDatabase::removeDatabase(id);
    if (sample->rowCount() != qMin(100, rows)) {
        clearFile();
        status->setText("转换结果无法复核，请重新选择文件。");
    } else
        status->setText(host.isEmpty() ? "转换通过。登录设备后请重新选择原表。"
                                       : "转换通过，请核对校准值、表类型与设备。");
}

void LensTablePage::start(bool simulate) {
    if (!(simulate ? test : update)->isEnabled() || transfer.active() || !isVisible())
        return;
    const auto token = revision;
    const auto route = local->currentText();
    if (!simulate) {
        const auto question =
            QString(
                "将向 %1 写入%2表。\n%3　%4 行　固件 %5　%6 字节/块\n设备需回连 %7 的 TCP "
                "5555。请确认镜头、机型、校准表和备份均已核对。错误的表可能导致定位或对焦异常。确定继续吗？")
                .arg(host, kind->currentText(), QFileInfo(chosen).fileName())
                .arg(rows)
                .arg(fw)
                .arg(block)
                .arg(route);
        if (QMessageBox::warning(this, "确认升级倍率表", question, QMessageBox::Yes | QMessageBox::Cancel,
                                 QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        if (token != revision || route != local->currentText() || !update->isEnabled() || !isVisible() ||
            host != preparedFor || transfer.active())
            return;
    }
    progress->setValue(0);
    payload.blockSize = block ? block : 512;
    online = !simulate;
    status->setText(simulate ? "正在本机模拟收发…" : "等待设备确认并回连…");
    if (simulate)
        transfer.simulate(payload);
    else
        transfer.start(payload, host, route);
    buttons();
}

void LensTablePage::result(int code, const QString &issue) {
    if (online) {
        if (issue.isEmpty())
            status->setText(code == 0x0D0F ? "开始请求已应答，等待或传输倍率表…" : "结束请求已应答");
        transfer.result(code, issue);
    }
}

void LensTablePage::sessionEnded() {
    ++revision;
    if (online)
        transfer.cancel("控制会话中断，倍率表升级结果未知，请现场核实。");
    setSession({}, {}, false);
}
