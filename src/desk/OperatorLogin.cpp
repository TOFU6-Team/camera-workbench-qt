#include "Operators.h"
#include "Language.h"

namespace {
QString loginKey(const Store &store) {
    const auto db = QFileInfo(store.accounts().databaseName()).absoluteFilePath().toUtf8();
    return "operator-" +
           QString::fromLatin1(QCryptographicHash::hash(db, QCryptographicHash::Sha256).toHex());
}
} // namespace

void Operators::invalidateLogin(Store &store) {
    const auto key = loginKey(store);
    QSettings cfg;
    QString name, secret;
    if (cfg.value(key + "/remember").toBool()) {
        cfg.remove(key + "/remember");
        cfg.remove(key + "/automatic");
        if (!vault::access(vault::Action::Remove, key, name, secret))
            store.log("系统", "本机自动登录已关闭。请在系统凭据库检查旧登录项。");
    }
}

bool Operators::login(Store &store, KeyStore credentials) {
    QSqlQuery users(store.accounts());
    if (!users.exec("SELECT name,active FROM local_operator ORDER BY id"))
        return false;
    QStringList choices;
    bool any = false;
    while (users.next()) {
        any = true;
        if (users.value(1).toBool())
            choices.append(users.value(0).toString());
    }
    users.finish();
    if (!any)
        return true;
    if (choices.isEmpty())
        return false;
    if (!credentials && vault::supported())
        credentials = vault::access;
    const auto key = loginKey(store);
    QSettings cfg;
    cfg.beginGroup(key);
    const auto last = cfg.value("last").toString();
    const bool canRemember = bool(credentials);
    const bool saved = cfg.value("remember").toBool();
    const bool automatic = cfg.value("automatic").toBool();
    const bool manual = QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
    QString savedName, savedSecret;
    const bool loaded = saved && canRemember && !manual && choices.contains(last) &&
                        credentials(vault::Action::Read, key, savedName, savedSecret) && savedName == last &&
                        !savedSecret.isEmpty();
    auto finish = [&](bool autoLogin) {
        store.verifyOnExit = !autoLogin;
        store.log("用户操作", autoLogin ? "本机自动登录" : "本机登录");
    };
    if (loaded && automatic && authenticate(store, last, savedSecret)) {
        finish(true);
        return true;
    }
    if (saved && !manual && (!loaded || automatic)) {
        cfg.remove("automatic");
        savedSecret.clear();
    }
    QDialog box;
    box.setWindowTitle("TOFU6指挥系统 · 本机登录");
    box.setObjectName("operatorLogin");
    box.setMinimumWidth(406);
    auto *f = new QFormLayout(&box);
    auto *who = new QComboBox;
    who->setObjectName("operatorList");
    who->setEditable(true);
    who->setInsertPolicy(QComboBox::NoInsert);
    who->addItems(choices);
    if (choices.contains(last))
        who->setCurrentText(last);
    auto *account = who->lineEdit();
    account->setObjectName("loginName");
    auto *secret = new QLineEdit;
    secret->setEchoMode(QLineEdit::Password);
    secret->setObjectName("loginPassword");
    f->addRow("操作员", who);
    f->addRow("本机密码", secret);
    auto *remember = new QCheckBox("记住密码");
    auto *autoLogin = new QCheckBox("自动登录");
    remember->setObjectName("operatorRemember");
    autoLogin->setObjectName("operatorAutoLogin");
    auto *options = new QHBoxLayout;
    options->addWidget(remember);
    options->addWidget(autoLogin);
    f->addRow(options);
    auto *info = new QLabel;
    info->setObjectName("loginStatus");
    info->setWordWrap(true);
    info->setMinimumHeight(40);
    info->setTextFormat(Qt::PlainText);
    f->addRow(info);
    auto *go = new QPushButton("登录");
    auto *back = new QPushButton("取消");
    go->setObjectName("operatorEnter");
    back->setObjectName("operatorCancel");
    go->setDefault(true);
    back->setAutoDefault(false);
    auto *bar = new QHBoxLayout;
    bar->addWidget(back);
    bar->addWidget(go);
    f->addRow(bar);
    auto selected = [&] {
        const bool same = account->text() == last && !savedSecret.isEmpty();
        secret->clear();
        secret->setPlaceholderText(ui::text(same ? "已记住，直接登录或输入新密码" : "请输入本机密码"));
        remember->setEnabled(canRemember);
        remember->setChecked(same);
        autoLogin->setEnabled(same);
        autoLogin->setChecked(false);
        info->setText(ui::text(canRemember ? "登录后可使用已授权的功能。按住 Shift 启动可跳过自动登录。"
                                           : "系统凭据库不可用，本次请手动登录。"));
    };
    connect(account, &QLineEdit::textChanged, &box, selected);
    connect(remember, &QCheckBox::toggled, &box, [&](bool on) {
        autoLogin->setEnabled(on);
        if (!on)
            autoLogin->setChecked(false);
    });
    connect(autoLogin, &QCheckBox::toggled, &box, [&](bool on) {
        if (on)
            info->setText(ui::text("此系统账号下次可直接进入指挥系统。仅在个人电脑上启用。"));
        else if (canRemember)
            info->setText(ui::text("按住 Shift 启动可跳过自动登录。"));
    });
    connect(back, &QPushButton::clicked, &box, &QDialog::reject);
    connect(go, &QPushButton::clicked, &box, [&] {
        const QString name = account->text().trimmed();
        QString pass = secret->text();
        if (pass.isEmpty() && name == last)
            pass = savedSecret;
        if (!authenticate(store, name, pass)) {
            info->setText(ui::text("账号或密码不正确，或账号尚未启用。"));
            savedSecret.clear();
            secret->clear();
            secret->setPlaceholderText(ui::text("请重新输入本机密码"));
            secret->setFocus();
            go->setEnabled(false);
            QTimer::singleShot(1000, go, [go] { go->setEnabled(true); });
            return;
        }
        QString actual = store.operatorName;
        bool stored = false;
        cfg.remove("automatic");
        cfg.remove("remember");
        cfg.setValue("last", actual);
        if (remember->isChecked() && canRemember) {
            stored = credentials(vault::Action::Store, key, actual, pass);
            if (!stored)
                QMessageBox::warning(&box, "本机登录",
                                     "无法保存到系统凭据库。已关闭自动登录，本次仍可进入。");
        }
        if (!stored && saved && canRemember &&
            !credentials(vault::Action::Remove, key, savedName, savedSecret))
            QMessageBox::warning(&box, "本机登录", "已关闭自动登录。旧登录项未清除，请在系统凭据库核实。");
        cfg.setValue("remember", stored);
        cfg.setValue("automatic", stored && autoLogin->isChecked());
        cfg.sync();
        finish(false);
        box.accept();
    });
    selected();
    if (saved && !manual && savedSecret.isEmpty())
        info->setText(ui::text("未能使用已保存的登录信息，请重新输入密码。"));
    secret->setFocus();
    return box.exec() == QDialog::Accepted;
}

bool Operators::confirmExit(Store &store, QWidget *parent) {
    if (store.operatorName.isEmpty())
        return true;
    QDialog box(parent);
    box.setWindowTitle("退出指挥系统");
    box.setObjectName("operatorLogout");
    auto *layout = new QFormLayout(&box);
    auto *password = new QLineEdit;
    password->setObjectName("logoutPassword");
    password->setEchoMode(QLineEdit::Password);
    auto *feedback = new QLabel("验证后将停止当前连接及录像。");
    layout->addRow("操作员", new QLabel(store.operatorName));
    layout->addRow("本机密码", password);
    layout->addRow(feedback);
    auto *back = new QPushButton("取消"), *exit = new QPushButton("退出");
    back->setObjectName("exitCancel");
    exit->setObjectName("exitConfirm");
    exit->setDefault(true);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(back);
    buttons->addWidget(exit);
    layout->addRow(buttons);
    connect(back, &QPushButton::clicked, &box, &QDialog::reject);
    connect(exit, &QPushButton::clicked, &box, [&] {
        if (password->text().isEmpty()) {
            feedback->setText("请输入当前操作员的本机密码。");
            password->setFocus();
            return;
        }
        if (authenticate(store, store.operatorName, password->text())) {
            store.setProperty("exitErrors", 0);
            store.log("用户操作", "操作员确认退出");
            return box.accept();
        }
        const int failures = store.property("exitErrors").toInt() + 1;
        store.setProperty("exitErrors", failures % 3);
        feedback->setText("本机密码不正确，请重新输入。");
        password->clear();
        password->setFocus();
        exit->setEnabled(false);
        if (failures >= 3) {
            feedback->setText("连续三次验证失败，将关闭退出窗口。指挥系统继续运行。");
            store.log("用户操作", "退出验证连续三次失败");
            password->setEnabled(false);
            QTimer::singleShot(5000, &box, &QDialog::reject);
        } else
            QTimer::singleShot(3000, exit, [exit] { exit->setEnabled(true); });
    });
    return box.exec() == QDialog::Accepted;
}
