#include "Language.h"
#include "Workbench.h"
#include "Operators.h"
#include "ai/LocalAIPage.h"
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"

void Workbench::detachChannel(int channel) {
    linkedChannels.remove(channel);
    if (localAI->runningChannel() == channel)
        localAI->stop();
    if (restart && restart->channel == channel)
        abortRestart();
    if (pairedChannel != channel)
        return;
    device->stopMotion();
    cancelAccess();
    authenticatedHost.clear();
    unbind();
    device->stopAll();
    tofu->stopAll();
    current = {};
    session->setText("未连接设备");
    displayTarget();
}

void Workbench::bindDeviceActions() {
    connect(device, &DevicePage::encodingPreviewPaused, video, &VideoPage::pauseEncoding);
    connect(device, &DevicePage::encodingPreviewResumeRequested, video, &VideoPage::resumeEncoding);
    connect(device, &DevicePage::encodingPreviewFinished, video, &VideoPage::clearEncoding);
    video->setDragGuard([this] {
        return page == 0 && !restart && !QApplication::activeModalWidget() && device->canDragVideo();
    });
    connect(video, &VideoPage::channelsSwapped, this, [this](int from, int to) {
        if (from == to)
            return;
        if (localAI->runningChannel() == from || localAI->runningChannel() == to)
            localAI->stop();
        device->stopMotion();
        auto a = linkedChannels.take(from);
        auto b = linkedChannels.take(to);
        if (!a.device.ip.isEmpty())
            linkedChannels.insert(to, a);
        if (!b.device.ip.isEmpty())
            linkedChannels.insert(from, b);
        if (active.video) {
            if (pairedChannel == from)
                pairedChannel = to;
            else if (pairedChannel == to)
                pairedChannel = from;
        }
        displayTarget();
        report(ui::text("通道 %1 与 %2 已交换").arg(from).arg(to));
    });
    connect(video, &VideoPage::dragStopped, this, &Workbench::detachChannel);
    connect(video, &VideoPage::deviceDropped, this, [this](int channel, qint64 id, int stream) {
        if (channel < 1 || channel > 64 || page != 0 || id <= 0 || !device->canDragVideo() || restart)
            return;
        if (!video->channelIdle(channel))
            return report(ui::text("该通道已占用，请先停止或选择空闲通道"));
        for (const auto &profile : store.profiles()) {
            if (!profile.enabled || profile.id != id)
                continue;
            auto plan = Access::from(store, profile);
            if (stream == 0 || stream == 1)
                plan.sub = stream == 1;
            plan.video = true;
            if (!Access::edit(this, store, plan, checking))
                return;
            if (!video->channelIdle(channel))
                return report(ui::text("目标通道已被占用"));
            video->selectChannel(channel);
            if (video->selectedChannel() == channel)
                connectPlan(plan);
            return;
        }
    });
    connect(tofu, &TofuPage::thresholdDetailsRequested, this, [this](const QString &ip) {
        if (page != 2 || !Operators::allowed(store.permissions, 1))
            return report(ui::text("当前操作员没有设备参数页面权限"));
        if (ip.isEmpty() || ip != current.ip || ip != tofu->currentHost() || ip != authenticatedHost ||
            !device->showThresholdDetails(ip))
            return report(ui::text("请先登录同一设备的控制通道，并等待当前操作结束"));
        setPage(1);
    });
    auto stopAddress = [this](const QString &ip, bool maintenance, int changedPort = 0) {
        if (ip.isEmpty())
            return;
        if (restart && restart->plan.device.ip == ip)
            abortRestart();
        for (auto it = linkedChannels.begin(); it != linkedChannels.end();) {
            if (it.value().device.ip == ip)
                it = linkedChannels.erase(it);
            else
                ++it;
        }
        if (active.device.ip == ip)
            cancelAccess();
        const bool manual = !joined && tofu->currentHost() == ip;
        if (current.ip == ip) {
            authenticatedHost.clear();
            unbind();
        }
        if (manual)
            tofu->stopAll();
        video->stopHost(ip);
        if (changedPort) {
            for (const auto &profile : store.profiles()) {
                if (profile.ip == ip && profile.control == changedPort &&
                    Access::from(store, profile).startup) {
                    if (!Access::forgetStartup(store))
                        return report(
                            ui::text("改密已提交。已取消自动接入。系统凭据库删除失败，请手动检查。"));
                    break;
                }
            }
            report(ui::text("改密已提交。已停止该地址的预览和自动接入，请等待设备应答。"));
            return;
        }
        report(ip + ui::text(maintenance ? " 已确认维护操作，已停止该地址的预览，请核实设备状态后重新连接"
                                         : " 的网络配置已提交，已停止该地址的预览，请重新核对连接"));
    };
    connect(device, &DevicePage::changingPassword, this,
            [stopAddress](const QString &ip, int port) { stopAddress(ip, false, port); });
    connect(device, &DevicePage::networkRestartRequested, this,
            [stopAddress](const QString &ip) { stopAddress(ip, false); });
    connect(device, &DevicePage::maintenancePreviewStopped, this,
            [stopAddress](const QString &ip) { stopAddress(ip, true); });
    connect(device, &DevicePage::maintenanceResult, this,
            [stopAddress](const QString &ip, int code, const QString &issue) {
                if (code == 0x0B14 && issue.isEmpty())
                    stopAddress(ip, false);
            });
    auto *port = device->findChild<QSpinBox *>("devicePort");
    auto *host = device->findChild<QLineEdit *>("deviceIp");
    auto *user = device->findChild<QLineEdit *>("deviceUser");
    auto changed = [this] {
        if (restart)
            abortRestart();
    };
    connect(port, &QSpinBox::valueChanged, this, changed);
    connect(host, &QLineEdit::textChanged, this, changed);
    connect(user, &QLineEdit::textChanged, this, changed);
    connect(tofu, &TofuPage::restartCancelled, this, [this] { restart.reset(); });
    connect(tofu, &TofuPage::restartDue, this, &Workbench::reconnectAfterRestart);
    connect(tofu, &TofuPage::restartScheduled, this, [this, port, host, user](const QString &ip, int dp) {
        if (ip.isEmpty() || CameraWire::canonical(host->text()) != ip || authenticatedHost != ip ||
            tofu->currentHost() != ip || dp <= 0 || dp > 65535 || current.ip != ip)
            return abortRestart();
        const bool reuse = monitorSession && active.control && active.device.ip == ip &&
                           active.device.control == port->value() && active.device.data == dp &&
                           active.user == user->text() && !active.user.isEmpty() && !active.secret.isEmpty();
        auto plan = reuse ? active : Access{};
        if (!reuse) {
            plan.device = current;
            plan.device.control = port->value();
            plan.device.data = dp;
            plan.user = user->text();
            plan.video = false;
            plan.retry = false;
        }
        plan.control = plan.data = true;
        restart = Restart{plan, reuse ? pairedChannel : video->selectedChannel(), !reuse};
        retry.stop();
    });
}

void Workbench::abortRestart() {
    restart.reset();
    tofu->cancelRestartReconnect();
}

void Workbench::reconnectAfterRestart(const QString &ip, int dataPort) {
    // A restart only authorizes a fresh login on the same pair, never a replay of a write.
    auto valid = [&] {
        return restart && restart->plan.device.ip == ip && restart->plan.device.data == dataPort &&
               current.ip == ip && tofu->currentHost() == ip && authenticatedHost.isEmpty() &&
               device->findChild<QSpinBox *>("devicePort")->value() == restart->plan.device.control &&
               device->findChild<QPushButton *>("deviceConnect")->isEnabled();
    };
    if (valid() && restart->prompt && !QApplication::activeModalWidget()) {
        QInputDialog password(this);
        password.setObjectName("restartPassword");
        password.setWindowTitle("设备重启后重新登录");
        password.setLabelText(QString("设备 %1　账号 %2\n请重新输入登录密码").arg(ip, restart->plan.user));
        password.setTextEchoMode(QLineEdit::Password);
        connect(tofu, &TofuPage::restartCancelled, &password, &QDialog::reject);
        if (password.exec() == QDialog::Accepted && valid())
            restart->plan.secret = password.textValue();
    }
    if (!valid() || CameraWire::loginPayload(ip, restart->plan.user, restart->plan.secret).isEmpty() ||
        restart->plan.secret.isEmpty()) {
        restart.reset();
        tofu->restartReconnectResult(false);
        return;
    }
    auto pending = std::move(*restart);
    restart.reset();
    cancelAccess();
    current = pending.plan.device;
    active = std::move(pending.plan);
    pairedChannel = pending.channel;
    restoreRetry = active.retry;
    active.retry = false;
    {
        const QSignalBlocker guard(link);
        link->setChecked(true);
    }
    const QScopedValueRollback<bool> dialGuard(viaMonitor, true);
    const bool started = device->connectFromMonitor(ip, current.control, active.user, active.secret);
    if (!started)
        cancelAccess();
    tofu->restartReconnectResult(started);
}
