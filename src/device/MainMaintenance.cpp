#include "MainMaintenance.h"
#include <QtWidgets>
#include "desk/Language.h"
#include <algorithm>

namespace {
int blockSize(const QByteArray &version) {
    if (version.size() != 51 || version[0] != 0)
        return 0;
    const auto fw = QString::fromLatin1(version.mid(1, 7));
    const auto model = version.mid(8, 7).split('\0').first().trimmed();
    if (model.isEmpty() ||
        !std::all_of(model.cbegin(), model.cend(), [](unsigned char b) { return b >= 32 && b < 127; }))
        return 0;
    if (!QRegularExpression(R"(^[0-9]\.[0-9]\.[0-9]\.[0-9]$)").match(fw).hasMatch())
        return 0;
    return QString(fw).remove('.').toInt() > 2023 ? 1024 : 512;
}

bool confirm(QWidget *parent, QString title, QString text) {
    QMessageBox prompt(QMessageBox::Warning, title, text, QMessageBox::Yes | QMessageBox::Cancel, parent);
    prompt.setTextFormat(Qt::PlainText);
    prompt.setDefaultButton(QMessageBox::Cancel);
    return prompt.exec() == QMessageBox::Yes;
}
} // namespace

MainMaintenance::MainMaintenance() {
    setObjectName("mainMaintenance");
    auto *layout = new QVBoxLayout(this);
    auto label = [&](const QString &text) {
        auto *view = new QLabel(text);
        view->setTextFormat(Qt::PlainText);
        view->setWordWrap(true);
        layout->addWidget(view);
        return view;
    };
    auto buttons = [&](QHBoxLayout *row, const QString &key, const QString &name) {
        auto *b = new QPushButton(name);
        b->setObjectName(key);
        row->addWidget(b);
        return b;
    };
    info = label({});
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    restart = buttons(row, "btnDeviceRestart", "重启设备…");
    password = buttons(row, "btnModifyPw", "修改设备密码…");
    row->addStretch();
    label(ui::text("可恢复单项显示设置或整组参数。整组恢复先读设备，再列出变更供确认。"));
    row = new QHBoxLayout;
    layout->addLayout(row);
    item = new QComboBox;
    item->setObjectName("deviceRestoreItem");
    item->addItem("画中画 → 大图可见光", 0x0B20);
    item->addItem("AI 叠加 → 关闭", 0x0B27);
    item->addItem(ui::text("整组恢复（12 项）"), -1);
    row->addWidget(item);
    restore = buttons(row, "btnRestoreFactory", ui::text("恢复出厂…"));
    factoryTrial = buttons(row, "deviceDefaultsTrial", ui::text("整组演练…"));
    factoryStop = buttons(row, "deviceDefaultsStop", ui::text("停止后续操作"));
    row->addStretch();
    label("固件升级可能导致设备重启。仅使用厂商确认适配的 .dev 文件。本机模拟只验证分块传输。");
    row = new QHBoxLayout;
    layout->addLayout(row);
    upgrade = buttons(row, "btnUpDate", "升级固件…");
    trial = buttons(row, "deviceFirmwareTrial", "本机模拟…");
    cancel = buttons(row, "deviceFirmwareCancel", "取消传输");
    row->addStretch();
    layout->addWidget(progress = new QProgressBar);
    progress->setRange(0, 100);
    progress->setValue(0);
    status = label({});
    status->setObjectName("deviceMaintenanceResult");
    layout->addStretch();
    connect(restart, &QPushButton::clicked, this, [this] { startAction(true); });
    connect(restore, &QPushButton::clicked, this, [this] { startAction(false); });
    connect(factoryTrial, &QPushButton::clicked, this, [this] { startFactory(true); });
    connect(factoryStop, &QPushButton::clicked, this, [this] {
        if (operation != Factory && operation != FactoryTrial)
            return;
        run.stop = true;
        factoryStop->setEnabled(false);
        status->setText(ui::text("停止后续操作，正在等待本次应答。"));
        if (!run.waitingFor)
            endFactory(ui::text("已停止。"));
    });
    connect(upgrade, &QPushButton::clicked, this, [this] { chooseFile(false); });
    connect(trial, &QPushButton::clicked, this, [this] { chooseFile(true); });
    connect(cancel, &QPushButton::clicked, this, [this] {
        if (!transfer.awaitingInstall())
            transfer.cancel("已取消传输，已发送的分块无法撤回。");
    });
    connect(&transfer, &tofu::FirmwareTransfer::progress, progress, &QProgressBar::setValue);
    connect(&transfer, &tofu::FirmwareTransfer::command, this, [this](int code, const QByteArray &body) {
        cancel->setEnabled(!transfer.awaitingInstall());
        if (code == 0x0E03) {
            // The main client waits 200 ms after the final block before
            // requesting installation. A new session must never inherit it.
            const auto revision = active.generation;
            QTimer::singleShot(200, Qt::PreciseTimer, this, [this, revision] {
                if (operation == Update && active.generation == revision && transfer.awaitingInstall())
                    send(0x0E03);
            });
            return;
        }
        send(code, body);
    });
    connect(&transfer, &tofu::FirmwareTransfer::finished, this,
            [this](const QString &issue, qint64 bytes, int blocks, const QByteArray &) {
                if (!issue.isEmpty())
                    return finish(issue);
                finish(
                    (operation == Trial ? QString("模拟收发一致") : QString("传输已应答，请重连核实版本。")) +
                        QString("（%1 字节，%2 块）").arg(bytes).arg(blocks),
                    true);
            });
}

void MainMaintenance::refresh() {
    if (!session)
        return;
    const auto s = session();
    const int block = blockSize(s.version);
    if (!s.ip.isEmpty() && lastSession != s.generation && operation == None) {
        lastSession = s.generation;
        status->clear();
        progress->setValue(0);
    }
    info->setText(!s.admin         ? "设备维护需要本机管理员权限。"
                  : s.ip.isEmpty() ? "请先登录设备并建立持续会话。"
                  : !block         ? s.ip + "   型号或固件版本无法识别，仅可模拟。"
                                   : QString("%1   固件 %2   每块 %3 字节")
                                         .arg(s.ip, QString::fromLatin1(s.version.mid(1, 7)))
                                         .arg(block));
    const bool enabled = s.admin && s.ready && block && operation == None;
    restart->setEnabled(enabled);
    password->setEnabled(s.admin && s.ready && operation == None);
    item->setEnabled(enabled);
    restore->setEnabled(enabled);
    upgrade->setEnabled(enabled);
    trial->setEnabled(s.admin && operation == None);
    factoryTrial->setEnabled(s.admin && operation == None);
    factoryStop->setEnabled((operation == Factory || operation == FactoryTrial) && !run.stop);
    cancel->setEnabled(transfer.active() && !transfer.awaitingInstall());
}

bool MainMaintenance::matches(const Session &before) const {
    const auto now = session();
    return before.ready && now.ready && now.admin && before.admin && isVisible() && blockSize(now.version) &&
           now.generation == before.generation && before.ip == now.ip && now.version == before.version;
}

void MainMaintenance::startAction(bool reboot) {
    const auto s = session();
    if (operation != None || !matches(s))
        return;
    const int code = item->currentData().toInt();
    if (!reboot && code == -1)
        return startFactory(false);
    const auto warning = reboot ? QString("重启后预览和录像将中断。请手动重新连接并恢复录像。")
                                : item->currentText() + "\n仅恢复此显示项，其他参数保持不变。";
    if (!confirm(this, reboot ? restart->text() : restore->text(), s.ip + "\n" + warning))
        return;
    if (!matches(s) || item->currentData().toInt() != code)
        return status->setText("设备会话或读数已变化，未提交修改。");
    active = s;
    operation = reboot ? Restart : Restore;
    readCode = code;
    writeCode = code == 0x0B20 ? 0x0B1B : 0x0B28;
    verifying = false;
    status->setText("指令已发送，等待应答。");
    refresh();
    send(reboot ? 0x0E04 : readCode);
}

void MainMaintenance::send(int code, const QByteArray &data) {
    const auto now = session();
    if (!online() || !now.admin || now.generation != active.generation || active.ip != now.ip ||
        !request(code, data)) {
        if (transfer.active())
            transfer.cancel("会话正忙或已断开，未发送。");
        else if (online())
            finish("会话正忙或已断开，未发送。");
    }
}

void MainMaintenance::reply(int code, const QByteArray &data, const QString &issue) {
    if (!online())
        return;
    if (operation == Factory)
        return factoryReply(code, data, issue);
    const auto error = !issue.isEmpty()                           ? issue
                       : code == readCode && operation == Restore ? QString()
                       : data == QByteArray(1, 0)                 ? QString()
                                                                  : QString("设备未返回成功状态。");
    if (operation == Update)
        return transfer.result(code, error);
    if (!error.isEmpty())
        return finish("操作未确认，" + error);
    if (operation == Restart)
        return finish("重启已应答，请手动重新连接。", true);
    if (code == writeCode) {
        verifying = true;
        return send(readCode);
    }
    if (code != readCode || data.size() != 2 || data.front() != 0)
        return finish("应答长度不符");
    const auto value = quint8(data[1]);
    if (value == 0)
        return finish(verifying ? "显示项已恢复，读回一致。" : "显示项已是出厂值。", true);
    if (verifying)
        return finish("读回与发送值不同，已显示实际读数，请核实。");
    if ((readCode == 0x0B20 && value != 1 && value != 2 && value != 3 && value != 16) ||
        (readCode == 0x0B27 && value != 1))
        return finish("设备值无法识别，未写入。");
    send(writeCode, QByteArray(1, 0));
}

void MainMaintenance::finish(const QString &text, bool acknowledged) {
    const auto prior = operation;
    const bool remote = online();
    operation = None;
    status->setText(text);
    if (remote) {
        const bool transition = prior == Restart || prior == Update;
        complete(text, transition, transition && acknowledged);
    }
    refresh();
}

void MainMaintenance::disconnected() {
    if (operation == Factory)
        return endFactory(ui::text("会话或权限已变化，已停止。"));
    if (operation == Update)
        transfer.cancel("控制会话中断，升级结果未知，请现场核实。");
    else if (online())
        finish("连接已结束，维护操作未确认。请现场核实。");
}

void MainMaintenance::chooseFile(bool simulate) {
    const auto s = session();
    if (operation != None || !s.admin || (!simulate && (!matches(s) || !blockSize(s.version))))
        return;
    const auto path = QFileDialog::getOpenFileName(this, "选择设备固件", {}, "固件 (*.dev)");
    if (path.isEmpty())
        return;
    const QFileInfo details(path);
    tofu::FirmwareTransfer::File file{path, details.size(), details.lastModified()};
    if (const int block = blockSize(s.version))
        file.blockSize = block;
    const auto issue = tofu::FirmwareTransfer::check(file);
    if (!issue.isEmpty())
        return status->setText(issue);
    if (details.fileName().toUtf8().size() != details.fileName().size())
        return status->setText("主程序固件传输仅接受 ASCII 文件名。");
    QString local;
    if (!simulate) {
        const auto addresses = tofu::FirmwareTransfer::interfaces(s.ip);
        if (addresses.isEmpty())
            return status->setText("找不到可用的本机 IPv4 接口");
        QDialog review(this);
        review.setObjectName("deviceFirmwareReview");
        review.setWindowTitle("核对固件与设备");
        auto *form = new QFormLayout(&review);
        auto *choice = new QComboBox;
        choice->addItems(addresses);
        if (addresses.size() > 1)
            choice->setCurrentIndex(-1);
        auto *consent = new QCheckBox("已核对厂商文件适用机型，并确认设备可停机维护");
        consent->setObjectName("deviceFirmwareConsent");
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto *next = buttons->button(QDialogButtonBox::Ok);
        next->setText("下一步");
        next->setEnabled(false);
        auto ready = [=] { next->setEnabled(consent->isChecked() && choice->currentIndex() >= 0); };
        connect(consent, &QCheckBox::toggled, &review, ready);
        connect(choice, &QComboBox::currentIndexChanged, &review, ready);
        connect(buttons, &QDialogButtonBox::accepted, &review, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &review, &QDialog::reject);
        form->addRow("设备地址", new QLabel(s.ip));
        auto *description = new QLabel(QString::fromLatin1(s.version.mid(1, 7)) + " / " +
                                       QString::fromLatin1(s.version.mid(8, 7).split('\0').first()));
        description->setTextFormat(Qt::PlainText);
        form->addRow("固件 / 软件", description);
        form->addRow("本机接口（TCP 5555）", choice);
        auto *name = new QLineEdit(path);
        name->setReadOnly(true);
        name->setMinimumWidth(280);
        form->addRow("固件文件", name);
        form->addRow(consent);
        form->addRow(buttons);
        if (review.exec() != QDialog::Accepted || !next->isEnabled())
            return;
        local = choice->currentText();
    }
    auto message =
        simulate
            ? QString("仅在本机模拟，不会升级设备。")
            : QString(
                  "将向 %1 递送固件。设备可能重启，预览和录像会停止。错误的固件或断电可能导致设备无法启动。")
                  .arg(s.ip);
    message += QString("\n%1\n%2 字节，每块 %3 字节").arg(path).arg(file.size).arg(file.blockSize);
    if (!confirm(this, simulate ? trial->text() : upgrade->text(), message))
        return;
    if (!session().admin || (!simulate && !matches(s)))
        return status->setText("设备会话或读数已变化，未提交修改。");
    active = s;
    operation = simulate ? Trial : Update;
    progress->setValue(0);
    status->setText(simulate ? "正在本机模拟收发…" : "等待设备确认并回连…");
    refresh();
    if (simulate)
        transfer.simulate(file);
    else
        transfer.start(file, s.ip, local);
    refresh();
}
