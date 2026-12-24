#include "AcquisitionSetup.h"
#include "DeviceSettings.h"
#include "DeviceWire.h"
#include "desk/Language.h"
#include <QtWidgets>

namespace CameraWire {
namespace {
struct Step {
    int code;
    QByteArray data;
    QString title;
    QByteArray expected;
};

class CaptureDialog final : public QDialog {
  public:
    using QDialog::QDialog;
    std::function<void()> stop;
    void reject() override {
        if (stop)
            stop();
        else
            QDialog::reject();
    }
};
} // namespace
AcquisitionResult prepareCapture(QWidget *parent, Session &session, const QString &host, int channel,
                                 int address, int &awaiting, const std::function<bool()> &unchanged) {
    using ui::text;
    AcquisitionResult result;
    if (address <= 0 || address > 15 || awaiting || !session.idle() || !unchanged())
        return result;
    const auto cameraCommand = QByteArray(1, char(address)) + char(0xff) + char(address) +
                               QByteArray::fromHex("12080000") + char(address + 0x1a);
    // frmVideoPanel::changeAIWorkMode(7) turns AI off. 07 itself is not a wire mode.
    const QByteArray off(1, 0);
    const QList<Step> steps = {{0x0B16, QByteArray(228, 0), text("清除电子围栏"), off},
                               {0x0B33, QByteArray::fromHex("0dff00"), text("清空全部屏蔽区"), off},
                               {0x0D0C, cameraCommand, text("发送原版镜头采集指令"), {}},
                               {0x0B28, pack(0x0B27, {}, {0}), text("关闭 AI 叠加"), off},
                               {0x0B0A, pack(0x0B09, {}, {0, 0, 0, 0, 0}), text("关闭 AI 模式"), off},
                               {0x0B17, {}, text("核对电子围栏"), QByteArray(229, 0)},
                               {0x0B27, {}, text("核对 AI 叠加"), QByteArray(2, 0)},
                               {0x0B09, {}, text("核对 AI 模式"), QByteArray(2, 0)}};
    CaptureDialog dialog(parent);
    dialog.setObjectName("captureSetupDialog");
    dialog.setWindowTitle(text("采集前核对设备"));
    dialog.setMinimumWidth(468);
    auto *body = new QVBoxLayout(&dialog);
    body->setContentsMargins(18, 14, 18, 14);
    auto *target = new QLabel(text("设备 %1　通道 %2　镜头地址 %3").arg(host).arg(channel).arg(address));
    target->setTextFormat(Qt::PlainText);
    body->addWidget(target);
    auto *warning = new QLabel(text("此操作会删除设备上的电子围栏和全部屏蔽区，向镜头发送采集指令，并关闭 AI "
                                    "叠加和 AI 模式。停止采集或中途失败都不会恢复原设置。"));
    warning->setWordWrap(true);
    warning->setStyleSheet("color:#ffcf91;padding:8px;background:#4e402f");
    body->addWidget(warning);
    auto *info = new QLabel(text("请先保存原设置。屏蔽区和镜头指令只能核对应答。"));
    info->setObjectName("captureSetupStatus");
    info->setTextFormat(Qt::PlainText);
    info->setWordWrap(true);
    body->addWidget(info);
    auto *progress = new QProgressBar;
    progress->setRange(0, steps.size());
    progress->setValue(0);
    body->addWidget(progress);
    auto *row = new QHBoxLayout;
    row->addStretch();
    auto *apply = new QPushButton(text("确认清除并设置"));
    apply->setObjectName("captureSetupApply");
    apply->setAutoDefault(false);
    auto *cancel = new QPushButton(text("取消"));
    cancel->setObjectName("captureSetupCancel");
    cancel->setDefault(true);
    row->addWidget(apply);
    row->addWidget(cancel);
    body->addLayout(row);
    int index = 0;
    bool stopping = false, ended = false;
    auto fail = [&](QString reason) {
        if (ended)
            return;
        ended = true;
        awaiting = 0;
        result.message = steps.at(index).title + " · " + reason + "\n" +
                         text(result.sent ? "采集未启动。部分设置可能已生效，请检查设备。"
                                          : "设备状态已变化，未下发采集设置。");
        dialog.stop = {};
        apply->setEnabled(false);
        cancel->setText(text("关闭"));
        info->setText(result.message);
    };
    auto advance = [&] {
        if (ended || awaiting)
            return;
        if (!unchanged() || !session.idle()) {
            fail(text("连接、权限、通道或视频已变化"));
            return;
        }
        const auto &step = steps.at(index);
        info->setText(text("正在执行 %1 / %2　%3").arg(index + 1).arg(steps.size()).arg(step.title));
        awaiting = step.code;
        result.sent = true;
        if (!session.request(step.code, step.data))
            fail(text("未能提交请求"));
    };
    QObject::connect(cancel, &QPushButton::clicked, &dialog, [&] { dialog.reject(); });
    QObject::connect(apply, &QPushButton::clicked, &dialog, [&] {
        if (ended || result.sent)
            return;
        apply->setEnabled(false);
        cancel->setText(text("停止后续操作"));
        dialog.stop = [&] {
            stopping = true;
            info->setText(text("正在等待当前应答，不再发送后续指令。"));
        };
        advance();
    });
    QObject::connect(&session, &Session::ended, &dialog, [&] { fail(text("设备已断开")); });
    QObject::connect(&session, &Session::response, &dialog,
                     [&](int code, const QByteArray &data, const QString &issue) {
                         if (ended || !awaiting || code != awaiting)
                             return;
                         awaiting = 0;
                         const auto &step = steps.at(index);
                         if (!issue.isEmpty())
                             return fail(issue);
                         if (!unchanged())
                             return fail(text("连接、权限、通道或视频已变化"));
                         if (step.data.isEmpty())
                             result.readings.insert(code, data);
                         if ((!step.expected.isEmpty() && data != step.expected) ||
                             (step.expected.isEmpty() && (data.isEmpty() || data.at(0) != 0)))
                             return fail(text("设备应答或读回值不符"));
                         if (code == 0x0B33)
                             result.ignoreCleared = true;
                         if (stopping)
                             return fail(text("已停止后续操作"));
                         progress->setValue(++index);
                         if (index == steps.size()) {
                             ended = true;
                             result.ready = true;
                             result.message = text("设备已应答，围栏、AI 叠加和模式读回一致。");
                             dialog.accept();
                         } else
                             advance();
                     });
    const bool accepted = dialog.exec() == QDialog::Accepted;
    result.ready = result.ready && accepted && !awaiting && unchanged();
    awaiting = 0;
    return result;
}
} // namespace CameraWire
