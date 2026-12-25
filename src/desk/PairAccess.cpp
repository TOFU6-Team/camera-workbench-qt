#include "Workbench.h"
#include "Language.h"
#include "Operators.h"
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"

void Workbench::requestTofuPair(const QString &ip, int controlPort, int dataPort) {
    const auto feedback = [&](const QString &msg) {
        tofu->pairedConnectionResult(ip, controlPort, dataPort, msg);
        report(msg);
    };
    const auto operatorName = store.operatorName;
    const int channel = video->selectedChannel();
    const auto generation = video->selectedGeneration();
    auto available = [&]() {
        return page == 2 && tofu->isVisible() && !restart && device->canDragVideo() &&
               operatorName == store.operatorName && Operators::allowed(store.permissions, 1) &&
               Operators::allowed(store.permissions, 2) && video->selectedChannel() == channel &&
               video->selectedGeneration() == generation &&
               (video->channelIdle(channel) || video->selectedHost() == ip) &&
               tofu->matchesPairRequest(ip, controlPort, dataPort);
    };
    if (CameraWire::canonical(ip) != ip || ip.isEmpty() || controlPort < 1 || controlPort > 65535 ||
        dataPort < 1 || dataPort > 65535 || controlPort == dataPort || !available())
        return feedback(ui::text("请检查通道、操作权限和未完成的设备操作。"));

    Access plan;
    plan.video = plan.shared = plan.retry = false;
    plan.device.name = plan.device.ip = ip;
    plan.device.kind = "GSS";
    plan.device.control = controlPort;
    plan.device.data = dataPort;
    // Use only the record matching both ports. An IP alone is not a camera identity.
    auto candidates = [&] {
        QList<Profile> result;
        for (const auto &p : store.profiles())
            if (p.ip == ip && p.kind != "NVR" && p.control == controlPort && p.data == dataPort)
                result.append(p);
        return result;
    };
    const auto matches = candidates();
    if (matches.size() > 1)
        return feedback(ui::text("多个档案使用相同的地址和端口，请从设备列表选择档案。"));
    if (!matches.isEmpty()) {
        if (!matches.first().enabled)
            return feedback(ui::text("该档案已停用，请先在系统设置中启用"));
        plan.device = matches.first();
    }

    QDialog dialog(this);
    dialog.setWindowTitle(ui::text("确认 48M 双口接入"));
    dialog.setObjectName("tofuLoginDialog");
    auto *form = new QFormLayout(&dialog);
    form->addRow(ui::text("目标设备"), new QLabel(ip));
    form->addRow(ui::text("AI 控制端口"), new QLabel(QString::number(controlPort)));
    form->addRow(ui::text("JSON 数据端口"), new QLabel(QString::number(dataPort)));
    auto *user = new QLineEdit;
    user->setObjectName("tofuLoginUser");
    auto *password = new QLineEdit;
    password->setObjectName("tofuLoginPassword");
    password->setEchoMode(QLineEdit::Password);
    form->addRow(ui::text("登录账号"), user);
    form->addRow(ui::text("登录密码"), password);
    auto *hint = new QLabel(ui::text(
        "支持匿名时两项均可留空。先确认控制连接，再接入数据口。本次接入会替换当前控制会话，不保存密码。"));
    hint->setTextFormat(Qt::PlainText);
    hint->setMinimumWidth(320);
    hint->setWordWrap(true);
    form->addRow(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    auto *cancel = buttons->button(QDialogButtonBox::Cancel);
    ok->setObjectName("tofuLoginConnect");
    cancel->setObjectName("tofuLoginCancel");
    ok->setText(ui::text("连接"));
    cancel->setText(ui::text("取消"));
    form->addRow(buttons);
    ok->setAutoDefault(false);
    ok->setDefault(false);
    cancel->setDefault(true);
    user->setFocus();
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (user->text().isEmpty() != password->text().isEmpty())
            return hint->setText(ui::text("账号和密码需要同时填写或同时留空"));
        if (!user->text().isEmpty() && CameraWire::loginPayload(ip, user->text(), password->text()).isEmpty())
            return hint->setText(ui::text("设备控制账号和密码须符合 Latin-1 格式"));
        dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted)
        return feedback(ui::text("已取消接入。"));
    const auto now = candidates();
    if (!available() || now.size() != matches.size() ||
        (!now.isEmpty() &&
         (now.first().id != plan.device.id || now.first().toJson() != plan.device.toJson())))
        return feedback(ui::text("接入目标或权限已变化，请重新核对。"));
    plan.user = user->text();
    plan.secret = password->text();
    password->clear();
    linkedChannels.remove(channel);
    feedback(ui::text("正在连接控制口…"));
    bindServices(plan);
}
