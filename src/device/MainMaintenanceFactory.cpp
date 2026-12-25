#include "MainMaintenance.h"
#include "DeviceWire.h"
#include "desk/Language.h"
#include <QtWidgets>

using ui::text;

bool MainMaintenance::factoryCurrent() const {
    const auto now = session();
    if (!now.admin || !isVisible() || active.generation != now.generation)
        return false;
    return operation == FactoryTrial || (operation == Factory && active.ip == now.ip &&
                                         active.version == now.version && item->currentData().toInt() == -1);
}

bool MainMaintenance::expectedFactoryRequest(int code, const QByteArray &data) const {
    return operation == Factory && factoryCurrent() && !run.stop && code && run.waitingFor == code &&
           data == run.payload;
}

void MainMaintenance::startFactory(bool simulate) {
    const auto current = session();
    if (operation != None || !isVisible() || !current.admin || (!simulate && !matches(current)))
        return;
    active = current;
    operation = simulate ? FactoryTrial : Factory;
    run = {};
    ++runId;
    progress->setValue(0);
    refresh();
    advanceFactory();
}

void MainMaintenance::advanceFactory() {
    if (!factoryCurrent() || run.stop)
        return endFactory(text("已停止。"));
    const auto ticket = runId;
    const bool preflight = run.steps.isEmpty();
    if (preflight && run.index == factory::queries().size())
        return reviewFactory();
    if (!preflight && run.index == run.steps.size()) {
        if (operation == Factory && defaultsApplied)
            defaultsApplied();
        progress->setValue(100);
        return endFactory(text("整组操作完成。"));
    }
    int code;
    QByteArray data;
    const auto prefix = operation == FactoryTrial ? text("本机演练 · ") : active.ip + " · ";
    if (preflight) {
        code = factory::queries().at(run.index);
        data = factory::readBody(code);
        status->setText(prefix + text("读取原值 %1/%2").arg(run.index + 1).arg(factory::queries().size()));
    } else {
        const auto &step = run.steps.at(run.index);
        code = run.reading ? step.read : step.write;
        data = run.reading ? factory::readBody(code) : step.data;
        status->setText(prefix + text("第 %1/%2 项 · %3 · %4")
                                     .arg(run.index + 1)
                                     .arg(run.steps.size())
                                     .arg(step.label, run.reading ? text("核对读回") : text("等待应答")));
        progress->setValue(100 * run.index / run.steps.size());
    }
    run.waitingFor = code;
    run.payload = data;
    if (!preflight && !run.reading)
        ++run.sent;
    if (operation == FactoryTrial) {
        // The rehearsal never reaches the socket, even with a camera already connected.
        const auto result = preflight     ? factory::example().value(code)
                            : run.reading ? factory::expected(run.steps.at(run.index))
                                          : QByteArray(1, 0);
        QTimer::singleShot(35, this, [this, ticket, code, result] {
            if (ticket == runId && operation == FactoryTrial)
                factoryReply(code, result, {});
        });
    } else if (!request(code, data) && runId == ticket) {
        if (!preflight && !run.reading)
            --run.sent;
        endFactory(text("当前请求没有发出。"));
    }
}

void MainMaintenance::reviewFactory() {
    run.steps = factory::plan(run.snapshot);
    if (run.steps.isEmpty())
        return endFactory(text("设备原值不完整，未写入。"));
    const bool simulate = operation == FactoryTrial;
    const auto ticket = runId;
    const auto title = simulate ? text("整组演练 · 不连接设备") : text("确认整组恢复");
    QStringList lines;
    int index = 0;
    for (const auto &step : std::as_const(run.steps)) {
        const auto before = step.read
                                ? QString::fromLatin1(run.snapshot.value(step.read).toHex(' ')).toUpper()
                                : text("仅核对应答");
        lines << QString("%1. %2 · %3\n%4 → %5")
                     .arg(++index)
                     .arg(step.label, CameraWire::hex(step.write, 4), before,
                          QString::fromLatin1(step.data.toHex(' ')).toUpper());
    }
    const auto oldIds = quint8(run.snapshot.value(0x0D08)[5]);
    QString message =
        (simulate ? text("仅使用模拟读数。") : active.ip) + "\n" +
        text("云台和镜头编号从 %1、%2 改为 1、1。保持串口前三项，恢复云台 PID、跟踪参数和丢失跟随。")
            .arg(oldIds & 15)
            .arg(oldIds >> 4) +
        "\n" + text("切换跟随模式、大图可见光、白热、1×、自动聚焦及算法 3，关闭两路叠加。") + "\n" +
        text("7 项读回，5 项仅核对应答。可展开详情查看原值和写入内容。");
    if (!simulate)
        message +=
            "\n\n" +
            text("操作可能改变姿态和设备寻址。请确认机型、现场停机条件和备份。中断不会撤销已写入的项。");
    QMessageBox prompt(simulate ? QMessageBox::Information : QMessageBox::Warning, title, message,
                       QMessageBox::Yes | QMessageBox::Cancel, this);
    prompt.setObjectName("factoryDefaultsReview");
    prompt.setTextFormat(Qt::PlainText);
    prompt.setDetailedText(lines.join("\n\n"));
    prompt.button(QMessageBox::Yes)->setText(simulate ? text("开始演练") : text("确认整组恢复"));
    prompt.button(QMessageBox::Cancel)->setText(text("取消"));
    for (auto *button : prompt.buttons()) {
        if (prompt.buttonRole(button) != QMessageBox::ActionRole)
            continue;
        button->setObjectName("factoryDetails");
        button->setText(text("展开详情"));
        // Qt 6.2 updates the built-in details caption after the synchronous click handlers.
        connect(
            button, &QAbstractButton::clicked, button,
            [button, expanded = false]() mutable {
                expanded = !expanded;
                button->setText(expanded ? text("收起详情") : text("展开详情"));
            },
            Qt::QueuedConnection);
    }
    prompt.setDefaultButton(QMessageBox::Cancel);
    const int result = prompt.exec();
    if (ticket != runId)
        return;
    if (result != QMessageBox::Yes || !factoryCurrent() || run.stop)
        return endFactory(text("未写入任何参数。"));
    run.index = 0;
    QTimer::singleShot(50, Qt::PreciseTimer, this, [this, ticket] {
        if (ticket == runId)
            advanceFactory();
    });
}

void MainMaintenance::factoryReply(int code, const QByteArray &data, const QString &error) {
    if (code != run.waitingFor || !code)
        return;
    run.waitingFor = 0;
    const bool preflight = run.steps.isEmpty();
    const auto label = preflight ? CameraWire::hex(code, 4) : run.steps.at(run.index).label;
    if (!error.isEmpty())
        return endFactory(label + " · " + text(error));
    int delay = 0;
    if (preflight) {
        if (!factory::validValue(code, data))
            return endFactory(label + " · " + text("设备原值不完整，未写入。"));
        run.snapshot.insert(code, data);
        ++run.index;
    } else {
        const auto &step = run.steps.at(run.index);
        if (run.reading) {
            if (!factory::matches(step, data))
                return endFactory(label + " · " + text("读回与发送值不同。"));
            ++run.checked;
        } else {
            if (data != QByteArray(1, 0))
                return endFactory(label + " · " + text("设备未返回成功状态。"));
            ++run.acknowledged;
        }
        if (!run.reading && step.read)
            run.reading = true;
        else {
            delay = step.delayAfter;
            run.reading = false;
            ++run.index;
        }
    }
    const auto ticket = runId;
    // Never issue another write from a receive callback. Give cancellation and queued disconnects priority.
    QTimer::singleShot(delay, Qt::PreciseTimer, this, [this, ticket] {
        if (ticket == runId)
            advanceFactory();
    });
}

void MainMaintenance::endFactory(const QString &message) {
    if (operation != Factory && operation != FactoryTrial)
        return;
    ++runId;
    const auto prefix = operation == FactoryTrial ? text("本机演练 · ") : active.ip + " · ";
    const auto totals = text("已提交 %1 项，应答成功 %2 项，读回一致 %3 项。")
                            .arg(run.sent)
                            .arg(run.acknowledged)
                            .arg(run.checked);
    const bool done = !run.steps.isEmpty() && run.sent == run.steps.size() && run.index == run.steps.size() &&
                      run.checked == factory::queries().size();
    const auto warning =
        !done && run.sent && operation == Factory ? text("已提交的设置可能生效，请重新读取。") : QString();
    run = {};
    finish(prefix + message + " " + totals + warning);
}
