#include "AccountDialog.h"
#include "DeviceWire.h"
#include "desk/Language.h"
#include <QtWidgets>

QByteArray confirmDevicePassword(QWidget *parent, const QString &ip, int port, const QString &account,
                                 const std::function<bool()> &valid,
                                 const std::function<bool(const QString &)> &verifyCurrent) {
    if (!valid() || account.isEmpty() || account.size() > 255)
        return {};
    QDialog box(parent);
    box.setWindowTitle("修改设备密码");
    box.setObjectName("devicePasswordChange");
    auto *form = new QFormLayout(&box);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto label = [](const QString &s) {
        auto *view = new QLabel(s);
        view->setTextFormat(Qt::PlainText);
        view->setWordWrap(true);
        return view;
    };
    form->addRow("设备", label(ip + ":" + QString::number(port)));
    auto *accountLabel = label(account);
    accountLabel->setProperty("rawDisplayText", true);
    form->addRow("当前设备账号", accountLabel);
    auto input = [&](const QString &name, const QString &title, int limit) {
        auto *edit = new QLineEdit;
        edit->setMinimumWidth(228);
        edit->setEchoMode(QLineEdit::Password);
        edit->setObjectName(name);
        edit->setMaxLength(limit);
        edit->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhNoPredictiveText | Qt::ImhSensitiveData);
        form->addRow(title, edit);
        return edit;
    };
    auto *current = input("deviceOldPassword", "原密码", 4096);
    // Keep one extra character to detect overlong input instead of silently truncating it.
    auto *next = input("deviceNewPassword", "新密码", 256);
    auto *again = input("deviceRepeatPassword", "确认新密码", 256);
    auto *notice = label("设备协议会明文发送新密码。请只在可信的隔离网络中操作。提交后将断开连接，停止该地址"
                         "的预览和自动接入。新密码不会保存在本机。");
    notice->setMaximumWidth(394);
    form->addRow(notice);
    auto *problem = label({});
    problem->setMaximumWidth(394);
    problem->setObjectName("devicePasswordIssue");
    form->addRow(problem);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    ok->setObjectName("devicePasswordApply");
    ok->setText("继续…");
    auto *cancel = buttons->button(QDialogButtonBox::Cancel);
    cancel->setObjectName("devicePasswordCancel");
    cancel->setText("取消");
    form->addRow(buttons);
    // Register the default only once the button box belongs to the dialog.
    ok->setAutoDefault(false);
    cancel->setDefault(true);
    QByteArray result;
    QObject::connect(buttons, &QDialogButtonBox::rejected, &box, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &box, [&] {
        if (!valid())
            return box.reject();
        if (!verifyCurrent(current->text())) {
            current->clear();
            current->setFocus();
            return problem->setText(ui::text("原密码与当前登录不一致。"));
        }
        const QString fresh = next->text();
        if (fresh.isEmpty() || fresh.size() > 255 || fresh != fresh.trimmed() ||
            fresh.contains(QRegularExpression("[\\x00-\\x1f\\x7f-\\x9f]")) ||
            QString::fromLatin1(fresh.toLatin1()) != fresh)
            return problem->setText(ui::text("请输入 1 至 255 个可打印的 Latin-1 字符，首尾不能留空。"));
        if (fresh != again->text())
            return problem->setText(ui::text("两次输入的新密码不一致。"));
        if (fresh == current->text())
            return problem->setText(ui::text("新密码不能与原密码相同。"));
        problem->clear();
        QMessageBox question(QMessageBox::Warning, "修改设备密码", {}, QMessageBox::Yes | QMessageBox::No,
                             &box);
        question.setTextFormat(Qt::PlainText);
        question.setObjectName("devicePasswordConsent");
        question.setDefaultButton(QMessageBox::No);
        question.setText(
            ui::text("确认修改 %1:%2 上账号 %3 的密码？").arg(ip, QString::number(port), account));
        question.setInformativeText("新密码将明文发送一次。即使未收到应答，设备也可能已更改密码。需要重新登录"
                                    "，将取消匹配的自动接入，并尝试删除对应的系统凭据。");
        if (question.exec() != QMessageBox::Yes)
            return;
        if (!valid() || !verifyCurrent(current->text()) || next->text() != fresh || again->text() != fresh)
            return box.reject();
        // Reuse the authenticated login encoder's spelling of both legacy digest fields.
        const auto oldLogin = CameraWire::loginPayload(ip, account, current->text());
        const auto newLogin = CameraWire::loginPayload(ip, account, fresh);
        if (oldLogin.isEmpty() || newLogin.isEmpty())
            return box.reject();
        result = QByteArray(1, char(account.size())) + account.toLatin1() + oldLogin.right(32) +
                 newLogin.right(32) + char(fresh.size()) + fresh.toLatin1();
        box.accept();
    });
    current->setFocus();
    const bool accepted = box.exec() == QDialog::Accepted;
    for (auto *field : {current, next, again})
        field->clear();
    return accepted && valid() ? result : QByteArray{};
}
