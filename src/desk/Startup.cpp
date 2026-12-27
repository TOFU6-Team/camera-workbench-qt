#include "Startup.h"
#include "ConsoleStyle.h"

startup::Mode startup::choose() {
    QDialog dialog;
    dialog.setWindowTitle("TOFU6 指挥系统");
    dialog.setWindowIcon(QIcon(console::brand(64)));
    dialog.setObjectName("startup");
    dialog.setStyleSheet(R"(
        QDialog#startup {background:#212932}
        QLabel {color:#c1ceda;font-size:13px}
        QLabel#title {color:#fcfcfd;font-size:22px;font-weight:600}
        QPushButton {text-align:left; padding:13px 17px; border-radius:5px; background:#364351;
            color:white;font-size:15px;font-weight:500;border:1px solid #516275}
        QPushButton#startSimulation {background:#12695e;border-color:#278979}
        QPushButton:hover, QPushButton#startSimulation:hover {background:#365d78;border-color:#80bfdc}
        QPushButton:focus {border-color:#92efdc}
    )");
    auto *box = new QVBoxLayout(&dialog);
    const bool compact = dialog.screen()->availableGeometry().height() < 420;
    box->setContentsMargins(28, compact ? 10 : 24, 28, compact ? 10 : 23);
    box->setSpacing(compact ? 4 : 7);
    auto *header = new QHBoxLayout;
    auto *logo = new QLabel;
    logo->setPixmap(console::brand(42));
    header->addWidget(logo);
    header->addSpacing(6);
    auto *title = new QLabel("TOFU6 指挥系统");
    title->setObjectName("title");
    header->addWidget(title, 1);
    header->addWidget(new QLabel("v" WORKBENCH_VERSION));
    box->addLayout(header);
    auto option = [&](Mode mode, const QString &id, const QString &name, const QString &hint) {
        box->addSpacing(compact ? 3 : 10);
        auto *action = new QPushButton(name);
        action->setObjectName(id);
        action->setCursor(Qt::PointingHandCursor);
        action->setAutoDefault(false);
        box->addWidget(action);
        auto *description = new QLabel(hint);
        description->setWordWrap(true);
        description->setMinimumWidth(410);
        box->addWidget(description);
        QObject::connect(action, &QPushButton::clicked, &dialog, [&, mode] {
            if (mode == Live &&
                QMessageBox::question(&dialog, "进入常规工作台",
                    "登录后可能按已保存的设置自动连接设备。首次接入请选「只读检查」。\n继续打开常规工作台吗？",
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                return;
            dialog.done(mode);
        });
    };
    option(Simulate, "startSimulation", "离线演练", "使用虚拟相机测试参数、告警与掉线恢复。退出后清空演练库。");
    option(Inspect, "startReadOnly", "只读检查", "手动查询单台设备的版本与模型编号。不会加载历史设备。");
    option(Live, "startLive", "常规工作台", "打开已有档案和全部控制功能。此入口允许连接和修改实际设备。");
    dialog.resize(512, dialog.sizeHint().height());
    return static_cast<Mode>(dialog.exec());
}
