#include "ScanPreference.h"
#include "Language.h"
#include "Operators.h"

namespace desk {
namespace {
const auto setting = QStringLiteral("desktop/panoramaStitching");
bool enabled() {
    return QSettings().value(setting, true).toBool();
}

qint64 administrator(const Store &store) {
    if (store.permissions != 127 || store.operatorName.trimmed().isEmpty())
        return 0;
    QSqlQuery q(store.accounts());
    q.prepare("SELECT id FROM local_operator WHERE name=? AND active=1 AND rights=127");
    q.addBindValue(store.operatorName);
    return q.exec() && q.next() ? q.value(0).toLongLong() : 0;
}

class ScanPreference final : public QCheckBox {
    Store &store;
    QPointer<ScanEntry> entry;
    bool confirming = false;

    void refresh() {
        setChecked(enabled());
        setEnabled(entry && administrator(store));
        setToolTip(ui::text(isEnabled() ? "仅修改本机全景扫描入口，不改变设备设置。"
                                        : "需由已登录的本机管理员修改。"));
        if (entry)
            entry->refresh();
    }
    void showEvent(QShowEvent *event) override {
        refresh();
        QCheckBox::showEvent(event);
    }

    // Do not publish a transient checkbox change while the decision is pending.
    void nextCheckState() override {
        const auto id = administrator(store);
        if (confirming || !id || !entry || enabled() != isChecked())
            return refresh();
        const QScopedValueRollback<bool> guard(confirming, true);
        const bool requested = !isChecked();
        const auto user = store.operatorName;
        QDialog dialog(this);
        dialog.setObjectName("DialogScanPw");
        dialog.setWindowTitle("全景拼接（本机）");
        QFormLayout form(&dialog);
        auto *notice = new QLabel(requested ? "开启本机全景扫描入口？不会启动扫描。"
                                            : "关闭本机全景扫描入口？仍可停止当前任务。");
        notice->setWordWrap(true);
        form.addRow(notice);
        auto *name = new QLabel(user);
        name->setTextFormat(Qt::PlainText);
        form.addRow("本机管理员", name);
        QLineEdit secret;
        secret.setObjectName("scanAdminPassword");
        secret.setEchoMode(QLineEdit::Password);
        secret.setMaxLength(128);
        form.addRow("本机密码", &secret);
        QLabel status;
        status.setObjectName("scanAuthStatus");
        status.setWordWrap(true);
        form.addRow(&status);
        QDialogButtonBox actions(QDialogButtonBox::Cancel);
        auto *cancel = actions.button(QDialogButtonBox::Cancel);
        cancel->setObjectName("pushButton_2");
        cancel->setText("取消");
        auto *commit = actions.addButton(requested ? "确认开启" : "确认关闭", QDialogButtonBox::AcceptRole);
        commit->setObjectName("pushButton");
        commit->setEnabled(false);
        form.addRow(&actions);
        commit->setAutoDefault(false);
        cancel->setDefault(true);
        connect(&secret, &QLineEdit::textChanged, &dialog,
                [commit](const QString &s) { commit->setEnabled(!s.isEmpty()); });
        connect(&actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(&actions, &QDialogButtonBox::accepted, &dialog, [&] {
            if (!entry || store.operatorName != user || administrator(store) != id || enabled() == requested)
                return dialog.reject();
            // authenticate() normally establishes a login. This prompt must never switch accounts.
            const QScopedValueRollback<QString> keepName(store.operatorName);
            const QScopedValueRollback<int> keepRights(store.permissions);
            const bool valid =
                !secret.text().isEmpty() && Operators::authenticate(store, user, secret.text());
            secret.clear();
            if (!valid) {
                status.setText(ui::text("本机密码不正确，设置未修改。"));
                secret.setFocus();
                return;
            }
            if (store.operatorName != user || administrator(store) != id)
                return dialog.reject();
            QSettings settings;
            const auto old = settings.value(setting);
            settings.setValue(setting, requested);
            settings.sync();
            if (settings.status() != QSettings::NoError) {
                if (old.isValid())
                    settings.setValue(setting, old);
                else
                    settings.remove(setting);
                status.setText(ui::text("配置写入失败"));
                return;
            }
            store.log("系统", requested ? "开启本机全景拼接" : "关闭本机全景拼接");
            dialog.accept();
        });
        dialog.setMinimumWidth(330);
        dialog.exec();
        refresh();
    }

  public:
    ScanPreference(Store &s, ScanEntry *gate) : QCheckBox("全景拼接（本机）"), store(s), entry(gate) {
        setObjectName("ck2");
        refresh();
    }
};
} // namespace

ScanEntry::ScanEntry(QPushButton *button) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(button);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    refresh();
}

void ScanEntry::refresh() {
    const bool value = enabled();
    if (available == value)
        return;
    available = value;
    setEnabled(available);
    setToolTip(available ? QString() : ui::text("本机全景拼接已关闭，请联系本机管理员。"));
    emit availabilityChanged();
}

QCheckBox *scanPreference(Store &store, QWidget *controls) {
    return new ScanPreference(store, controls->findChild<ScanEntry *>());
}
} // namespace desk
