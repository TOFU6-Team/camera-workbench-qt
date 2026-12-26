#include "ReadOnlyWindow.h"
#include "desk/Language.h"
#include "device/DeviceWire.h"

#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>

namespace {
QString caption(const char *zh, const char *en) {
    return QString::fromUtf8(ui::english() ? en : zh);
}

QString progress(const ReadOnlyProbe &probe) {
    using State = ReadOnlyProbe::State;
    switch (probe.state()) {
    case State::Idle:
        return caption("点击查询后才会连接。", "No connection until you click Query.");
    case State::Connecting:
        return caption("正在连接…", "Connecting…");
    case State::Version:
        return caption("正在查询版本…", "Reading versions…");
    case State::Model:
        return caption("版本已收到，正在查询模型选项…", "Versions received. Reading model option…");
    case State::Complete:
        return caption("两项回包已校验，连接已关闭。", "Both replies validated. Disconnected.");
    case State::Cancelled:
        return caption("已取消，连接已关闭。", "Cancelled. Disconnected.");
    case State::Timeout:
        return caption("等待超时，已停止。请核对设备地址和服务。", "Timed out. Check address and service.");
    case State::Failed:
        return caption("连接失败或中断，已停止。", "Connection failed or closed. Stopped.");
    case State::Invalid:
        return caption("回包格式或校验异常，已停止。", "Invalid reply or checksum. Stopped.");
    case State::Denied:
        return caption("设备返回状态 0x%1，已停止。请确认是否允许免登录读取。",
                       "Device status 0x%1. Stopped. Check whether unauthenticated reads are allowed.")
            .arg(CameraWire::hex(probe.denialCode()));
    }
    return {};
}
} // namespace

ReadOnlyWindow::ReadOnlyWindow(QWidget *parent) : ReadOnlyWindow(std::nullopt, parent) {}

ReadOnlyWindow::ReadOnlyWindow(quint16 port, QWidget *parent)
    : ReadOnlyWindow(std::optional<quint16>(port), parent) {}

ReadOnlyWindow::ReadOnlyWindow(std::optional<quint16> port, QWidget *parent) : QWidget(parent), probe(port) {
    setObjectName("readOnlyWindow");
    setWindowTitle(caption("TOFU6指挥系统 · 首次只读检查", "TOFU6 · Read-only inspection"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(12);
    auto *heading = new QLabel(port ? caption("本机模拟  ·  只读检查", "Local simulation  ·  Read-only")
                                    : caption("首次只读检查  ·  TCP 8888", "Read-only inspection  ·  TCP 8888"));
    heading->setStyleSheet("font-weight:600; font-size:18px");
    layout->addWidget(heading);
    auto note = [layout](const QString &text) {
        auto *label = new QLabel(text);
        label->setWordWrap(true);
        layout->addWidget(label);
    };
    note(port ? caption("仅连接本机虚拟设备，结果为模拟数据。", "Loopback only. All results are synthetic.")
              : caption("仅查询一台已获授权的设备。不搜索、不登录、不控制、不自动重连。",
                        "Use one authorized device. No discovery, login, control or automatic reconnect."));
    auto *bar = new QHBoxLayout;
    address = new QLineEdit;
    address->setObjectName("readOnlyIp");
    address->setPlaceholderText(caption("输入设备 IPv4 地址", "Enter the device IPv4 address"));
    if (port) {
        address->setText("127.0.0.1");
        address->setReadOnly(true);
    }
    auto *addressLabel = new QLabel(port ? caption("本机 IPv4", "Loopback") : caption("设备 IPv4", "Device"));
    addressLabel->setBuddy(address);
    bar->addWidget(addressLabel);
    bar->addWidget(address, 1);
    start = new QPushButton(caption("只读查询", "Query"));
    start->setObjectName("readOnlyStart");
    start->setProperty("primary", true);
    cancel = new QPushButton(caption("取消查询", "Cancel"));
    cancel->setObjectName("readOnlyCancel");
    for (auto *button : {start, cancel}) {
        button->setAutoDefault(false);
        bar->addWidget(button);
    }
    layout->addLayout(bar);
    status = new QLabel;
    status->setObjectName("readOnlyStatus");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);

    auto section = [this, layout](const QString &title, const QStringList &names) {
        auto *group = new QGroupBox(title);
        auto *grid = new QGridLayout(group);
        grid->setColumnMinimumWidth(0, ui::english() ? 180 : 135);
        grid->setColumnStretch(1, 1);
        for (int i = 0; i < names.size(); ++i) {
            auto *value = new QLabel;
            value->setObjectName("readOnlyValue" + QString::number(readings.size()));
            value->setProperty("rawDisplayText", true);
            value->setTextFormat(Qt::PlainText);
            value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            grid->addWidget(new QLabel(names.at(i)), i, 0);
            grid->addWidget(value, i, 1);
            readings.append(value);
        }
        layout->addWidget(group);
    };
    section(caption("0E05  ·  设备版本", "0E05  ·  Versions"),
            {caption("固件版本", "Firmware"), caption("软件版本 / 设备型号", "Software / device type"),
             caption("算法版本", "Algorithm version"), caption("设备名称", "Device name")});
    section(caption("0B1E  ·  模型与波段", "0B1E  ·  Model and band"),
            {caption("模型选项", "Model option"), caption("波段", "Band"), caption("组合字节", "Combined byte")});
    note(caption("算法版本和模型选项无法确认设备内部的网络架构、YOLO 代际或权重文件。",
                 "These fields cannot identify a network architecture, YOLO generation or weight file."));
    layout->addStretch();
    auto *bottom = new QHBoxLayout;
    auto *privacy = new QLabel(caption("导出时省略 IP、版本原文、设备名称和原始报文。",
                                       "Export omits IP, version text, device name and raw packets."));
    privacy->setWordWrap(true);
    bottom->addWidget(privacy, 1);
    save = new QPushButton(caption("导出脱敏摘要", "Export summary"));
    save->setObjectName("readOnlyExport");
    bottom->addWidget(save);
    layout->addLayout(bottom);
    connect(address, &QLineEdit::textChanged, &probe, &ReadOnlyProbe::clear);
    connect(start, &QPushButton::clicked, this, [this] { probe.start(address->text()); });
    connect(cancel, &QPushButton::clicked, &probe, &ReadOnlyProbe::cancel);
    connect(save, &QPushButton::clicked, this, &ReadOnlyWindow::exportSummary);
    connect(&probe, &ReadOnlyProbe::changed, this, &ReadOnlyWindow::refresh);
    resize(580, 500);
    refresh();
}

void ReadOnlyWindow::refresh() {
    const bool ready = probe.accepts(address->text());
    address->setEnabled(!probe.running());
    start->setEnabled(ready && !probe.running());
    cancel->setEnabled(probe.running());
    save->setEnabled(!probe.summary().isEmpty());
    status->setText(!ready && !address->text().isEmpty()
                        ? caption("地址无效，请输入单台设备的 IPv4 地址，不含端口。",
                                  "Use a single IPv4 address without a port.")
                        : progress(probe));
    const auto versions = probe.versions();
    for (int i = 0; i < 4; ++i)
        readings[i]->setText(versions.value(i, "—"));
    const int code = probe.combination();
    readings[4]->setText(code < 0 ? "—" : ui::codedCaption(CameraWire::model(code & 15)));
    readings[5]->setText(code < 0 ? "—" : ui::codedCaption(CameraWire::band(code >> 4)));
    readings[6]->setText(code < 0 ? "—" : "0x" + CameraWire::hex(code));
}

void ReadOnlyWindow::exportSummary() {
    const auto report = probe.summary();
    if (report.isEmpty())
        return;
    const auto path = QFileDialog::getSaveFileName(this, save->text(), "tofu6-inspection.json", "JSON (*.json)");
    if (path.isEmpty())
        return;
    const auto bytes = QJsonDocument(report).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        QMessageBox::warning(this, save->text(), caption("保存失败，请检查目录权限。", "Could not save file."));
}

void ReadOnlyWindow::closeEvent(QCloseEvent *event) {
    probe.cancel();
    QWidget::closeEvent(event);
}
