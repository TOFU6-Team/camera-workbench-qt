#include "MaintenancePanel.h"
#include "TofuPage.h"
#include "device/DeviceWire.h"
#include <QtWidgets>

namespace tofu {
namespace {
constexpr int SetIP = 0x0B14, Restart = 0x0E04, Reset = 0x0D, Trial = -1, Upgrade = -2, Countdown = -3;

// Parse even the original zero-padded address segments as decimal, not octal.
QString decimalIP(const QString &input, bool padded = false) {
    auto segments = input.trimmed().split('.');
    if (segments.size() != 4)
        return {};
    static const QRegularExpression decimal("^[0-9]{1,3}\\z");
    for (auto &segment : segments) {
        if (!decimal.match(segment).hasMatch() || segment.toInt() > 255)
            return {};
        segment = QString::number(segment.toInt()).rightJustified(padded ? 3 : 1, '0');
    }
    return segments.join('.');
}
QJsonObject defaults(const QString &suffix) {
    QJsonObject values{{"ControlType", "48MTofu7Setting"}};
    for (const auto &zoom : QStringList{"Min", "Max"})
        for (const auto &axis : QStringList{"X", "Y"})
            values[zoom + "ZoomOffset" + axis + suffix] = 0.0;
    return values;
}
} // namespace

MaintenancePanel::MaintenancePanel(TofuPage *owner, std::function<Session()> state)
    : owner(owner), snapshot(std::move(state)) {
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 4, 6, 4);
    layout->setSpacing(5);
    auto *net = new QGroupBox("IP 地址");
    auto *version = new QGroupBox("版本");
    auto *more = new QGroupBox("设备回读");
    auto *networkForm = new QFormLayout(net);
    auto *versionForm = new QFormLayout(version);
    auto *detailForm = new QFormLayout(more);
    const QStringList names{"IP 地址",  "子网掩码", "默认网关", "固件版本", "设备型号 / 软件",
                            "算法版本", "设备名称", "模型选项", "波段"};
    for (int i = 0; i < names.size(); ++i) {
        auto *form = i < 3 ? networkForm : i < 5 ? versionForm : detailForm;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setVerticalSpacing(4);
        auto *edit = new QLineEdit;
        edit->setObjectName("tofuIdentity" + QString::number(i));
        edit->setReadOnly(i >= 3);
        edit->setPlaceholderText("未回读");
        if (i < 3)
            edit->setMaxLength(15);
        form->addRow(names[i], edit);
        identity.append(edit);
    }

    auto action = [this](const QString &label, const QString &id, std::function<void()> call) {
        auto *button = new QPushButton(label);
        button->setObjectName("tofu" + id);
        connect(button, &QPushButton::clicked, this, std::move(call));
        actions << button;
        return button;
    };
    networkForm->addRow(action("撤销修改", "RevertIP", [this] { revert(); }),
                        action("更新", "UpdateIP", [this] { request(SetIP); }));
    versionForm->addRow(action("恢复出厂", "Restore", [this] { request(Reset); }));
    versionForm->addRow(action("设备重启", "Restart", [this] { request(Restart); }));
    cancelRestart = new QPushButton("取消重连");
    cancelRestart->setObjectName("tofuCancelRestartReconnect");
    cancelRestart->hide();
    connect(cancelRestart, &QPushButton::clicked, this, &MaintenancePanel::cancelRestartReconnect);
    countdown.setObjectName("tofuRestartCountdown");
    countdown.setTimerType(Qt::PreciseTimer);
    countdown.setInterval(1000);
    connect(&countdown, &QTimer::timeout, this, &MaintenancePanel::restartTick);
    versionForm->addRow(action("固件升级", "UpgradeDevice", [this] { chooseFirmware(false); }));
    versionForm->addRow(action("本机仿真传输", "Upgrade", [this] { chooseFirmware(true); }));
    progress = new QProgressBar;
    progress->setObjectName("tofuTransfer");
    progress->setRange(0, 100);
    progress->hide();
    cancel = new QPushButton("取消传输");
    cancel->setObjectName("tofuCancelTransfer");
    cancel->hide();
    connect(cancel, &QPushButton::clicked, this, [this] {
        if (pending == Trial)
            transfer.cancel("已取消本机仿真");
        else if (!transfer.awaitingInstall())
            transfer.cancel("已停止文件传输。请核实设备状态。");
    });
    status = new QLabel("固件升级会向设备递送文件。仿真传输仅使用本机。");
    status->setObjectName("tofuMaintenanceStatus");
    readAt = new QLabel;
    for (auto *label : {status, readAt}) {
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    detailForm->addRow(readAt);
    layout->addWidget(net);
    layout->addWidget(version);
    layout->addWidget(progress);
    layout->addWidget(cancel);
    layout->addWidget(status);
    layout->addWidget(cancelRestart);
    layout->addWidget(more);
    layout->addWidget(action("打开设备参数…", "Details", [owner] { emit owner->deviceDetailsRequested(); }));
    layout->addStretch();
    clearIdentity();
    setWidget(page);

    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this,
            [this] { finish("未在规定时间内收到完整回读，请重新连接并核实。"); });
    connect(&transfer, &FirmwareTransfer::progress, progress, &QProgressBar::setValue);
    connect(&transfer, &FirmwareTransfer::command, this, [this](int code, const QByteArray &payload) {
        if (pending != Upgrade)
            return;
        if (!snapshot().active || snapshot().ip != pendingHost)
            return transfer.cancel("设备会话已变化，传输结果未确认。");
        remoteOffer = true;
        if (code == 0x0E03) {
            cancel->hide();
            status->setText("文件已发出，等待设备报告升级结果。请勿断电。");
        } else {
            status->setText("已准备文件，等待设备连接所选本机接口…");
        }
        const auto ip = pendingHost;
        emit this->owner->maintenanceRequested(ip, code, payload);
    });
    connect(
        &transfer, &FirmwareTransfer::finished, this,
        [this](const QString &issue, qint64 bytes, int blocks, const QByteArray &digest) {
            status->setToolTip(QString::fromLatin1(digest));
            if (pending == Upgrade) {
                const auto ip = pendingHost;
                const bool abort = remoteOffer && !issue.isEmpty();
                remoteOffer = false;
                finish(issue.isEmpty()
                           ? QString("%1 已应答，发送 %2 字节。请重新连接并核对固件版本。").arg(ip).arg(bytes)
                           : issue);
                if (abort)
                    emit this->owner->maintenanceRequested(ip, 0, {}); // clear the local session gate only
                return;
            }
            finish(issue.isEmpty() ? QString("本机仿真完成，%1 字节，%2 个数据包，收发摘要一致。未刷写设备。")
                                         .arg(bytes)
                                         .arg(blocks)
                                   : issue);
        });
}

void MaintenancePanel::clearIdentity() {
    network.clear();
    for (auto *edit : identity) {
        edit->clear();
        edit->setModified(false);
    }
    readAt->setText("等待同一 IP 的控制通道回读");
}
void MaintenancePanel::revert() {
    for (int i = 0; i < 3; ++i)
        identity[i]->setText(network.value(i));
}
QString MaintenancePanel::field(int index) const {
    return identity[index]->text().trimmed();
}

void MaintenancePanel::controlReading(const QString &ip, int code, const QByteArray &payload) {
    if (ip.isEmpty() || CameraWire::canonical(ip).isEmpty() ||
        CameraWire::canonical(ip) != CameraWire::canonical(owner->currentHost()))
        return;
    if (code == 0x0B13) {
        QStringList parts;
        for (int pos = 0; pos < payload.size();) {
            const int n = quint8(payload[pos++]);
            if (n + pos > payload.size())
                return;
            if (parts.size() < 3) {
                auto text = decimalIP(QString::fromLatin1(payload.mid(pos, n)));
                if (text.isEmpty())
                    return;
                parts << text;
            }
            pos += n;
        }
        if (parts.size() != 3)
            return;
        // Keep an unsent draft visible if a periodic read arrives mid-edit.
        network = parts;
        if (!identity[0]->isModified() && !identity[1]->isModified() && !identity[2]->isModified())
            revert();
    } else {
        const auto report = CameraWire::inspect(CameraWire::encode(code, payload));
        if (report.contains("issue"))
            return;
        if (code == 0x0E05) {
            const auto versions = report.value("versions").toArray();
            for (int i = 0; i < 4; ++i)
                identity[i + 3]->setText(versions.at(i).toString());
        } else if (code == 0x0B1E) {
            identity[7]->setText(report.value("modelText").toString());
            identity[8]->setText(report.value("bandText").toString());
        } else
            return;
    }
    readAt->setText("上次回读  " + ip + "  " + QTime::currentTime().toString("HH:mm:ss"));
}

void MaintenancePanel::setBusy(int code) {
    pending = code;
    for (int i = 0; i < 3; ++i)
        identity[i]->setReadOnly(code != 0);
    for (auto *b : actions)
        b->setEnabled(!code);
    cancel->setVisible(code == Trial || code == Upgrade);
    progress->setVisible(code == Trial || code == Upgrade);
    if (code) {
        status->setToolTip({});
        if (code > 0)
            timeout.start(8000);
    }
}
void MaintenancePanel::finish(const QString &message) {
    timeout.stop();
    pendingHost.clear();
    pendingAddress.clear();
    expected = {};
    waitingReadback = false;
    setBusy(0);
    status->setText(message);
    ensureWidgetVisible(status);
}
void MaintenancePanel::lostAuthorization() {
    if (pending == Upgrade)
        return transfer.cancel("设备会话已变更。传输结果未确认。");
    // An acknowledged reboot deliberately closes both sockets before the countdown.
    if (pending && pending != Trial && pending != Countdown)
        finish("设备会话已变更。操作结果未确认，请重新读取。");
}
void MaintenancePanel::finishCountdown() {
    countdown.stop();
    cancelRestart->hide();
    restartIp.clear();
    restartPort = remaining = 0;
}
void MaintenancePanel::cancelRestartReconnect() {
    reconnectOnce = false;
    if (pending != Countdown)
        return;
    finishCountdown();
    finish("已取消重连。已发送的设备重启请求无法撤销。");
    emit owner->restartCancelled();
}
void MaintenancePanel::restartReconnectResult(bool started) {
    if (pending != Countdown)
        return;
    const auto ip = restartIp;
    finishCountdown();
    finish(ip + (started ? "  已发起重连，请核对控制和数据状态。" : "  未启动重连，请手动登录。"));
}
void MaintenancePanel::restartTick() {
    if (pending != Countdown || remaining <= 0)
        return;
    if (owner->currentHost() != restartIp || snapshot().dataPort != restartPort)
        return cancelRestartReconnect();
    if (--remaining > 0) {
        status->setText(QString("%1  已收到重启应答，%2 秒后尝试重连。").arg(restartIp).arg(remaining));
        return;
    }
    countdown.stop();
    cancelRestart->hide();
    status->setText(restartIp + "  正在重新接入控制通道…");
    const auto ip = restartIp;
    emit owner->restartDue(ip, restartPort);
    // No bound controller, or the controller declined the request.
    if (pending == Countdown)
        restartReconnectResult(false);
}
void MaintenancePanel::result(const QString &ip, int code, const QString &issue) {
    if (pending == Upgrade && ip == pendingHost && (code == 0x0E02 || code == 0x0E03)) {
        if (code == 0x0E02 && issue.isEmpty())
            status->setText("设备已接受请求，等待或传输固件分块…");
        transfer.result(code, issue);
        return;
    }
    if ((code != SetIP && code != Restart) || code != pending || ip != pendingHost)
        return;
    if (!issue.isEmpty())
        return finish(issue);
    if (code == Restart && reconnectOnce) {
        reconnectOnce = false;
        const auto state = snapshot();
        if (state.active && state.ip == ip && owner->currentHost() == ip) {
            timeout.stop();
            clearIdentity();
            restartIp = ip;
            restartPort = state.dataPort;
            remaining = 10;
            setBusy(Countdown);
            status->setText(ip + "  已收到重启应答，10 秒后尝试重连。");
            cancelRestart->show();
            ensureWidgetVisible(cancelRestart);
            countdown.start(1000);
            emit owner->restartScheduled(ip, restartPort);
            return;
        }
    }
    const auto text = code == SetIP ? "已收到更新应答。请用新地址 " + pendingAddress + " 重新连接并核对。"
                                    : QString("已收到重启应答。请等待设备重新上线后再连接。");
    clearIdentity();
    finish(ip + "  " + text);
}

void MaintenancePanel::request(int code) {
    if (pending)
        return;
    const auto before = snapshot();
    QString description;
    QByteArray payload;
    if (code == SetIP) {
        const QStringList fields{"IP 地址", "子网掩码", "默认网关"};
        for (int i = 0; i < 3; ++i) {
            const auto part = decimalIP(field(i), true);
            if (part.isEmpty()) {
                identity[i]->setFocus();
                return finish(fields[i] + "格式不正确");
            }
            payload += part.toLatin1();
        }
        payload += "0.0.0.0";
        description = QString("将网络参数更新为\nIP 地址  %1\n子网掩码  %2\n默认网关  %3\n"
                              "更新可能导致设备离线，原有档案不会自动改写。")
                          .arg(decimalIP(field(0)), decimalIP(field(1)), decimalIP(field(2)));
    } else if (code == Restart) {
        description = "确定要重启设备吗？当前连接和视频可能中断。\n"
                      "选择重连时，收到成功应答 10 秒后将尝试一次原地址登录。"
                      "若没有本次会话的登录信息，需要重新填写。登录后才联接数据通道，不会重发重启或写入请求。";
    } else {
        description = QString("确定要恢复出厂设置吗？\n期望像素数将设为 30，%1的高低倍 X、Y 偏移将归零。"
                              "此操作会覆盖现有标定值。")
                          .arg(before.infrared ? "可见光和红外" : "可见光");
    }
    if (!before.active)
        return finish("请登录同一设备的控制口，并联动连接数据通道。");
    if (code == Reset && !before.settingsReady)
        return finish("请先读取联动参数，确认机型和偏移项。");
    QMessageBox prompt(QMessageBox::Question, "确认设备操作", before.ip + "\n" + description,
                       QMessageBox::Yes | QMessageBox::Cancel, this);
    prompt.setDefaultButton(QMessageBox::Cancel);
    if (code == Restart) {
        auto *option = new QCheckBox("重启后自动重连一次");
        option->setObjectName("tofuRestartReconnect");
        option->setChecked(true);
        prompt.setCheckBox(option);
    }
    if (prompt.exec() != QMessageBox::Yes)
        return;
    const auto now = snapshot();
    if (!now.active || before.ip != now.ip || before.authorization != now.authorization ||
        before.generation != now.generation ||
        (code == Reset && (before.infrared != now.infrared || !now.settingsReady)))
        return finish("连接或机型已变更，未执行。");
    if (code == SetIP) {
        if (payload !=
            (decimalIP(field(0), true) + decimalIP(field(1), true) + decimalIP(field(2), true) + "0.0.0.0")
                .toLatin1())
            return finish("网络参数已变更，请重新确认。");
        pendingAddress = decimalIP(field(0));
    }
    reconnectOnce = code == Restart && prompt.checkBox()->isChecked();
    pendingHost = now.ip;
    setBusy(code);
    status->setText("已提交维护请求，等待设备应答…");
    if (code == Reset)
        return restore(now);
    emit this->owner->maintenanceRequested(pendingHost, code, payload);
}

void MaintenancePanel::restore(const Session &session) {
    const QJsonObject size{{"ControlType", "48MTofu7Setting"}, {"Tofu6ExpectedSize", 30}};
    QList<QJsonObject> updates{size, defaults("")};
    if (session.infrared)
        updates.append(defaults("_IR"));
    for (const auto &change : updates) {
        const auto current = snapshot();
        if (!current.active || current.authorization != session.authorization ||
            current.generation != session.generation || !owner->send8089(Reset, change))
            return finish("写入中断，可能仅恢复了部分参数。请重新读取。");
        for (auto it = change.constBegin(); it != change.constEnd(); ++it)
            if (it.key() != "ControlType")
                expected.insert(it.key(), it.value());
    }
    QTimer::singleShot(450, this, [this, session] {
        if (pending != Reset)
            return;
        const auto now = snapshot();
        if (now.generation != session.generation || now.authorization != session.authorization)
            return;
        if (!owner->send8089(12))
            return finish("读取恢复结果失败，请重新连接并核对。");
        waitingReadback = true;
    });
}

void MaintenancePanel::settingsReading(const QJsonObject &values) {
    if (pending != Reset || !waitingReadback)
        return;
    for (auto it = expected.constBegin(); it != expected.constEnd(); ++it)
        if (values.value(it.key()) != it.value())
            return finish("设备回读不完整或与默认值不符，请逐项检查参数。");
    finish("期望像素数与镜头偏移已恢复，设备回读一致。");
}
void MaintenancePanel::chooseFirmware(bool simulate) {
    if (pending)
        return;
    const auto session = snapshot();
    const auto path = QFileDialog::getOpenFileName(this, "打开文件", {}, "dev(*.dev);;All files(*.*)");
    if (path.isEmpty())
        return;
    const QFileInfo info(path);
    const FirmwareTransfer::File file{path, info.size(), info.lastModified()};
    const auto issue = FirmwareTransfer::check(file);
    if (!issue.isEmpty())
        return finish(issue);
    QString local;
    if (!simulate) {
        if (!session.active)
            return finish("请登录同一设备的控制口，并联动连接数据通道。");
        auto options = FirmwareTransfer::interfaces(session.ip);
        if (options.isEmpty())
            return finish("找不到可用的本机 IPv4 接口");
        QDialog review(this);
        review.setObjectName("tofuReviewFirmware");
        review.setWindowTitle("核对固件与设备");
        auto *form = new QFormLayout(&review);
        auto *addresses = new QComboBox;
        addresses->addItems(options);
        auto *name = new QLineEdit(path);
        name->setReadOnly(true);
        name->setCursorPosition(path.size());
        name->setToolTip(path);
        name->setMinimumWidth(300);
        auto *model = new QLineEdit(field(4));
        model->setReadOnly(true);
        model->setPlaceholderText("设备未报告");
        auto *consent = new QCheckBox("已核对厂商文件适用机型，并确认设备可停机维护");
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto *next = buttons->button(QDialogButtonBox::Ok);
        buttons->button(QDialogButtonBox::Cancel)->setText("取消");
        next->setText("下一步");
        next->setEnabled(false);
        connect(consent, &QCheckBox::toggled, next, &QPushButton::setEnabled);
        connect(buttons, &QDialogButtonBox::accepted, &review, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &review, &QDialog::reject);
        form->addRow("设备地址", new QLabel(session.ip));
        form->addRow("设备型号 / 软件", model);
        form->addRow("本机接口（TCP 5555）", addresses);
        form->addRow("固件文件", name);
        form->addRow("文件大小", new QLabel(QString("%1 字节").arg(file.size)));
        form->addRow(consent);
        form->addRow(buttons);
        if (review.exec() != QDialog::Accepted || !consent->isChecked())
            return;
        local = addresses->currentText();
    }
    const auto prompt =
        simulate ? QString("仅向本机模拟端传输 %1（%2 "
                           "字节），核对分块和接收结果。\n不会对设备执行升级，也不能验证固件是否适用。")
                       .arg(info.fileName())
                       .arg(file.size)
                 : QString("将通过 %1:5555 向设备 %2 递送固件（%3 字节）。\n%4\n"
                           "设备可能重启。错误的固件或断电可能导致设备无法启动。确定继续吗？")
                       .arg(local, session.ip, QString::number(file.size), path);
    QMessageBox box(QMessageBox::Question, simulate ? "本机固件传输仿真" : "确认向设备递送固件", prompt,
                    QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.button(QMessageBox::Yes)->setText(simulate ? "开始仿真" : "确认递送");
    box.button(QMessageBox::Cancel)->setText("取消");
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;
    const auto now = snapshot();
    if (!simulate && (!now.active || now.ip != session.ip || now.authorization != session.authorization ||
                      now.generation != session.generation))
        return finish("连接已变更，文件未发送。");
    progress->setValue(0);
    setBusy(simulate ? Trial : Upgrade);
    ensureWidgetVisible(cancel);
    if (simulate) {
        status->setText("正在进行本机分块传输…");
        transfer.simulate(file);
    } else {
        pendingHost = now.ip;
        transfer.start(file, now.ip, local);
    }
}
} // namespace tofu
