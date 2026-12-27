#include "ImageControls.h"
#include "Stream.h"
#include "desk/Language.h"

#include <QtWidgets>

namespace tofu {
namespace {
constexpr int Pip = 0x07, Model = 0x08, Digital = 0x0a;
QString lang(const QString &cn, const QString &en) {
    return ui::english() ? en : cn;
}
QLabel *line(const QString &name) {
    auto *label = new QLabel;
    label->setObjectName(name);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}
QStringList pipLabels() {
    return {lang("大图可见光", "Thermal in visible"), lang("红外", "Infrared"), lang("可见光", "Visible"),
            lang("融合", "Fusion"), lang("大图红外", "Visible in thermal")};
}
int modelValue(int code, int choice) {
    if (choice < 0 || choice > 6 || code < 0 || code > 19)
        return -1;
    if (choice < 2)
        return code / 10;
    const int kind = code % 10;
    return kind >= 2 && kind <= 6 ? kind : -1;
}
QString enumText(const QJsonValue &v, const QStringList &labels) {
    auto code = v.toInt(-1);
    return code < 0 ? QStringLiteral("—") : labels.value(code, QString("#%1").arg(code));
}
QString maxFocal(const QJsonValue &value, bool infrared) {
    const QString raw = value.toVariant().toString();
    const QString s = raw.trimmed();
    if (s.isEmpty() || s.size() > 32)
        return QStringLiteral("—");
    bool ok = false;
    const auto n = s.toDouble(&ok);
    if (ok && qIsFinite(n) && n >= 0)
        return s;
    if (!value.isString() || raw != s)
        return QStringLiteral("—");
    static const QRegularExpression visible(R"(\A([0-9]+)x([0-9]+M\+?)([0-9]+)\z)");
    static const QRegularExpression thermal(R"(\A([0-9]+)x([SU])([0-9]+)\z)");
    const auto match = (infrared ? thermal : visible).match(s);
    if (!match.hasMatch())
        return QStringLiteral("—");
    const auto divisor = match.captured(1).toUInt(&ok);
    if (!ok || !divisor)
        return QStringLiteral("—");
    const auto numerator = match.captured(3).toUInt(&ok);
    if (!ok)
        return QStringLiteral("—");
    // Round the two integer fields to tenths without binary floating-point ties.
    const quint64 tenths = (quint64(numerator) * 10 + divisor / 2) / divisor;
    return lang("%1（比值 %2.%3）", "%1 (ratio %2.%3)").arg(s).arg(tenths / 10).arg(tenths % 10);
}
QString describe(const QJsonObject &o) {
    const auto size = enumText(o["ImageSize"], {"1080P", "720P", "D1", "1440P"});
    const auto codec = enumText(o["ImageCode"], {"H264", "H265"});
    const auto rate = o["ImageBit"].toInt(-1);
    const auto mode = enumText(o["WorkMode"], {lang("AI 关闭", "AI off"), lang("识别", "Detection"),
                                               lang("自动跟踪", "Auto tracking"), lang("点选跟踪", "Click tracking"),
                                               lang("框选跟踪", "ROI tracking")});
    return lang("%1 · %2 · 码率原值 %3\n%4 · %5\n可见光上限 %6 · 红外上限 %7",
                "%1 · %2 · ImageBit %3\n%4 · %5\nMaxVisFL %6 · MaxIRFL %7")
        .arg(size, codec, rate >= 0 ? QString::number(rate) : QStringLiteral("—"), mode,
             enumText(o["PipShow"], pipLabels()), maxFocal(o["MaxVisFL"], false),
             maxFocal(o["MaxIRFL"], true));
}
} // namespace

ImageControls::ImageControls(QLabel *model, std::function<Session()> session,
                             std::function<bool(int, const QJsonObject &)> send)
    : QGroupBox(lang("设备图像参数 · TJSON", "Device image settings · TJSON")),
      current(std::move(session)), transmit(std::move(send)), modelLabel(model) {
    auto *grid = new QGridLayout(this);
    details = line("protocolImageInfo");
    grid->addWidget(details, 0, 0, 1, 2);
    read = new QPushButton(lang("读取图像参数", "Read image settings"));
    read->setObjectName("protocolImageRead");
    apply = new QPushButton(lang("确认写入…", "Review and send…"));
    apply->setObjectName("protocolImageApply");
    read->setAutoDefault(false);
    apply->setAutoDefault(false);
    setting = new QComboBox;
    setting->setObjectName("protocolImageField");
    setting->addItem(lang("画中画", "Picture in picture"), Pip);
    setting->addItem(lang("设备预置模型", "Device preset"), Model);
    setting->addItem(lang("数字变倍", "Digital zoom"), Digital);
    choice = new QComboBox;
    choice->setObjectName("protocolImageValue");
    for (auto *combo : {setting, choice}) {
        combo->setMinimumContentsLength(6);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }
    grid->addWidget(setting, 1, 0);
    grid->addWidget(choice, 1, 1);
    preview = new QPlainTextEdit;
    preview->setReadOnly(true);
    preview->setObjectName("protocolImagePreview");
    preview->setFixedHeight(78);
    preview->setTabChangesFocus(true);
    grid->addWidget(preview, 2, 0, 1, 2);
    grid->addWidget(read, 3, 0);
    grid->addWidget(apply, 3, 1);
    status = line("protocolImageStatus");
    grid->addWidget(status, 4, 0, 1, 2);
    connect(setting, &QComboBox::currentIndexChanged, this, &ImageControls::options);
    connect(choice, &QComboBox::currentIndexChanged, this, &ImageControls::draft);
    connect(read, &QPushButton::clicked, this, &ImageControls::query);
    connect(apply, &QPushButton::clicked, this, &ImageControls::write);
    fresh.setSingleShot(true);
    fresh.setTimerType(Qt::PreciseTimer);
    connect(&fresh, &QTimer::timeout, this, [this] {
        clearReadback();
        draft();
        status->setText(lang("参数已过期，请重新读取。", "Settings expired. Read again."));
    });
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, [this] {
        clearReadback();
        pending(false);
        status->setText(lang("读取超时，未核实设备状态", "Read timed out. Device state unverified."));
    });
    reset();
    options();
}

void ImageControls::options() {
    QSignalBlocker guard(choice);
    choice->clear();
    if (type() == Pip)
        choice->addItems(pipLabels());
    else if (type() == Model)
        choice->addItems({lang("可见光模型", "Visible"), lang("红外模型", "Infrared"),
                          lang("人车", "Person / vehicle"), lang("船舶", "Ship"), lang("无人机", "Drone"),
                          lang("飞机和直升机", "Aircraft"), lang("鸟类", "Bird"),
                          lang("自定义（预览）", "Custom (preview)")});
    else
        choice->addItems({lang("关闭", "Off"), lang("开启", "On")});
    draft();
}
int ImageControls::type() const {
    return setting->currentData().toInt();
}
int ImageControls::selection() const {
    return choice->currentIndex();
}
QJsonObject ImageControls::payload() const {
    const auto n = selection();
    if (type() == Pip)
        return {{"ControlType", "PipShowSetting"}, {"PipShow", n == 4 ? 16 : n}};
    if (type() == Model)
        return {{"ControlType", "ModelSetting"}, {"Model", n}};
    return {{"ControlType", "DigitalZoomSetting"}, {"DigitalZoom", n}};
}

int ImageControls::reported() const {
    if (!fresh.isActive() || selection() < 0)
        return -1;
    if (type() == Pip)
        return reportedPip;
    return type() == Model ? modelValue(reportedModel, selection()) : -1;
}

void ImageControls::draft() {
    const auto frame = request(type(), payload());
    preview->setPlainText(QString::fromUtf8(frame.mid(7)) + "\n" + QString::fromLatin1(frame.toHex(' ').toUpper()));
    choice->setToolTip(choice->currentText());
    const bool previewOnly = type() == Digital || (type() == Model && selection() == 7);
    const bool writable = !previewOnly && !busy() && !expectedType && reported() >= 0 &&
                          reported() != selection() && sameSession() && current().admin;
    apply->setEnabled(writable);
    apply->setToolTip(previewOnly ? lang("未确认读回字段，仅可预览。", "No verified readback. Preview only.")
                      : lang("先读取当前设备值，再选择不同的设置。", "Read this device first, then select a different value."));
    if (busy() || expectedType)
        return;
    if (previewOnly)
        status->setText(apply->toolTip());
    else if (reported() >= 0 && !current().admin)
        status->setText(ui::text("请用管理员账号联动同一设备，并等待当前操作完成。"));
    else if (reported() == selection() && selection() >= 0)
        status->setText(lang("与读回值相同，无需写入。", "Already set. No write needed."));
    else if (type() == Model)
        status->setText(lang("只切换设备预置编号，不上传权重。", "Device presets only. No weights are uploaded."));
    else
        status->setText(writable ? lang("请核对预览，确认后才发送。", "Review the preview before sending.")
                                 : apply->toolTip());
}
void ImageControls::pending(bool active) {
    if (active)
        timeout.start(3000);
    else
        timeout.stop();
    read->setEnabled(!active);
    draft();
}
void ImageControls::clearReadback() {
    // Invalidate both the summary and the separate model label. Keep the
    // operator's draft and the expected readback across timeouts.
    fresh.stop();
    reportedPip = reportedModel = -1;
    details->setText(lastReportTime.isEmpty()
                         ? lang("等候图像参数回报", "Waiting for image settings")
                         : lang("参数未核实 · 上次回报 %1", "Unverified · last report %1").arg(lastReportTime));
    modelLabel->setText(lastReportTime.isEmpty() ? ui::text("未收到设备模型编号")
                                                 : lang("模型编号未核实", "Model code unverified"));
}
void ImageControls::reset() {
    lastReportTime.clear();
    clearReadback();
    expectedType = 0;
    source = {};
    pending(false);
}
void ImageControls::cancelRead() {
    if (fresh.isActive() || timeout.isActive())
        clearReadback();
    draft();
    if (timeout.isActive()) {
        pending(false);
        status->setText(lang("已取消等待读取", "Read cancelled"));
    }
}

bool ImageControls::sameSession() const {
    const auto now = current();
    return !source.endpoint.isEmpty() && source.endpoint == now.endpoint &&
           source.generation == now.generation && source.authorization == now.authorization;
}
void ImageControls::query() {
    if (!isVisible() || busy())
        return;
    const auto before = current();
    clearReadback();
    draft();
    if (before.endpoint.isEmpty() || !transmit(5, {})) {
        status->setText(ui::text("请先联动同一设备并等待通道空闲"));
        return;
    }
    source = before;
    pending(true);
    status->setText(lang("正在读取图像参数…", "Reading image settings…"));
}

void ImageControls::write() {
    if (!isVisible() || busy() || expectedType || reported() < 0 || reported() == selection())
        return;
    if (!current().admin || !sameSession()) {
        status->setText(ui::text("请用管理员账号联动同一设备，并等待当前操作完成。"));
        return;
    }
    const auto command = payload();
    const auto frameType = type();
    const int wanted = selection();
    confirming = true;
    const auto decision = QMessageBox::question(
        this, ui::text("确认数据通道操作"),
        ui::text("向 %1 发送一次以下内容？").arg(source.endpoint) + "\n" + setting->currentText() +
            " · " + choice->currentText() + "\n" + QString::fromUtf8(QJsonDocument(command).toJson(QJsonDocument::Compact)),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    confirming = false;
    draft();
    if (decision != QMessageBox::Yes)
        return;
    if (!isVisible() || !sameSession() || !current().admin || payload() != command ||
        !apply->isEnabled() || !transmit(frameType, command)) {
        status->setText(ui::text("会话已变化或发送失败，未确认结果"));
        return;
    }
    clearReadback();
    expectedType = frameType;
    expectedValue = wanted;
    draft();
    status->setText(lang("已发送。请重新读取图像参数核对。", "Sent. Read image settings again to verify."));
}
bool ImageControls::observe(const QJsonObject &o, quint64 packet) {
    if (timeout.isActive() && (packet < source.fresh || !sameSession()))
        return false;
    const bool error = o.contains("Error");
    if (!error)
        lastReportTime = QTime::currentTime().toString("HH:mm:ss");
    details->setText(error ? lang("设备返回错误", "Device reported an error") : describe(o));
    const auto pip = o.value("PipShow").toInt(-1);
    const int model = error ? -1 : o.value("Model").toInt(-1);
    const int mode = !error && pip >= 0 && pip <= 4 ? pip : -1;
    if (!timeout.isActive()) {
        // A new unsolicited report may invalidate the state the operator reviewed.
        if (fresh.isActive() && (error || mode != reportedPip || model != reportedModel || !sameSession())) {
            fresh.stop();
            draft();
            status->setText(lang("图像参数已变化，请重新读取。", "Settings changed. Read again."));
        }
        return true;
    }
    const auto target = expectedType;
    reportedPip = mode;
    reportedModel = model;
    // An incomplete report can still describe the stream. It cannot verify
    // a pending write or open a new write window for an unrelated field.
    const int actual = target == Pip ? mode : modelValue(model, expectedValue);
    const bool usable = target ? actual >= 0 : mode >= 0 || modelValue(model, 0) >= 0;
    if (usable) {
        expectedType = 0;
        fresh.start(30000);
    }
    pending(false);
    if (error) {
        status->setText(lang("读取失败，未核实设备状态", "Read failed. Device state unverified."));
    } else if (!usable) {
        status->setText(target ? lang("未取得上次写入字段的有效回报，请重新读取。",
                                     "Missing or invalid readback for the last write. Read again.")
                               : lang("未取得有效的画中画或模型编号，仅显示已有参数。",
                                      "No valid picture-in-picture or model code. Display only."));
    } else if (target) {
        status->setText(ui::text(actual == expectedValue ? "本次读回与上次写入值一致"
                                                         : "读回缺项或与上次写入值不同"));
    } else if (!current().admin) {
        status->setText(lang("已读取。写入需要管理员权限。", "Read complete. Admin rights required to write."));
    } else {
        status->setText(lang("已读取。30 秒内仅可写入能核对的字段。",
                             "Read complete. Only verifiable settings can be changed for 30 s."));
    }
    return true;
}
} // namespace tofu
