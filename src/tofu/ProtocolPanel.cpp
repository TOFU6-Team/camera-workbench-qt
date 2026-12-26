#include "ProtocolPanel.h"
#include "ImageControls.h"
#include "Stream.h"
#include "desk/Language.h"
#include "device/RangeReport.h"
#include <QtWidgets>
#include <limits>

namespace tofu {
namespace {
using ui::text;
QLabel *result(const char *name) {
    auto *field = new QLabel("—");
    field->setObjectName(name);
    field->setTextFormat(Qt::PlainText);
    field->setTextInteractionFlags(Qt::TextSelectableByMouse);
    field->setWordWrap(true);
    field->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return field;
}

QPushButton *action(const char *name, const QString &caption) {
    auto *button = new QPushButton(text(caption));
    button->setAutoDefault(false);
    button->setObjectName(name);
    return button;
}

// Only the read path is shared with the free-form editor. Motion and maintenance
// have their own hold/release and identity checks outside this widget.
bool inquiry(const QJsonObject &obj) {
    const auto b = QByteArray::fromHex(obj["SerialData"].toObject()["Data"].toString().toLatin1());
    if (obj["SerialType"] == "PELCO_D") {
        if (b.size() != 7 || quint8(b[0]) != 0xff || !b[1] || b[2] || b[4] || b[5])
            return false;
        return (b[3] == 0x51 || b[3] == 0x53) && quint8(b[6]) == quint8(quint8(b[1]) + b[3]);
    }
    // VISCA inquiry, one complete addressed frame. No broadcast, chained frames, or commands.
    return b.size() >= 5 && b.size() <= 16 && quint8(b.front()) >= 0x81 && quint8(b.front()) <= 0x87 &&
           b[1] == 0x09 && b.indexOf(char(0xff)) == b.size() - 1;
}

QString scalar(const QJsonValue &v) {
    return v.isDouble() && v.toDouble() >= 0 ? QString::number(v.toDouble(), 'f', 1) : QStringLiteral("—");
}

QString zoomDetails(const QJsonObject &o) {
    const auto number = [](const QJsonValue &v, int decimals = 1) {
        return v.isDouble() && qIsFinite(v.toDouble()) ? QString::number(v.toDouble(), 'f', decimals)
                                                        : QStringLiteral("—");
    };
    const auto coordinate = [](const QJsonValue &v, int limit) {
        const auto value = v.toVariant().toString().trimmed();
        bool ok = false;
        const auto n = value.toDouble(&ok);
        return value.size() <= 32 && ok && qAbs(n) <= limit ? value : QStringLiteral("—");
    };
    QString details;
    if (o.contains("PTZInfoH") || o.contains("PTZInfoV") || o.contains("CamShowMode")) {
        const auto code = o["CamShowMode"].toInt(-1);
        const QString mode = code < 0 ? "—" : code == 0 ? (ui::english() ? "Color" : "彩色")
                                                         : (ui::english() ? "B&W" : "黑白");
        details += (ui::english() ? QStringLiteral("\nPan %1 · Tilt %2 · %3")
                                  : QStringLiteral("\n水平 %1 · 俯仰 %2 · %3"))
                       .arg(number(o["PTZInfoH"]), number(o["PTZInfoV"]), mode);
    }
    if (o.contains("Longitude") || o.contains("Latitude") || o.contains("Height") || o.contains("NorthOffset"))
        details += (ui::english() ? QStringLiteral("\nLon %1 · Lat %2\nHeight %3 · North offset %4")
                                  : QStringLiteral("\n经度 %1 · 纬度 %2\n高度 %3 · 北向偏移 %4"))
                       .arg(coordinate(o["Longitude"], 180), coordinate(o["Latitude"], 90),
                            number(o["Height"]), number(o["NorthOffset"], 2));
    // The 48M application reports the paired TOFU6 separately. Do not
    // substitute the main sensor's zoom, size or angles for a missing field.
    if (o.contains("PTZInfoHTofu6") || o.contains("PTZInfoVTofu6"))
        details += (ui::english() ? QStringLiteral("\nTOFU6 · Pan %1 · Tilt %2")
                                  : QStringLiteral("\nTOFU6 · 水平 %1 · 俯仰 %2"))
                       .arg(number(o["PTZInfoHTofu6"]), number(o["PTZInfoVTofu6"]));
    const auto dimension = [](const QJsonValue &v) {
        return v.toInt() > 0 ? QString::number(v.toInt()) : QStringLiteral("—");
    };
    for (const bool ir : {false, true}) {
        const QString suffix = ir ? "Tofu6IR" : "Tofu6";
        const auto zoom = o.value("ZoomInfo" + suffix);
        const auto w = o.value("ImageWidth" + suffix), h = o.value("ImageHeight" + suffix);
        if (zoom.isUndefined() && w.isUndefined() && h.isUndefined())
            continue;
        const auto band = ir ? text("红外") : text("可见光");
        details += QStringLiteral("\nTOFU6 · %1 %2× · %3 × %4").arg(band, scalar(zoom), dimension(w), dimension(h));
    }
    if (o.contains("VisOrIr")) {
        const auto code = o["VisOrIr"].toInt(-1);
        details += QStringLiteral("\nVisOrIr · %1").arg(code < 0 ? QStringLiteral("—") : QString::number(code));
    }
    return details;
}
} // namespace

ProtocolPanel::ProtocolPanel(std::function<Session()> session,
                             std::function<bool(int, const QJsonObject &)> send)
    : current(std::move(session)), transmit(std::move(send)) {
    setObjectName("tofuProtocol");
    setWidgetResizable(true);
    setFrameStyle(QFrame::NoFrame);
    auto *body = new QWidget;
    setWidget(body);
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(5, 6, 5, 6);
    layout->setSpacing(8);
    auto *stream = new QGroupBox(text("数据通道 · TJSON"));
    auto *live = new QVBoxLayout(stream);
    range = result("protocolRange");
    range->setText(text("等候倍率和测距回报"));
    live->addWidget(range);
    model = result("protocolModel");
    model->setToolTip(text("按厂商 2.0.3.6 解释 ImageSetting.Model，无法判断权重文件或版本。"));
    live->addWidget(model);
    expiry.setSingleShot(true);
    connect(&expiry, &QTimer::timeout, this, [this] { range->setText(text("回报已过期")); });
    ack = result("protocolAck");
    live->addWidget(ack);
    vendor = new QCheckBox(text("新版心跳 · 5 秒，静默不断开"));
    vendor->setObjectName("protocolHeartbeat");
    vendor->setToolTip(text("适用于 2.0.3.6。仅影响当前会话，连接中断仍按原设置处理。"));
    live->addWidget(vendor);
    layout->addWidget(stream);

    image = new ImageControls(model, current, [this](int type, const QJsonObject &value) {
        stopLoop();
        if (pending.isActive() || !transmit(type, value))
            return false;
        ack->setText(text("暂无通道应答"));
        return true;
    });
    layout->addWidget(image);

    auto *editor = new QGroupBox(text("串口透传 · 0x03"));
    auto *grid = new QGridLayout(editor);
    route = new QComboBox;
    route->setObjectName("protocolRoute");
    route->addItems({"PELCO_D", "VISCA", "VISCAIR"});
    input = new QLineEdit;
    input->setObjectName("protocolInput");
    input->setPlaceholderText(text("十六进制字节"));
    input->setClearButtonEnabled(true);
    grid->addWidget(route, 0, 0);
    grid->addWidget(input, 0, 1);
    grid->setColumnStretch(1, 1);
    preview = new QPlainTextEdit;
    preview->setObjectName("protocolPreview");
    preview->setReadOnly(true);
    preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    preview->setFixedHeight(94);
    preview->setTabChangesFocus(true);
    grid->addWidget(preview, 1, 0, 1, 2);
    auto *sample = action("protocolExample", "查询示例");
    auto *dispatch = action("protocolSend", "发送一次查询…");
    grid->addWidget(sample, 2, 0);
    grid->addWidget(dispatch, 2, 1);
    auto *tip = result("protocolHint");
    tip->setText(text("任意帧可预览。联动后可查水平角、俯仰角或 VISCA 参数。"));
    grid->addWidget(tip, 3, 0, 1, 2);
    connect(sample, &QPushButton::clicked, this, [this] {
        input->setText(route->currentIndex() == 0 ? "FF 01 00 51 00 00 52" : "81 09 04 47 FF");
    });
    connect(input, &QLineEdit::textChanged, this, &ProtocolPanel::refresh);
    connect(route, &QComboBox::currentIndexChanged, this, &ProtocolPanel::refresh);
    connect(dispatch, &QPushButton::clicked, this, [this] {
        const auto value = serial();
        if (!inquiry(value)) {
            status->setText(text("仅可发送单条查询，请核对地址、类别和校验字节。"));
            return;
        }
        sendOnce(3, value);
    });
    auto *times = new QSpinBox;
    times->setRange(1, 1000);
    times->setValue(5);
    times->setSuffix(ui::text(" 次"));
    times->setObjectName("protocolCycles");
    auto *interval = new QSpinBox;
    interval->setObjectName("protocolInterval");
    interval->setRange(100, 60000);
    interval->setSuffix(" ms");
    interval->setValue(500);
    local = action("protocolLocal", "本机循环");
    auto *stop = action("protocolStop", "停止演练");
    auto *options = new QHBoxLayout;
    options->addWidget(times);
    options->addWidget(interval);
    grid->addLayout(options, 4, 0, 1, 2);
    grid->addWidget(local, 5, 0);
    grid->addWidget(stop, 5, 1);
    loop.setTimerType(Qt::PreciseTimer);
    connect(local, &QPushButton::clicked, this, [=] {
        if (serial().isEmpty() || !isVisible())
            return;
        if (loop.isActive()) {
            stopLoop();
            return;
        }
        iterations = 0;
        loop.start(interval->value());
        local->setText(ui::english() ? "Stop" : "停止循环");
        status->setText(text("正在本机演练，不向设备发送"));
    });
    connect(stop, &QPushButton::clicked, this, &ProtocolPanel::stopLoop);
    connect(times, &QSpinBox::valueChanged, this, &ProtocolPanel::stopLoop);
    connect(interval, &QSpinBox::valueChanged, this, &ProtocolPanel::stopLoop);
    connect(&loop, &QTimer::timeout, this, [=] {
        const auto value = serial();
        const auto frame = request(3, value);
        Decoder simulated;
        bool equal = false;
        simulated.control = [&](int type, const QJsonObject &body) { equal = type == 3 && body == value; };
        if (!isVisible() || value.isEmpty() || !simulated.feed(frame.left(5)) ||
            !simulated.feed(frame.mid(5)) || !simulated.complete() || !equal) {
            stopLoop();
            return;
        }
        recordSerial(ui::english() ? "Local" : "本机回读", value);
        ++iterations;
        if (iterations >= times->value())
            stopLoop();
        status->setText(text("本机分片回读 %1 / %2 · 未外发").arg(iterations).arg(times->value()));
    });
    layout->addWidget(editor);
    status = result("protocolStatus");
    layout->addWidget(status);
    auto *tools = new QHBoxLayout;
    hideZoom = new QCheckBox(ui::english() ? "Hide ZoomInfo in log" : "记录中隐藏倍率与测距");
    hideZoom->setObjectName("protocolHideZoom");
    hideZoom->setChecked(true);
    tools->addWidget(hideZoom, 1);
    auto *clear = action("protocolClearLog", ui::english() ? "Clear log" : "清空记录");
    tools->addWidget(clear);
    layout->addLayout(tools);
    history = new QPlainTextEdit;
    history->setObjectName("protocolHistory");
    history->setPlaceholderText(ui::english() ? "Serial, loopback and channel ACK · last 200 entries"
                                               : "透传收发、本机回读和通道应答 · 最近 200 条");
    history->setReadOnly(true);
    history->setMaximumBlockCount(200);
    history->setFixedHeight(104);
    history->setTabChangesFocus(true);
    history->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(history);
    connect(clear, &QPushButton::clicked, history, &QPlainTextEdit::clear);
    auto *lens = new QGroupBox(text("最小焦距 · 0x21 / 0x22"));
    auto *rows = new QGridLayout(lens);
    visible = new QLineEdit;
    visible->setObjectName("protocolVis");
    visible->setPlaceholderText(text("可见光"));
    infrared = new QLineEdit;
    infrared->setObjectName("protocolIR");
    infrared->setPlaceholderText(text("红外"));
    visible->setAccessibleName(text("可见光"));
    infrared->setAccessibleName(text("红外"));
    rows->addWidget(new QLabel(text("可见光") + " (mm)"), 0, 0);
    rows->addWidget(new QLabel(text("红外") + " (mm)"), 0, 1);
    rows->addWidget(visible, 1, 0);
    rows->addWidget(infrared, 1, 1);
    query = action("protocolRead", "读取焦距");
    apply = action("protocolWrite", "写入已填值…");
    rows->addWidget(query, 2, 0);
    rows->addWidget(apply, 2, 1);
    readout = result("protocolFocal");
    readout->setText(text("空白通道不写入。写入后请重新读取核对。"));
    rows->addWidget(readout, 3, 0, 1, 2);
    layout->addWidget(lens);
    layout->addStretch();
    pending.setSingleShot(true);
    connect(&pending, &QTimer::timeout, this, [this] {
        setPending(false);
        readout->setText(text("读取超时，未核实焦距"));
    });
    connect(query, &QPushButton::clicked, this, &ProtocolPanel::queryFocal);
    connect(apply, &QPushButton::clicked, this, &ProtocolPanel::applyFocal);
    refresh();
    reset();
}

bool ProtocolPanel::vendorTiming() const {
    return vendor->isChecked();
}
void ProtocolPanel::stopLoop() {
    if (!loop.isActive())
        return;
    loop.stop();
    local->setText(text("本机循环"));
    status->setText(text("已停止演练，共回读 %1 次").arg(iterations));
}

void ProtocolPanel::reset() {
    stopLoop();
    expiry.stop();
    history->clear();
    image->reset();
    model->setText(text("未收到设备模型编号"));
    setPending(false);
    vendor->setChecked(false);
    range->setText(text("等候倍率和测距回报"));
    ack->setText(text("暂无通道应答"));
    status->setText(text("预览不会向设备发送数据"));
    visible->clear();
    infrared->clear();
    requested = {};
    readout->setText(text("空白通道不写入。写入后请重新读取核对。"));
}

void ProtocolPanel::edit(int target, const QString &hex) {
    route->setCurrentIndex(qBound(0, target, 2));
    input->setText(hex);
    input->setFocus();
    ensureWidgetVisible(input);
}

QJsonObject ProtocolPanel::serial() const {
    static const QRegularExpression spaces("\\s+");
    static const QRegularExpression valid("\\A(?:[0-9A-Fa-f]{2}){1,256}\\z");
    const auto hex = input->text().remove(spaces);
    if (!valid.match(hex).hasMatch())
        return {};
    const QJsonObject bytes{{"Data", hex.toUpper()}, {"Lens", int(hex.size() / 2)}};
    return {{"ControlType", "SerialControl"}, {"SerialType", route->currentText()}, {"SerialData", bytes}};
}

void ProtocolPanel::refresh() {
    stopLoop();
    const auto value = serial();
    status->setText(text("预览不会向设备发送数据"));
    if (value.isEmpty()) {
        preview->setPlainText(text("请输入 1 至 256 个完整十六进制字节"));
        return;
    }
    const auto frame = request(3, value);
    preview->setPlainText(QString::fromUtf8(frame.mid(7)) + "\n" +
                          QString::fromLatin1(frame.toHex(' ').toUpper()));
}

void ProtocolPanel::record(const QString &entry) {
    history->appendPlainText(QTime::currentTime().toString("HH:mm:ss.zzz") + "  " + entry);
}
void ProtocolPanel::recordSerial(const QString &source, const QJsonObject &value) {
    const auto kind = value["SerialType"].toString();
    const auto bytes = value["SerialData"].toObject();
    const int size = bytes["Lens"].toInt();
    const auto hex = bytes["Data"].toString();
    // Never display an unrelated JSON field, an invalid length or an untrusted route name.
    if ((kind != "PELCO_D" && kind != "VISCA" && kind != "VISCAIR") || size < 1 || size > 256 ||
        hex.size() != size * 2 || value.contains("Error")) {
        record(source + (ui::english() ? " · Invalid serial data" : " · 串口数据无效"));
        return;
    }
    const auto raw = QByteArray::fromHex(hex.toLatin1());
    if (raw.size() != size) {
        record(source + (ui::english() ? " · Invalid serial bytes" : " · 串口字节无效"));
        return;
    }
    record(QString("%1  %2 · %3 B  %4").arg(source, kind).arg(size).arg(QString::fromLatin1(raw.toHex(' ').toUpper())));
}

void ProtocolPanel::sendOnce(int type, const QJsonObject &value) {
    stopLoop();
    auto *label = type == 3 ? status : readout;
    const auto before = current();
    if (!isVisible() || before.endpoint.isEmpty() || !before.admin || image->busy() || pending.isActive()) {
        label->setText(text("请用管理员账号联动同一设备，并等待当前操作完成。"));
        return;
    }
    const auto description = QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
    const auto decision =
        QMessageBox::question(this, text("确认数据通道操作"),
                              text("向 %1 发送一次以下内容？").arg(before.endpoint) + "\n" + description,
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (decision != QMessageBox::Yes)
        return;
    const auto after = current();
    if (!isVisible() || pending.isActive() || image->busy() || !after.admin || before.endpoint != after.endpoint ||
        before.generation != after.generation || before.authorization != after.authorization ||
        (type == 3 && serial() != value) || !transmit(type, value)) {
        label->setText(text("会话已变化或发送失败，未确认结果"));
        return;
    }
    ack->setText(text("暂无通道应答"));
    if (type == 3) {
        recordSerial(ui::english() ? "Sent" : "已发送", value);
        status->setText(text("查询已发出。通道应答不能确认串口执行结果。"));
    } else {
        requested = value;
        readout->setText(text("已发送设置，请读取焦距核对"));
    }
}

void ProtocolPanel::applyFocal() {
    static const QRegularExpression format(R"(\A(?:[0-9]+(?:\.[0-9]?)?|\.[0-9])\z)");
    QJsonObject values{{"ControlType", "SetMinFocalLength"}};
    for (auto *edit : {visible, infrared}) {
        const auto str = edit->text().trimmed();
        if (str.isEmpty())
            continue;
        bool ok = false;
        const double value = str.toDouble(&ok);
        if (!ok || !format.match(str).hasMatch() || value > std::numeric_limits<int>::max()) {
            readout->setText(text("焦距须为非负数，最多一位小数"));
            return;
        }
        values.insert(edit == visible ? "MinVisFL" : "MinIRFL", value);
    }
    if (values.size() == 1) {
        readout->setText(text("请至少填写一路焦距"));
        return;
    }
    sendOnce(0x21, values);
}

void ProtocolPanel::setPending(bool active) {
    if (active)
        pending.start(3000);
    else
        pending.stop();
    visible->setReadOnly(active);
    infrared->setReadOnly(active);
    query->setEnabled(!active);
    apply->setEnabled(!active);
}

void ProtocolPanel::hideEvent(QHideEvent *event) {
    stopLoop();
    image->cancelRead();
    if (pending.isActive()) {
        setPending(false);
        readout->setText(text("已取消等待读取"));
    }
    QScrollArea::hideEvent(event);
}

void ProtocolPanel::queryFocal() {
    const auto s = current();
    if (!isVisible() || s.endpoint.isEmpty() || image->busy() || pending.isActive() || !transmit(0x22, {})) {
        readout->setText(text("请先联动同一设备并等待通道空闲"));
        return;
    }
    threshold = s.fresh;
    setPending(true);
    readout->setText(text("等候最小焦距回报"));
}

void ProtocolPanel::onAck(int status) {
    const auto meaning = status == 0   ? "协议接收成功"
                         : status == 1 ? "数据包不完整"
                         : status == 2 ? "协议内容错误"
                                       : "未知状态码";
    ack->setText(text("通道 ACK %1 · %2").arg(status).arg(text(meaning)));
    record(ack->text());
}

void ProtocolPanel::onReport(int type, const QJsonObject &obj, quint64 packet) {
    if (type == 3 && obj["ControlType"] == "SerialControl") {
        recordSerial(ui::english() ? "Received" : "收到报文", obj);
        return;
    }
    if ((type == 1 || type == 5) && obj["ControlType"] == "ImageSetting") {
        if (!image->observe(obj, packet))
            return;
        // The category in a report is the units digit, not the complete
        // selection index of the separate write command.
        const int code = obj.value("Model").toInt(-1);
        if (code < 0 || obj.contains("Error")) {
            model->setText(text("未收到设备模型编号"));
            return;
        }
        static const QStringList kinds = {"人车", "船舶", "无人机", "飞机和直升机", "鸟类"};
        const auto band = code / 10;
        const auto kind = code % 10;
        QStringList parts;
        if (band <= 1)
            parts << text(band == 0 ? "可见光" : "红外");
        if (kind >= 2 && kind <= 6)
            parts << text(kinds.at(kind - 2));
        else
            parts << text("类别未标明");
        model->setText(text("模型编号 %1 · %2").arg(code).arg(parts.join(" / ")));
        return;
    }
    if ((type == 1 || type == 5) && obj["ControlType"] == "ZoomInfo") {
        if (obj.contains("Error")) {
            expiry.stop();
            range->setText(text("回报已过期"));
            return;
        }
        const auto distance = RangeReport::laserRange(obj);
        if (!hideZoom->isChecked()) {
            record(QString("ZoomInfo %1 · IR %2 · LaserRange %3")
                       .arg(scalar(obj["ZoomInfo"]), scalar(obj["ZoomInfoIR"]),
                            distance.isEmpty() ? QStringLiteral("—") : distance));
        }
        range->setText(text("可见光 %1  ·  红外 %2  ·  测距原值 %3")
                           .arg(scalar(obj["ZoomInfo"]), scalar(obj["ZoomInfoIR"]),
                                distance.isEmpty() ? QStringLiteral("—") : distance) + zoomDetails(obj));
        expiry.start(5000);
        return;
    }
    if (type != 0x22 || obj["ControlType"] != "GetMinFocalLength" || !pending.isActive() ||
        packet < threshold)
        return;
    setPending(false);
    if (obj.contains("Error") || (!obj["MinVisFL"].isDouble() && !obj["MinIRFL"].isDouble())) {
        readout->setText(text("焦距回报格式无效，输入未改动"));
        return;
    }
    bool matches = true;
    for (const auto key : {"MinVisFL", "MinIRFL"}) {
        const auto value = obj.value(key);
        const bool blank = value.isUndefined() || value.isNull() ||
                           (value.isString() && value.toString().trimmed().isEmpty());
        if (!blank && (!value.isDouble() || value.toDouble() < 0 ||
                       value.toDouble() > std::numeric_limits<int>::max())) {
            readout->setText(text("焦距回报格式无效，输入未改动"));
            return;
        }
        if (requested.contains(key) && value != requested.value(key))
            matches = false;
    }
    auto render = [](const QJsonValue &v) { return v.isDouble() ? scalar(v) : QString(); };
    visible->setText(render(obj["MinVisFL"]));
    infrared->setText(render(obj["MinIRFL"]));
    if (requested.isEmpty())
        readout->setText(text("已读取，空白表示未提供"));
    else
        readout->setText(text(matches ? "本次读回与上次写入值一致" : "读回缺项或与上次写入值不同"));
}
} // namespace tofu
