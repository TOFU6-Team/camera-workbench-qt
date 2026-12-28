#include "Isolation.h"
#include "SimDevice.h"
#include "desk/Workbench.h"
#include "desk/Language.h"
#include "ai/LocalAIPage.h"
#include "device/DevicePage.h"
#include "inspection/ReadOnlyWindow.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"

// Use the same pairing, decoder, alarm routing and event store as a normal session.
// The simulator and its immutable port restrictions outlive this workbench.
bool Workbench::attachSimulation(SimDevice &server) {
    Access plan;
    auto &p = plan.device;
    p.ip = "127.0.0.1";
    p.control = server.devicePort();
    p.data = server.tofuPort();
    if (!isolation::simulated() || !isolation::controlAllowed(p.ip, p.control) ||
        !isolation::dataAllowed(p.ip, p.data) || !store.profiles().isEmpty())
        return false;
    p.name = ui::text("虚拟相机 01");
    p.group = ui::text("离线演练");
    p.kind = "GSS";
    p.located = true;
    p.lon = 116.4;
    p.lat = 39.9;
    p.note = ui::text("临时演练档案，位置与目标均为模拟数据");
    if (!store.save(p))
        return false;
    p = store.profiles().value(0);
    if (!p.id)
        return false;
#ifdef Q_OS_WIN
    practiceServer = &server;
    practiceProfileId = p.id;
#endif
    plan.user = "demo";
    plan.secret = QUuid::createUuid().toString(QUuid::Id128).left(8);
    plan.video = plan.shared = false;

    setWindowTitle("TOFU6 指挥系统  ·  离线演练");
    subtitle->setText("虚拟相机 01    /    临时数据");
    auto *bar = new QToolBar(ui::text("离线演练"), this);
    bar->setObjectName("practiceBar");
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->toggleViewAction()->setEnabled(false);
    bar->setStyleSheet("QToolBar {background:#173e40; border:0; padding:3px; spacing:5px}"
                       "QToolBar QLabel {color:#c9f3e8;padding:0 5px}"
                       "QToolBar QPushButton {background:#245252;border:1px solid #457373}"
                       "QToolBar QPushButton:hover {background:#356a67}");
    addToolBar(bar);
    auto *badge = new QLabel("离线演练");
    badge->setStyleSheet("font-weight:bold;color:#89f4d0");
    badge->setToolTip(ui::text("仅限本机 127.0.0.1，控制端口 %1，数据端口 %2。退出时清除临时库与默认抓图。")
                          .arg(p.control).arg(p.data));
    bar->addWidget(badge);
    auto *state = new QLabel("正在接入虚拟相机");
    state->setObjectName("practiceState");
    state->setMinimumWidth(136);
    bar->addWidget(state);
    auto *notice = new QPlainTextEdit;
    notice->setObjectName("practiceMessages");
    notice->setReadOnly(true);
    notice->setMaximumBlockCount(250);
    auto *panel = new QDockWidget(ui::text("模拟通信记录  ·  仅保留最近 250 条"), this);
    panel->setWidget(notice);
    panel->setFeatures(QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::BottomDockWidgetArea, panel);
    panel->hide();
    connect(&server, &SimDevice::message, notice, [notice](const QString &text) {
        notice->appendPlainText(QTime::currentTime().toString("HH:mm:ss.zzz    ") + text);
    });
    auto button = [bar](const QString &label, const QString &id, auto clicked) {
        auto *action = new QPushButton(label);
        action->setObjectName(id);
        bar->addWidget(action);
        connect(action, &QPushButton::clicked, bar, clicked);
        return action;
    };
    button("48M 预览", "practicePreview", [this] { setPage(2); });
    button("设备参数", "practiceSettings", [this] { setPage(1); });
    button("本地识别", "practiceAI", [this] { setPage(8); })
        ->setToolTip("选择加载并运行，用 NumPy 示例在本地检测移动的红色标记。也可切换到自研算法。");
    button("模拟告警", "practiceAlarm", [&server] { server.sendAlarm(); });
    button("目标与告警", "practiceEvents", [this] { setPage(5); });
    auto *fault = new QComboBox;
    fault->setObjectName("practiceFault");
    fault->addItems({"正常应答", "分片应答", "拒绝写入", "暂停图像", "不应答"});
    bar->addWidget(fault);
    connect(fault, &QComboBox::currentIndexChanged, this, [this, &server, state, notice, fault](int mode) {
        server.setFragmented(mode == 1);
        server.setRejectWrites(mode == 2);
        server.setStreaming(mode != 3);
        server.setSilent(mode == 4);
        notice->appendPlainText(ui::text("切换至%1").arg(fault->currentText()));
        state->setText(!tofu->connectedPort() ? ui::text("数据已断开")
                       : mode >= 3            ? fault->currentText()
                                              : ui::text("等待新图像"));
    });
    button("模拟掉线", "practiceDrop", [&server] { server.dropClients(); });
    button("恢复连接", "practiceReconnect", [this, plan, fault] {
        fault->setCurrentIndex(0);
        bindServices(plan);
    });
    button("只读演练", "practiceInspect", [this, port = server.devicePort()] {
        auto *window = new ReadOnlyWindow(port, this);
        window->setWindowFlag(Qt::Window);
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->show();
    });
    button("通信记录", "practiceLog", [panel] { panel->setVisible(!panel->isVisible()); });

    connect(device, &DevicePage::monitorEnded, state, [this, state] {
        // A profile change can close data before control. Preserve the same
        // disconnected indicator whichever channel finishes last.
        state->setText(ui::text(tofu->connectedPort() ? "控制已断开" : "数据已断开"));
    });
    connect(tofu, &TofuPage::previewReset, state, [this, state] {
        state->setText(ui::text(tofu->connectedPort() ? "等待新图像" : "数据已断开"));
    });
    connect(tofu, &TofuPage::dataStatus, state, [this, state](const QString &, int, const QString &) {
        if (!tofu->connectedPort())
            state->setText(ui::text("数据已断开"));
    });
    connect(tofu, &TofuPage::framesReceived, state, [state, fault](quint64 count) {
        if (fault->currentIndex() < 3)
            state->setText(ui::english() && count == 1 ? QStringLiteral("1 frame received")
                                                       : ui::text("本次已接收 %1 帧").arg(count));
    });
    findChild<QComboBox *>("desktop/imageAlarmStyle")->setCurrentIndex(1);
    video->findChild<QCheckBox *>("videoAlarmPhoto")->setChecked(true);
    localAI->prepareSimulation();
    video->findChild<QComboBox *>("videoMode")->setCurrentIndex(3);
    bindServices(plan);
    return true;
}
