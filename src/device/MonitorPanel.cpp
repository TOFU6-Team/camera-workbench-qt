#include "MonitorPanel.h"
#include "desk/ClientDefaults.h"
#include "CameraTools.h"
#include "DeviceSettings.h"
#include "DeviceWire.h"
#include "WiperMode.h"
#include "WiperSimulator.h"
#include "simulation/Isolation.h"
#include "desk/ConsoleStyle.h"
#include "desk/Language.h"
#include <QtWidgets>

using namespace CameraWire;

namespace {
#ifdef Q_OS_WIN
constexpr int actionHeight = 20;
constexpr int wiperApplyWidth = 35;
constexpr int idWidth = 36;
#else
constexpr int actionHeight = 25;
constexpr int wiperApplyWidth = 52;
constexpr int idWidth = 52;
#endif

QPushButton *action(const QString &text, const QString &key) {
    auto *b = new QPushButton(text);
    b->setObjectName(key);
    b->setAutoDefault(false);
    b->setCursor(Qt::PointingHandCursor);
    b->setMinimumWidth(0);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    b->setFixedHeight(actionHeight);
    return b;
}

QLabel *heading(const QString &title) {
    auto *label = new QLabel(title);
    label->setAlignment(Qt::AlignCenter);
    label->setFixedHeight(actionHeight + 5);
    label->setObjectName("monitorHeading");
    return label;
}

QHBoxLayout *fieldset(QVBoxLayout *body, const QString &title) {
    auto *box = new QGroupBox(title);
    auto *row = new QHBoxLayout(box);
#ifdef Q_OS_WIN
    row->setContentsMargins(2, 8, 2, 1);
    row->setSpacing(1);
#else
    row->setContentsMargins(7, 13, 7, 6);
    row->setSpacing(4);
#endif
    body->addWidget(box);
    return row;
}

QComboBox *options(int code, const QString &key) {
    auto *input = new QComboBox;
    input->setObjectName(key);
    input->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    const auto values = decode(code, QByteArray(2, 0), 0).fields.first().choices;
    for (auto i = values.begin(); i != values.end(); ++i)
        input->addItem(i.value(), i.key());
    input->setFixedHeight(actionHeight);
    input->setPlaceholderText("未读取");
    input->setCurrentIndex(-1);
    return input;
}

class Ring final : public QWidget {
  public:
    explicit Ring(QWidget *parent) : QWidget(parent) { setFixedSize(120, 120); }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#1b2028"), 1.6));
        p.setBrush(QColor("#292f39"));
        p.drawEllipse(QPoint(60, 60), 59, 59);
        p.setBrush(QColor("#424951"));
        p.drawEllipse(QPoint(60, 60), 51, 51);
        p.setBrush(QColor("#2a303b"));
        p.drawEllipse(QPoint(60, 60), 25, 25);
    }
};

QIcon arrowIcon(int x, int y) {
    QPixmap icon(32, 32);
    icon.fill(Qt::transparent);
    QPainter p(&icon);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#edf2f6"));
    p.translate(16, 16);
    if (x == 60 && y == 60)
        p.drawRoundedRect(QRectF(-11, -11, 22, 22), 3, 3);
    else {
        p.rotate(-QLineF(QPoint(60, 60), QPoint(x, y)).angle());
        p.drawPolygon(QPolygonF{{8, 0}, {-5, -10}, {-5, 10}});
    }
    p.end();
    return QIcon(icon);
}
} // namespace

MonitorPanel::MonitorPanel(QWidget *parent) : QScrollArea(parent) {
    setObjectName("monitorPanel");
    setFrameShape(QFrame::NoFrame);
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *content = new QWidget;
    content->setObjectName("monitorControls");
    setWidget(content);
    setStyleSheet(R"(
        QWidget#monitorControls { background:#42474f; }
        QLabel#monitorHeading { background:#3b404a; color:#f3f5f9; font-size:14px;
            border-top:1px solid #2c313a; border-bottom:1px solid #2c313a; }
        QGroupBox { padding-top:1px; border:1px solid #303641; border-radius:4px; margin-top:6px;
            font-size:12px; color:#e4e9ee; }
        QGroupBox::title { subcontrol-origin:margin; left:7px; padding:0 3px; }
        QComboBox, QSpinBox { padding:0 3px; min-height:21px; font-size:12px; }
        QPushButton { padding:0 2px; font-size:12px; }
        QCheckBox, QRadioButton { font-size:12px; spacing:3px; }
        QCheckBox:disabled { color:#b7bec8; }
        QCheckBox::indicator, QRadioButton::indicator { width:13px; height:13px; }
        QCheckBox::indicator:unchecked {background:#444b54; border:1px solid #a6aeba; border-radius:2px;}
        QCheckBox::indicator:unchecked:hover {border-color:#71b6db;}
        QPushButton[round="true"] {background:#313640; border:1px solid #222733;
            font-size:19px; border-radius:13px; padding:0;}
        QPushButton[round="true"]:hover {background:#478fb9;}
        QPushButton[round="true"]:pressed {background:#237caa;}
        QPushButton[arrow="true"] {border:0; border-radius:11px; padding:0; background:transparent;
            font-weight:bold; font-size:14px; color:#edf2f6;}
        QPushButton[arrow="true"]:disabled {color:#99a3b0;}
        QPushButton[arrow="true"]:hover {background:#478fb9;}
        QPushButton[arrow="true"]:pressed {background:#24749f;}
        QPushButton#motionStop {border:2px solid #29aec3; background:#404854;
            border-radius:19px; color:#eef2f7; font-size:18px;}
        QPushButton#motionStop:pressed {background:#24749f;}
        QSlider::groove:horizontal {height:8px; border-radius:4px; background:#2b3039;}
        QSlider::sub-page:horizontal {background:#478fb9; border-radius:4px;}
        QSlider::handle:horizontal {width:13px; background:#f3f5f8; margin:-5px 0;
            border:2px solid #478fb9; border-radius:8px;}
    )");
#ifdef Q_OS_WIN
    content->setStyleSheet(R"(
        QLabel, QGroupBox, QComboBox, QSpinBox, QPushButton, QToolButton, QCheckBox, QRadioButton {
            font-size:11px; }
        QGroupBox { margin-top:5px; padding-top:0; }
        QGroupBox::title { left:3px; padding:0 2px; }
        QComboBox, QSpinBox { padding:0 1px; min-height:18px; }
        QPushButton { padding:0 1px; }
        QPushButton[round="true"] { font-size:18px; padding:0; }
        QCheckBox, QRadioButton { spacing:2px; }
        QCheckBox::indicator, QRadioButton::indicator { width:11px; height:11px; }
    )");
#endif
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *title = heading("设备控制");
#ifdef Q_OS_WIN
    title->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    title->setMargin(3);
#endif
    auto *actions = new QHBoxLayout(title);
    actions->setContentsMargins(0, 0, 8, 0);
    actions->addStretch();
    summary = action("设备信息", "monitorOverview");
#ifdef Q_OS_WIN
    summary->setFixedSize(53, 20);
#else
    summary->setFixedSize(68, 23);
#endif
    summary->setToolTip("查看设备型号、固件和算法版本");
    actions->addWidget(summary);
    connect(summary, &QPushButton::clicked, this, &MonitorPanel::overview);
    layout->addWidget(title);
    warning = new QLabel;
    warning->setObjectName("monitorWarning");
    warning->setTextFormat(Qt::PlainText);
    warning->setWordWrap(true);
    warning->setStyleSheet("color:#ffdda8; background:#544435; padding:5px 9px; font-size:12px");
    warning->hide();
    layout->addWidget(warning);
    auto *upper = new QVBoxLayout;
#ifdef Q_OS_WIN
    upper->setContentsMargins(2, 1, 2, 2);
    upper->setSpacing(1);
#else
    upper->setContentsMargins(9, 5, 9, 8);
    upper->setSpacing(3);
#endif
    layout->addLayout(upper);

    auto *row = fieldset(upper, "AI 模式");
    mode = options(0x0B09, "monitorAI");
    // Box and gate are different pointer gestures sharing the 05 wire value.
    mode->removeItem(mode->findData(4));
    mode->setItemText(mode->findData(5), "框选跟踪");
    mode->addItem("波门跟踪", 5);
    mode->setItemData(mode->count() - 1, true, Qt::UserRole + 1);
    // The original acquisition entry is a local action, never an AI mode on the wire.
    mode->addItem("数据采集", 7);
    mode->addItem("动目标跟踪（扩展）", 4);
    mode->setToolTip("设备回报 05 时无法区分框选与波门，默认显示框选。");
    row->addWidget(mode, 3);
    row->addWidget(writeMode = action("应用", "monitorSetAI"), 1);
    connect(writeMode, &QPushButton::clicked, this, [this] {
        const int code = mode->currentData().toInt();
        if (code == 7) {
            mode->setCurrentIndex(mode->findData(reportedMode));
            emit acquisitionRequested();
            return;
        }
        const int size = mode->currentData(Qt::UserRole + 1).toBool() ? gate->checkedId() : code == 6 ? 20 : 0;
        emit modify(0x0B09, {code, 0, 0, size, size});
    });

    row = fieldset(upper, "识别类型");
#ifdef Q_OS_WIN
    auto *classGrid = new QGridLayout;
    classGrid->setSpacing(2);
    row->addLayout(classGrid, 1);
#endif
    for (int i = 0; i < 4; ++i) {
        categories[i] = new QCheckBox;
        categories[i]->setObjectName("monitorClass" + QString::number(i));
#ifdef Q_OS_WIN
        classGrid->addWidget(categories[i], i / 2, i % 2);
#else
        row->addWidget(categories[i]);
#endif
    }
#ifndef Q_OS_WIN
    row->addStretch();
#endif
    row->addWidget(writeClasses = action("应用", "monitorSetClasses"));
#ifdef Q_OS_WIN
    writeClasses->setFixedWidth(27);
#else
    writeClasses->setFixedWidth(43);
#endif
    connect(writeClasses, &QPushButton::clicked, this, [this] {
        QList<int> values;
        for (auto *c : categories)
            values << int(c->isChecked());
        emit modify(0x0B05, values);
    });

    row = fieldset(upper, "波门大小");
    gate = new QButtonGroup(this);
    for (int n : {16, 32, 64, 128}) {
        auto *r = new QRadioButton(QString::number(n));
        r->setObjectName("monitorGate" + QString::number(n));
        r->setToolTip("像素，供跟踪坐标确认时使用");
        gate->addButton(r, n);
        r->setChecked(n == 128);
        row->addWidget(r, 1);
    }
    row = fieldset(upper, "检测区域设置");
    auto *area = action("48M 屏蔽区", "monitorRegions");
    row->addWidget(fence = action("读取围栏", "monitorFence"), 1);
    row->addWidget(drawFence = action("绘制围栏", "monitorDrawFence"), 1);
    drawFence->setToolTip("先读取当前围栏，再点选主码流图像。清除操作也在此处。");
    connect(drawFence, &QPushButton::clicked, this, &MonitorPanel::drawFenceRequested);
#ifdef Q_OS_WIN
    upper->addWidget(area);
#else
    row->addWidget(area, 1);
#endif
    connect(fence, &QPushButton::clicked, this, &MonitorPanel::fenceRequested);
    connect(area, &QPushButton::clicked, this, &MonitorPanel::regions);
    row = new QHBoxLayout;
    upper->addLayout(row);
    row->addWidget(drawIgnore = action("绘制屏蔽区", "btnIgnoreArea"));
    row->addWidget(clearIgnore = action("清空屏蔽区", "btnClearIgnoreArea"));
#ifdef Q_OS_WIN
    if (ui::english()) {
        drawIgnore->setText("Draw mask");
        clearIgnore->setText("Clear masks");
    }
#endif
    for (auto *key : {drawIgnore, clearIgnore})
        key->setToolTip(
            "限 AI-Camera 或 Littro-IPC 的当前视频。请先登录同一设备。此操作没有已验证的读回指令。");
    connect(drawIgnore, &QPushButton::clicked, this, [this] { emit ignoreRequested(false); });
    connect(clearIgnore, &QPushButton::clicked, this, [this] { emit ignoreRequested(true); });
    ignoreStatus = new QLabel;
    ignoreStatus->setObjectName("ignoreStatus");
    ignoreStatus->setTextFormat(Qt::PlainText);
    ignoreStatus->setWordWrap(true);
    ignoreStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    ignoreStatus->hide();
    upper->addWidget(ignoreStatus);
    row = new QHBoxLayout;
    upper->addLayout(row);
    row->addWidget(reference = action("基准点校正", "monitorReference"));
    row->addWidget(resetReference = action("基准复位", "monitorReferenceReset"));
    reference->setToolTip("登录后在同一设备的视频上手动选择基准点");
    resetReference->setToolTip("登录后按原协议发送基准点复位");
    connect(reference, &QPushButton::clicked, this, [this] { emit referenceRequested(false); });
    connect(resetReference, &QPushButton::clicked, this, [this] { emit referenceRequested(true); });
    row = fieldset(upper, "画中画模式");
    row->addWidget(picture = options(0x0B20, "monitorPip"), 3);
    row->addWidget(writePicture = action("应用", "monitorSetPip"), 1);
    connect(writePicture, &QPushButton::clicked, this,
            [this] { emit modify(0x0B20, {picture->currentData().toInt()}); });
    info = new QLabel;
    info->setObjectName("monitorStatus");
    info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    info->setTextFormat(Qt::PlainText);
    info->setStyleSheet("color:#b5dffa; font-size:12px;");
#ifdef Q_OS_WIN
    upper->addWidget(info);
    info->setAlignment(Qt::AlignCenter);
#endif
    row = new QHBoxLayout;
    row->setSpacing(5);
    upper->addLayout(row);
#ifndef Q_OS_WIN
    row->addWidget(info, 1);
#endif
    row->addWidget(query = action("读取控制项", "monitorRefresh"));
    connect(query, &QPushButton::clicked, this, &MonitorPanel::refresh);
    auto *params = action("参数设置", "monitorParameters");
#ifndef Q_OS_WIN
    query->setFixedWidth(80);
    params->setFixedWidth(68);
#endif
    row->addWidget(params);
    connect(params, &QPushButton::clicked, this, &MonitorPanel::parameters);

    auto *tabs = new QHBoxLayout;
    auto *motion = action("云台控制", "monitorMotion");
    auto *panorama = action("预置全景", "monitorPanorama");
#ifdef Q_OS_WIN
    if (ui::english())
        motion->setText("PTZ");
#endif
    auto *group = new QButtonGroup(this);
    for (auto *button : {motion, panorama}) {
        button->setCheckable(true);
        button->setStyleSheet("QPushButton:checked { color:white; background:#417da1; }");
        group->addButton(button);
        tabs->addWidget(button);
    }
    motion->setChecked(true);
    layout->addLayout(tabs);
    auto *stack = new QStackedWidget;
    layout->addWidget(stack, 1);
    auto *controls = new QWidget;
    stack->addWidget(controls);
    auto *controlLayout = new QVBoxLayout(controls);
    controlLayout->setContentsMargins(0, 0, 0, 0);
    controlLayout->setSpacing(0);
    auto *bottom = new QVBoxLayout;
#ifdef Q_OS_WIN
    bottom->setContentsMargins(2, 1, 2, 2);
    bottom->setSpacing(1);
#else
    bottom->setContentsMargins(10, 6, 10, 8);
    bottom->setSpacing(5);
#endif
    controlLayout->addLayout(bottom);
    disc = new Ring(content);
    bottom->addWidget(disc, 0, Qt::AlignHCenter);
    auto press = [this](QPushButton *key, int direction) {
        key->setFocusPolicy(Qt::NoFocus);
        key->setAutoRepeat(false);
        connect(key, &QPushButton::pressed, this, [this, direction] { emit moveLens(direction); });
        connect(key, &QPushButton::released, this, &MonitorPanel::releaseLens);
    };
    struct Arrow {
        int direction, x, y;
        const char *hint;
    };
    for (const Arrow &a : {Arrow{8, 60, 20, "上"}, Arrow{10, 88, 32, "右上"}, Arrow{2, 100, 60, "右"},
                           Arrow{18, 88, 88, "右下"}, Arrow{16, 60, 100, "下"}, Arrow{20, 32, 88, "左下"},
                           Arrow{4, 20, 60, "左"}, Arrow{12, 32, 32, "左上"}, Arrow{0, 60, 60, "停止"}}) {
        auto *key = action({}, a.direction ? "motion" + QString::number(a.direction) : "motionStop");
        key->setParent(disc);
        key->setIcon(arrowIcon(a.x, a.y));
        key->setIconSize(QSize(16, 16));
        key->setProperty("arrow", true);
        const int side = a.direction ? 24 : 38;
        key->setFixedSize(side, side);
        key->move(a.x - side / 2, a.y - side / 2);
        key->setAccessibleName(QString::fromUtf8(a.hint));
        key->setToolTip(a.direction ? ui::text(QString::fromUtf8(a.hint)) + ui::text(" · 按住运动，松开停止")
                                    : ui::text("停止"));
        press(key, a.direction);
    }

    auto *velocityRow = new QHBoxLayout;
    auto *speedLabel = new QLabel("手动速度");
    velocityRow->addWidget(speedLabel);
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setObjectName("monitorHandSpeed");
    slider->setRange(1, 63);
    slider->setValue(clientDefaults::handSpeed);
    velocityRow->addWidget(slider, 1);
    velocity = new QSpinBox;
    velocity->setRange(1, 63);
    velocity->setValue(clientDefaults::handSpeed);
#ifdef Q_OS_WIN
    speedLabel->setText(ui::english() ? "Speed" : "速度");
    speedLabel->setToolTip(ui::text("手动速度"));
    slider->setMinimumWidth(46);
#endif
    velocity->setFixedWidth(52);
    velocityRow->addWidget(velocity);
    connect(velocity, &QSpinBox::valueChanged, slider, &QSlider::setValue);
    connect(slider, &QSlider::valueChanged, velocity, &QSpinBox::setValue);
    bottom->addLayout(velocityRow);

    auto *lens = new QHBoxLayout;
    lens->addWidget(new QLabel("变倍"));
    lens->addWidget(zoomIn = action("+", "monitorZoomIn"));
    auto *zoomSpeed = new QSlider(Qt::Horizontal);
    zoomSpeed->setObjectName("monitorZoomSpeed");
    zoomSpeed->setTracking(false);
    zoomSpeed->setRange(0, 3);
    zoomSpeed->setToolTip("变倍速度 0–3，调节后发送至已登录设备");
    lens->addWidget(zoomSpeed, 1);
    auto *zoomValue = new QLabel("1");
    zoomValue->setObjectName("monitorZoomValue");
    lens->addWidget(zoomValue);
    connect(zoomSpeed, &QSlider::valueChanged, zoomValue, [zoomValue](int value) {
        zoomValue->setText(QString::number(value));
    });
    lens->addWidget(zoomOut = action("−", "monitorZoomOut"));
    bottom->addLayout(lens);
    auto *focus = new QHBoxLayout;
    focus->addWidget(new QLabel("聚焦"));
    focus->addWidget(focusIn = action("+", "monitorFocusIn"));
    focus->addStretch();
    focus->addWidget(focusOut = action("−", "monitorFocusOut"));
    bottom->addLayout(focus);
    if (isolation::simulated()) {
        // Exercise only the original press/release UI. No hardware signal or transport.
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(ui::english() ? "Spot" : "激光"));
        auto *plus = action("+", "btnPtzApertureIn");
        auto *minus = action("−", "btnPtzApertureOut");
        const auto idle = ui::english() ? QString("Demo only") : QString("仅演练");
        auto *indicator = new QLabel(idle);
#ifdef Q_OS_WIN
        row->setSpacing(0);
        indicator->setStyleSheet("font-size:10px");
#endif
        indicator->setObjectName("practiceSpotStatus");
        indicator->setAlignment(Qt::AlignCenter);
        row->addWidget(plus);
        row->addWidget(indicator, 1);
        row->addWidget(minus);
        for (auto *key : {plus, minus}) {
            key->setFixedSize(27, 27);
            key->setProperty("round", true);
            key->setAccessibleName((ui::english() ? "Spot demo " : "激光按键演练 ") + key->text());
            key->setToolTip(ui::english() ? "Practice only. No device command." : "仅演练按键，不发送设备指令");
            connect(key, &QPushButton::pressed, indicator, [key, indicator] {
#ifdef Q_OS_WIN
                indicator->setText((ui::english() ? "Demo held " : "演练按住 ") + key->text());
#else
                indicator->setText((ui::english() ? "Demo · Held " : "演练 · 按住 ") + key->text());
#endif
            });
            connect(key, &QPushButton::released, indicator, [indicator, idle] { indicator->setText(idle); });
        }
        connect(this, &MonitorPanel::releaseLens, indicator, [indicator, idle, plus, minus] {
            plus->setDown(false);
            minus->setDown(false);
            indicator->setText(idle);
        });
        bottom->addLayout(row);
    }
    for (auto *key : {zoomIn, zoomOut, focusIn, focusOut}) {
        key->setFixedSize(27, 27);
        key->setProperty("round", true);
    }
    press(zoomIn, 32);
    press(zoomOut, 64);
    press(focusIn, 256);
    press(focusOut, 128);
    zoomIn->setToolTip("按住拉近，松开停止");
    zoomOut->setToolTip("按住拉远，松开停止");
    focusIn->setToolTip("聚焦 +，松开停止");
    focusOut->setToolTip("聚焦 −，松开停止");
    auto *ids = new QHBoxLayout;
    auto *ptzTitle = new QLabel("云台 ID");
    auto *lensTitle = new QLabel("镜头 ID");
#ifdef Q_OS_WIN
    ids->setSpacing(1);
#endif
    ids->addWidget(ptzTitle);
    addressId = new QSpinBox;
    addressId->setObjectName("monitorPtzId");
    addressId->setRange(0, 15);
    addressId->setFixedWidth(idWidth);
    ids->addWidget(addressId);
    ids->addWidget(lensTitle);
    cameraId = new QSpinBox;
    cameraId->setObjectName("monitorCameraId");
    cameraId->setRange(0, 15);
#ifdef Q_OS_WIN
    cameraId->setButtonSymbols(QAbstractSpinBox::NoButtons);
    cameraId->setFixedWidth(21);
#else
    cameraId->setFixedWidth(idWidth);
#endif
    cameraId->setReadOnly(true);
    ids->addWidget(cameraId);
    bottom->addLayout(ids);
    auto *rain = new QHBoxLayout;
    rain->addWidget(wiperLabel = new QLabel("雨刷"));
    rain->addWidget(wiperDemo = action("雨刷…", "monitorWiperDemo"));
    wiperDemo->setToolTip(ui::text("专用雨刷模拟（仅本机，不连接设备）"));
    wiperDemo->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    wiperDemo->setEnabled(false);
    wiperDemo->hide();
    connect(wiperDemo, &QPushButton::clicked, this, [this] {
        if (!wiperDemo->isEnabled() || !wiperDemo->isVisible() || findChild<WiperSimulator *>())
            return;
        auto *dialog = new WiperSimulator(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    });
    rain->addWidget(wiperOn = action("+", "monitorWiperOn"));
    rain->addWidget(wiperOff = action("−", "monitorWiperOff"));
    for (auto *key : {wiperOn, wiperOff}) {
        key->setFixedSize(27, 27);
        key->setProperty("round", true);
    }
    wiperOn->setToolTip("打开雨刷");
    wiperOff->setToolTip("关闭雨刷");
    auto *wiperMode = new WiperMode(wiper = new QSpinBox);
#ifdef Q_OS_WIN
    // Keep the selected value readable next to the two wiper controls,
    // even with the wider simulator button in place of the wiper label.
    rain->setSpacing(2);
    rain->addStretch();
    bottom->addLayout(rain);
    rain = new QHBoxLayout;
    rain->setSpacing(2);
    wiperMode->setMinimumWidth(ui::english() ? 92 : 72);
    if (auto *selector = wiperMode->findChild<QComboBox *>("monitorWiperMode"))
        selector->setAccessibleName(ui::english() ? "Wiper mode" : "雨刷模式");
#else
    rain->addWidget(new QLabel("模式"));
#endif
    rain->addWidget(wiperMode, 1);
    wiper->setObjectName("monitorWiper");
    wiper->setRange(0, 255);
    wiper->setToolTip("设备原始参数，须按对应固件确认含义");
    rain->addWidget(writeWiper = action("应用", "monitorSetWiper"));
    writeWiper->setFixedWidth(wiperApplyWidth);
    connect(writeWiper, &QPushButton::clicked, this,
            [this] { emit modify(0x0B44, {wiper->value()}); });
    bottom->addLayout(rain);
    telemetry = new QLabel("等待设备上报姿态");
    telemetry->setObjectName("monitorTelemetry");
    telemetry->setAlignment(Qt::AlignCenter);
#ifdef Q_OS_WIN
    telemetry->setWordWrap(true);
#endif
    telemetry->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    telemetry->setStyleSheet("color:#c1cbd6; font-size:12px;");
    bottom->addWidget(telemetry);
    const QStringList titles{"模型选项", "算法版本", "软件 / 型号", "波段", "固件版本", "设备名称"};
    readingsTable = new QTableWidget(titles.size(), 2);
    readingsTable->setObjectName("monitorReadings");
    readingsTable->setHorizontalHeaderLabels({"设备信息", "当前读数"});
    readingsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    readingsTable->setColumnWidth(0, ui::english() ? 145 : 91);
    readingsTable->verticalHeader()->hide();
    readingsTable->verticalHeader()->setMinimumSectionSize(20);
    readingsTable->verticalHeader()->setDefaultSectionSize(23);
    readingsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    readingsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    readingsTable->setAlternatingRowColors(true);
    readingsTable->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
#ifdef Q_OS_WIN
    // The outer scroll area must include the readings even on small displays.
    readingsTable->setMinimumHeight(70);
    readingsTable->setStyleSheet("QTableWidget, QHeaderView::section {font-size:11px; padding:0}");
    readingsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    if (ui::english()) {
        readingsTable->horizontalHeaderItem(1)->setText("Value");
        readingsTable->horizontalHeaderItem(1)->setToolTip(ui::text("当前读数"));
    }
#endif
    for (int i = 0; i < titles.size(); ++i) {
        readingsTable->setItem(i, 0, new QTableWidgetItem(ui::text(titles[i])));
#ifdef Q_OS_WIN
        if (ui::english()) {
            auto *item = readingsTable->item(i, 0);
            item->setToolTip(item->text());
            item->setText(QStringList{"Model", "Algorithm", "Software", "Band", "Firmware", "Name"}[i]);
        }
#endif
        readingsTable->setItem(i, 1, new QTableWidgetItem("—"));
    }
    controlLayout->addWidget(readingsTable, 1);
    auto *local = new QWidget;
    stack->addWidget(local);
    connect(motion, &QPushButton::clicked, this, [this, stack] {
        emit releaseLens();
        stack->setCurrentIndex(0);
    });
    connect(panorama, &QPushButton::clicked, this, [this, stack] {
        emit releaseLens();
        stack->setCurrentIndex(1);
    });
    auto *view = new QVBoxLayout(local);
#ifdef Q_OS_WIN
    // The stack also reserves the size of the hidden panorama page.
    view->setContentsMargins(1, 1, 1, 1);
    view->setSpacing(2);
#else
    view->setSpacing(4);
#endif
    mosaic = new QLabel("尚未加载拼接图");
    tools = new CameraTools(this, bottom, view, mosaic, zoomSpeed, zoomValue);
    connect(tools, &CameraTools::transmissionRequested, this, &MonitorPanel::transmissionRequested);
    connect(wiperOn, &QPushButton::clicked, this, [this] { tools->setWiper(true); });
    connect(wiperOff, &QPushButton::clicked, this, [this] { tools->setWiper(false); });
    auto *history = new QLabel("会话记录 · 保存在本地");
#ifdef Q_OS_WIN
    history->setWordWrap(true);
#endif
    view->addWidget(history);
    positions = new QTableWidget(0, 2);
    positions->setObjectName("monitorPositions");
    positions->setHorizontalHeaderLabels({"时间", "上报姿态"});
    positions->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
#ifdef Q_OS_WIN
    positions->setColumnWidth(0, 59);
    positions->setStyleSheet("QTableWidget, QHeaderView::section {font-size:12px; padding:0}");
    if (ui::english()) {
        auto *orientation = positions->horizontalHeaderItem(1);
        orientation->setToolTip(ui::text(orientation->text()));
        orientation->setText("Orientation");
    }
#else
    positions->setColumnWidth(0, 77);
#endif
    positions->verticalHeader()->hide();
    positions->setEditTriggers(QAbstractItemView::NoEditTriggers);
    positions->setSelectionBehavior(QAbstractItemView::SelectRows);
    positions->setSelectionMode(QAbstractItemView::SingleSelection);
    positions->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    positions->setMinimumHeight(68);
    view->addWidget(positions, 2);
#ifdef Q_OS_WIN
    auto *buttons = new QVBoxLayout;
#else
    auto *buttons = new QHBoxLayout;
#endif
    buttons->addWidget(record = action("记录最近上报位置", "monitorRecord"));
    auto *remove = action("删除记录", "monitorDelete");
    buttons->addWidget(remove);
    view->addLayout(buttons);
    remove->setEnabled(false);
    connect(positions, &QTableWidget::itemSelectionChanged, this, [this, remove] {
        remove->setEnabled(!positions->selectedItems().isEmpty());
    });
    connect(remove, &QPushButton::clicked, this, [this] { positions->removeRow(positions->currentRow()); });
    connect(record, &QPushButton::clicked, this, [this] {
        if (positions->rowCount() >= 100)
            positions->removeRow(99);
        positions->insertRow(0);
        positions->setItem(0, 0, new QTableWidgetItem(QTime::currentTime().toString("HH:mm:ss")));
        positions->setItem(0, 1, new QTableWidgetItem(telemetry->toolTip()));
        positions->resizeRowToContents(0);
        positions->selectRow(0);
    });
    mosaic->setObjectName("monitorMosaic");
    mosaic->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    mosaic->setMinimumHeight(66);
    mosaic->setAlignment(Qt::AlignCenter);
    view->addWidget(mosaic, 1);
    auto *load = action("加载拼接图", "monitorLoad");
    auto *archive = new QToolButton;
    archive->setObjectName("monitorArchive");
    archive->setText(ui::text("通道拼接图"));
    archive->setToolButtonStyle(Qt::ToolButtonTextOnly);
    archive->setPopupMode(QToolButton::MenuButtonPopup);
    archive->setFixedHeight(25);
#ifdef Q_OS_WIN
    archive->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
#endif
    auto *archiveMenu = new QMenu(archive);
    archive->setMenu(archiveMenu);
    auto *folder = archiveMenu->addAction(ui::text("选择 masaic 目录…"));
    folder->setObjectName("monitorArchiveDirectory");
#ifdef Q_OS_WIN
    auto *loaders = new QVBoxLayout;
#else
    auto *loaders = new QHBoxLayout;
#endif
    loaders->addWidget(load, 1);
    loaders->addWidget(archive);
    view->addLayout(loaders);
    const auto directory = [] {
        const QSettings prefs;
        const auto base = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        const auto root = prefs.value("video/folder", QDir(base).filePath("TOFU6")).toString();
        return prefs.value("video/masaicDirectory", QDir(root).filePath("masaic")).toString();
    };
    archive->setToolTip(directory());
    connect(folder, &QAction::triggered, this, [this, archive, directory] {
        const auto root =
            QFileDialog::getExistingDirectory(this, ui::text("选择 masaic 目录…"), directory(),
                                              QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
        if (root.isEmpty())
            return;
        QSettings().setValue("video/masaicDirectory", root);
        archive->setToolTip(root);
        archive->click();
    });
    connect(archive, &QToolButton::clicked, this, [this, directory] {
        const int ch = property("archiveChannel").toInt();
        const QFileInfo base(directory());
        const QFileInfo sub(QDir(base.absoluteFilePath()), QString("Ch%1").arg(ch));
        const QDir dir(sub.absoluteFilePath());
        mosaic->setProperty("archiveChannel", ch);
        mosaic->setToolTip(dir.filePath("show.ini"));
        const auto fail = [this](const QString &reason) {
            mosaic->setText(ui::text(reason));
            console::information(this, "提示", ui::text(reason));
        };
        QFile index(dir.filePath("show.ini"));
        const QFileInfo item(index);
        if (ch < 1 || ch > 64 || !base.isDir() || base.isSymLink() || !sub.isDir() || sub.isSymLink() ||
            !item.isFile() || item.isSymLink() || !index.open(QFile::ReadOnly))
            return fail("没有此通道对应的拼接信息!");
        auto data = index.read(65537);
        if (data.size() > 65536 || index.error() != QFileDevice::NoError)
            return fail("拼接图读取失败");
        if (data.startsWith("\xef\xbb\xbf"))
            data.remove(0, 3);
        // Only the five fixed object names select JPEGs. Never follow paths, deserialize
        // settings or turn an archived angle into a movement command.
        QSet<QByteArray> sections;
        for (const auto &line : data.split('\n'))
            sections.insert(line.trimmed());
        QList<QImage> strips;
        QStringList files;
        for (int i = 1; i <= 5; ++i) {
            const auto name = QString("mosaic%1").arg(i);
            if (!sections.contains(("[" + name + "]").toLatin1()))
                continue;
            const QFileInfo jpg(dir, name + ".jpg");
            if (!jpg.isFile() || jpg.isSymLink() || jpg.size() > 64 * 1024 * 1024)
                continue;
            QImageReader reader(jpg.absoluteFilePath(), "jpeg");
            reader.setAutoDetectImageFormat(false);
            const auto size = reader.size();
            if (size.isEmpty() || qint64(size.width()) * size.height() > 64000000)
                continue;
            reader.setScaledSize(size.scaled(mosaic->size().boundedTo({2048, 1024}), Qt::KeepAspectRatio));
            const auto image = reader.read();
            if (!image.isNull()) {
                strips.append(image);
                files.append(jpg.fileName());
            }
        }
        if (strips.isEmpty())
            return fail("拼接图读取失败");
        QPixmap display(mosaic->size().boundedTo({2048, 1024}));
        display.fill(Qt::black);
        QPainter painter(&display);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const int height = display.height() / int(strips.size());
        for (int i = 0; i < strips.size(); ++i) {
            const QRect row(0, i * height, display.width(), height);
            const auto size = strips[i].size().scaled(row.size(), Qt::KeepAspectRatio);
            painter.drawImage(QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter, size, row), strips[i]);
        }
        painter.end();
        mosaic->setPixmap(display);
        mosaic->setToolTip((dir.absolutePath() + "/" + files.join(", ")).toHtmlEscaped());
    });
    connect(load, &QPushButton::clicked, this, [this] {
        const auto file = QFileDialog::getOpenFileName(this, "加载拼接图", {},
            "全景图 (*.png *.jpg *.jpeg *.bmp)", nullptr, QFileDialog::DontUseNativeDialog);
        if (file.isEmpty())
            return;
        mosaic->setProperty("archiveChannel", {});
        mosaic->setToolTip({});
        if (!QFileInfo::exists(file)) {
            const auto message = ui::text("找不到所选的拼接图文件。");
            mosaic->setText(message);
            console::information(this, "提示", message);
            return;
        }
        QImageReader reader(file);
        const auto size = reader.size();
        if (size.isEmpty() || qint64(size.width()) * size.height() > 64000000)
            return mosaic->setText("无法读取，图片上限为 6400 万像素");
        reader.setScaledSize(size.scaled(mosaic->size(), Qt::KeepAspectRatio));
        const auto image = reader.read();
        if (image.isNull())
            return mosaic->setText("拼接图读取失败");
        mosaic->setPixmap(QPixmap::fromImage(image));
    });
    present({}, false, false, false, 0, {}, 0);
}

void MonitorPanel::resizeEvent(QResizeEvent *event) {
    QScrollArea::resizeEvent(event);
    if (readingsTable) {
#ifndef Q_OS_WIN
        readingsTable->setVisible(height() >= 687);
#endif
        readingsTable->verticalHeader()->setSectionResizeMode(height() > 790 ? QHeaderView::Stretch
                                                                           : QHeaderView::Fixed);
    }
}

void MonitorPanel::setWiperDemoAvailable(bool enabled) {
    wiperLabel->setVisible(!enabled);
    wiperDemo->setEnabled(enabled);
    wiperDemo->setVisible(enabled);
    if (!enabled) {
        if (auto *dialog = findChild<WiperSimulator *>())
            dialog->reject();
    }
}

void MonitorPanel::hideEvent(QHideEvent *event) {
    if (auto *dialog = findChild<WiperSimulator *>())
        dialog->reject();
    emit releaseLens();
    QScrollArea::hideEvent(event);
}

bool MonitorPanel::event(QEvent *event) {
    if (event->type() == QEvent::WindowDeactivate)
        emit releaseLens();
    return QScrollArea::event(event);
}

void MonitorPanel::showWarning(const QString &text) {
    if (warning->text() != text) {
        warning->setText(text);
        warning->setVisible(!text.isEmpty());
        if (!text.isEmpty())
            ensureWidgetVisible(warning, 0, 0);
    }
}

void MonitorPanel::showStatus(const QString &text) {
    info->setText(info->fontMetrics().elidedText(text, Qt::ElideRight, qMax(78, info->width() - 1)));
    info->setToolTip(text);
}

void MonitorPanel::setIgnoreAccess(bool enabled, const QString &notice) {
    drawIgnore->setEnabled(enabled);
    clearIgnore->setEnabled(enabled);
    if (ignoreStatus->text() != notice) {
        ignoreStatus->setText(notice);
        ignoreStatus->setVisible(!notice.isEmpty());
    }
}

void MonitorPanel::present(const QString &address, bool matched, bool busy, bool loggedIn, int algorithm,
                           const QMap<int, QByteArray> &readings, int changed) {
    const bool reset = address != previousAddress || wasMatched != matched || !changed;
    if (address != previousAddress || wasMatched != matched) {
        positions->setRowCount(0);
        mosaic->setProperty("archiveChannel", {});
        mosaic->setToolTip({});
        mosaic->setText(ui::text("尚未加载拼接图"));
    }
    record->setEnabled(matched && readings.contains(0x0C08));
    previousAddress = address;
    wasMatched = matched;
    auto value = [&](int code) {
        return decode(code, matched ? readings.value(code) : QByteArray(), algorithm);
    };
    if (reset) {
        showStatus(matched ? address : ui::text(address.isEmpty() ? "未连接设备" : "请选择对应通道"));
        telemetry->setText(ui::text("等待设备上报姿态"));
        telemetry->setToolTip({});
    }
    summary->setEnabled(matched && (readings.contains(0x0B1E) || readings.contains(0x0E05)));
    query->setEnabled(matched && !busy);
    fence->setEnabled(matched && !busy);
    drawFence->setEnabled(matched && !busy);
    reference->setEnabled(matched && loggedIn && !busy);
    resetReference->setEnabled(matched && loggedIn && !busy);
    for (const auto pair : {qMakePair(0x0B09, mode), qMakePair(0x0B20, picture)}) {
        const auto property = value(pair.first);
        if (pair.second == mode)
            reportedMode = property.fields.isEmpty() ? -1 : property.fields.first().value;
        if (reset || changed == pair.first || property.fields.isEmpty())
            pair.second->setCurrentIndex(property.fields.isEmpty()
                                             ? -1
                                             : pair.second->findData(property.fields.first().value));
        if (pair.second == mode && reportedMode == 7)
            mode->setCurrentIndex(-1);
        const auto valid = property.writable() && !busy && (pair.second != mode || reportedMode != 7);
        pair.second->setEnabled(valid);
        (pair.second == mode ? writeMode : writePicture)->setEnabled(valid);
    }

    const auto types = value(0x0B05);
    const auto names = matched ? labels(algorithm) : QStringList{};
    const bool choices = types.writable() && !names.isEmpty() && !busy;
    for (int i = 0; i < 4; ++i) {
        auto *entry = categories[i];
        entry->setVisible(names.isEmpty() || i < names.size());
        if (reset || changed == 0x0B05 || changed == 0x0B1E || types.fields.isEmpty()) {
            entry->setText(
                ui::text(names.isEmpty() ? QStringList{"人", "车", "船", "无人机"}[i] : names.value(i)));
            entry->setChecked(!names.isEmpty() && types.fields.size() > i && types.fields[i].value);
        }
        entry->setEnabled(choices && i < names.size());
    }
    writeClasses->setEnabled(choices);
    const auto rain = value(0x0B44);
    if (reset || changed == 0x0B44 || rain.fields.isEmpty()) {
        wiper->setSpecialValueText(rain.fields.isEmpty() ? "—" : QString());
        wiper->setValue(rain.fields.isEmpty() ? 0 : rain.fields[0].value);
    }
    WiperMode::setAvailable(wiper, rain.writable() && loggedIn && !busy);
    writeWiper->setEnabled(wiper->isEnabled());
    const bool ptz = matched && !busy && readings.contains(0x0D08);
    disc->setToolTip(ui::text(ptz ? "普通 Pelco-D · 单次最长两秒" : "需先读取同一设备的云台 ID"));
    addressId->setEnabled(ptz);
    wiperOn->setEnabled(ptz && loggedIn);
    wiperOff->setEnabled(ptz && loggedIn);
    disc->setEnabled(ptz);
    for (auto *key : {zoomIn, zoomOut, focusIn, focusOut})
        key->setEnabled(ptz);
    const auto serial = readings.value(0x0D08);
    cameraId->setSpecialValueText(matched && serial.size() >= 6 ? QString() : "—");
    cameraId->setValue(matched && serial.size() >= 6 ? quint8(serial.at(5)) >> 4 : 0);
    if (reset || changed == 0x0B1E || changed == 0x0E05 || changed == -1) {
        const auto combo = matched ? readings.value(0x0B1E) : QByteArray();
        const auto version = matched && readings.contains(0x0E05)
                                 ? inspect(encode(0x0E05, readings.value(0x0E05)))["versions"].toArray()
                                 : QJsonArray();
        auto set = [this](int row, const QString &text) {
            auto *item = readingsTable->item(row, 1);
            item->setText(text.isEmpty() ? "—" : text);
            item->setToolTip(text);
        };
        set(0, combo.isEmpty() ? QString() : ui::codedCaption(model(algorithm)));
        set(1, version.at(2).toString());
        set(2, version.at(1).toString());
        set(3, combo.size() < 2 ? QString() : ui::codedCaption(band(quint8(combo.at(1)) >> 4)));
        set(4, version.at(0).toString());
        set(5, version.at(3).toString());
    }
    if ((changed == 0x0C08 || reset) && matched && readings.contains(0x0C08)) {
        const QString text = value(0x0C08).detail;
        telemetry->setText(text);
        telemetry->setToolTip(text);
    }
}
