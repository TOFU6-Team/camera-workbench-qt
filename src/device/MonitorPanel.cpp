#include "MonitorPanel.h"
#include "DeviceSettings.h"
#include "DeviceWire.h"
#include <QtWidgets>

using namespace CameraWire;

namespace {
QPushButton *action(const QString &text, const QString &key) {
    auto *b = new QPushButton(text);
    b->setObjectName(key);
    b->setAutoDefault(false);
    b->setCursor(Qt::PointingHandCursor);
    b->setMinimumWidth(0);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    b->setFixedHeight(25);
    return b;
}

QLabel *heading(const QString &title) {
    auto *label = new QLabel(title);
    label->setAlignment(Qt::AlignCenter);
    label->setFixedHeight(30);
    label->setObjectName("monitorHeading");
    return label;
}

QHBoxLayout *fieldset(QVBoxLayout *body, const QString &title) {
    auto *box = new QGroupBox(title);
    auto *row = new QHBoxLayout(box);
    row->setContentsMargins(7, 13, 7, 6);
    row->setSpacing(4);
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
    input->setFixedHeight(25);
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
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *title = heading("设备控制");
    auto *actions = new QHBoxLayout(title);
    actions->setContentsMargins(0, 0, 8, 0);
    actions->addStretch();
    summary = action("设备信息", "monitorOverview");
    summary->setFixedSize(68, 23);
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
    upper->setContentsMargins(9, 5, 9, 8);
    upper->setSpacing(3);
    layout->addLayout(upper);

    auto *row = fieldset(upper, "AI 模式");
    mode = options(0x0B09, "monitorAI");
    row->addWidget(mode, 3);
    row->addWidget(writeMode = action("应用", "monitorSetAI"), 1);
    connect(writeMode, &QPushButton::clicked, this, [this] {
        const auto size = gate->checkedId();
        emit modify(0x0B09, {mode->currentData().toInt(), 0, 0, size, size});
    });

    row = fieldset(upper, "识别类型");
    for (int i = 0; i < 4; ++i) {
        categories[i] = new QCheckBox;
        categories[i]->setObjectName("monitorClass" + QString::number(i));
        row->addWidget(categories[i]);
    }
    row->addStretch();
    row->addWidget(writeClasses = action("应用", "monitorSetClasses"));
    writeClasses->setFixedWidth(43);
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
        r->setToolTip("像素，供跟踪坐标确认时使用");
        gate->addButton(r, n);
        r->setChecked(n == 128);
        row->addWidget(r, 1);
    }
    row = fieldset(upper, "检测区域设置");
    auto *area = action("绘制屏蔽区域", "monitorRegions");
    row->addWidget(fence = action("读取围栏", "monitorFence"), 1);
    row->addWidget(area, 1);
    connect(fence, &QPushButton::clicked, this, &MonitorPanel::fenceRequested);
    connect(area, &QPushButton::clicked, this, &MonitorPanel::regions);
    row = fieldset(upper, "画中画模式");
    row->addWidget(picture = options(0x0B20, "monitorPip"), 3);
    row->addWidget(writePicture = action("应用", "monitorSetPip"), 1);
    connect(writePicture, &QPushButton::clicked, this,
            [this] { emit modify(0x0B20, {picture->currentData().toInt()}); });
    row = new QHBoxLayout;
    row->setSpacing(5);
    upper->addLayout(row);
    info = new QLabel;
    info->setObjectName("monitorStatus");
    info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    info->setTextFormat(Qt::PlainText);
    info->setStyleSheet("color:#b5dffa; font-size:12px;");
    row->addWidget(info, 1);
    row->addWidget(query = action("读取控制项", "monitorRefresh"));
    query->setFixedWidth(80);
    connect(query, &QPushButton::clicked, this, &MonitorPanel::refresh);
    auto *params = action("参数设置", "monitorParameters");
    params->setFixedWidth(68);
    row->addWidget(params);
    connect(params, &QPushButton::clicked, this, &MonitorPanel::parameters);

    layout->addWidget(heading("云台控制"));
    auto *bottom = new QVBoxLayout;
    bottom->setContentsMargins(10, 6, 10, 8);
    bottom->setSpacing(5);
    layout->addLayout(bottom);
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
        key->setToolTip(a.direction ? QString::fromUtf8(a.hint) + " · 按住运动，松开停止" : "停止");
        press(key, a.direction);
    }

    auto *velocityRow = new QHBoxLayout;
    velocityRow->addWidget(new QLabel("手动速度"));
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(1, 63);
    slider->setValue(13);
    velocityRow->addWidget(slider, 1);
    velocity = new QSpinBox;
    velocity->setRange(1, 63);
    velocity->setValue(13);
    velocity->setFixedWidth(52);
    velocityRow->addWidget(velocity);
    connect(velocity, &QSpinBox::valueChanged, slider, &QSlider::setValue);
    connect(slider, &QSlider::valueChanged, velocity, &QSpinBox::setValue);
    bottom->addLayout(velocityRow);

    auto *lens = new QHBoxLayout;
    lens->addWidget(new QLabel("变倍"));
    lens->addWidget(zoomIn = action("+", "monitorZoomIn"));
    lens->addWidget(zoomOut = action("−", "monitorZoomOut"));
    for (auto *key : {zoomIn, zoomOut}) {
        key->setFixedSize(27, 27);
        key->setProperty("round", true);
    }
    press(zoomIn, 32);
    press(zoomOut, 64);
    zoomIn->setToolTip("按住拉近，松开停止");
    zoomOut->setToolTip("按住拉远，松开停止");
    lens->addStretch();
    lens->addWidget(new QLabel("云台 ID"));
    addressId = new QSpinBox;
    addressId->setObjectName("monitorPtzId");
    addressId->setRange(0, 15);
    addressId->setFixedWidth(52);
    lens->addWidget(addressId);
    bottom->addLayout(lens);
    auto *rain = new QHBoxLayout;
    rain->addWidget(new QLabel("雨刷模式"));
    rain->addWidget(wiper = new QSpinBox, 1);
    wiper->setObjectName("monitorWiper");
    wiper->setRange(0, 255);
    wiper->setToolTip("设备原始参数，须按对应固件确认含义");
    rain->addWidget(writeWiper = action("应用", "monitorSetWiper"));
    writeWiper->setFixedWidth(52);
    connect(writeWiper, &QPushButton::clicked, this,
            [this] { emit modify(0x0B44, {wiper->value()}); });
    bottom->addLayout(rain);
    telemetry = new QLabel("等待设备上报姿态");
    telemetry->setObjectName("monitorTelemetry");
    telemetry->setAlignment(Qt::AlignCenter);
    telemetry->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    telemetry->setStyleSheet("color:#c1cbd6; font-size:12px;");
    bottom->addWidget(telemetry);
    const QStringList titles{"模型选项", "算法版本", "软件 / 型号", "波段", "固件版本", "设备名称"};
    readingsTable = new QTableWidget(titles.size(), 2);
    readingsTable->setHorizontalHeaderLabels({"设备信息", "当前读数"});
    readingsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    readingsTable->setColumnWidth(0, 91);
    readingsTable->verticalHeader()->hide();
    readingsTable->verticalHeader()->setMinimumSectionSize(20);
    readingsTable->verticalHeader()->setDefaultSectionSize(23);
    readingsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    readingsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    readingsTable->setAlternatingRowColors(true);
    readingsTable->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    for (int i = 0; i < titles.size(); ++i) {
        readingsTable->setItem(i, 0, new QTableWidgetItem(titles[i]));
        readingsTable->setItem(i, 1, new QTableWidgetItem("—"));
    }
    layout->addWidget(readingsTable, 1);
    present({}, false, false, 0, {}, 0);
}

void MonitorPanel::resizeEvent(QResizeEvent *event) {
    QScrollArea::resizeEvent(event);
    if (readingsTable) {
        readingsTable->setVisible(height() >= 687);
        readingsTable->verticalHeader()->setSectionResizeMode(height() > 790 ? QHeaderView::Stretch
                                                                           : QHeaderView::Fixed);
    }
}

void MonitorPanel::hideEvent(QHideEvent *event) {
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

void MonitorPanel::present(const QString &address, bool matched, bool busy, int algorithm,
                           const QMap<int, QByteArray> &readings, int changed) {
    const bool reset = address != previousAddress || wasMatched != matched || !changed;
    previousAddress = address;
    wasMatched = matched;
    auto value = [&](int code) {
        return decode(code, matched ? readings.value(code) : QByteArray(), algorithm);
    };
    if (reset) {
        showStatus(matched ? address : address.isEmpty() ? "未连接设备" : "请选择对应通道");
        telemetry->setText("等待设备上报姿态");
        telemetry->setToolTip({});
    }
    summary->setEnabled(matched && (readings.contains(0x0B1E) || readings.contains(0x0E05)));
    query->setEnabled(matched && !busy);
    fence->setEnabled(matched && !busy);
    for (const auto pair : {qMakePair(0x0B09, mode), qMakePair(0x0B20, picture)}) {
        const auto property = value(pair.first);
        if (reset || changed == pair.first || property.fields.isEmpty())
            pair.second->setCurrentIndex(property.fields.isEmpty()
                                             ? -1
                                             : pair.second->findData(property.fields.first().value));
        const auto valid = property.writable() && !busy;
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
            entry->setText(names.isEmpty() ? QStringList{"人", "车", "船", "无人机"}[i] : names.value(i));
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
    wiper->setEnabled(rain.writable() && !busy);
    writeWiper->setEnabled(wiper->isEnabled());
    const bool ptz = matched && !busy && readings.contains(0x0D08);
    disc->setToolTip(ptz ? "普通 Pelco-D · 单次最长两秒" : "需先读取同一设备的云台 ID");
    addressId->setEnabled(ptz);
    disc->setEnabled(ptz);
    zoomIn->setEnabled(disc->isEnabled());
    zoomOut->setEnabled(disc->isEnabled());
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
        set(0, combo.isEmpty() ? QString() : model(algorithm));
        set(1, version.at(2).toString());
        set(2, version.at(1).toString());
        set(3, combo.size() < 2 ? QString() : band(quint8(combo.at(1)) >> 4));
        set(4, version.at(0).toString());
        set(5, version.at(3).toString());
    }
    if ((changed == 0x0C08 || reset) && matched && readings.contains(0x0C08)) {
        const QString text = value(0x0C08).detail;
        telemetry->setText(text);
        telemetry->setToolTip(text);
    }
}
