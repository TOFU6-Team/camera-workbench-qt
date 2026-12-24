#include "Operators.h"
#include "TableOutput.h"
#include <QPasswordDigestor>
namespace {
const QStringList labels = {"视频监控", "视频回放", "电子地图", "日志查询",
                            "系统配置", "用户管理", "日志删除"};
constexpr int owner = 127;
constexpr int rounds = 600000;
QByteArray saltBytes() {
    QByteArray salt;
    for (int i = 0; i < 4; ++i) {
        auto n = QRandomGenerator::system()->generate();
        salt.append(reinterpret_cast<const char *>(&n), sizeof(n));
    }
    return salt;
}
QByteArray verifier(const QString &password, const QByteArray &salt) {
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256, password.toUtf8(), salt, rounds,
                                              32);
}
QString listRights(int mask) {
    QStringList out;
    for (int i = 0; i < labels.size(); ++i)
        if (mask & (1 << i))
            out << labels[i];
    return out.join("、");
}
bool validName(QString v) {
    return QRegularExpression(R"(^[\p{L}\p{N}_.-]{1,40}$)").match(v).hasMatch();
}
} // namespace
bool Operators::allowed(int mask, int page) {
    const int bit = page == 0 ? 1 : page == 9 ? 2 : page == 6 ? 4 : page == 7 ? 8 : page == 13 ? 32 : 16;
    return (mask & bit) != 0;
}
int Operators::landing(int mask) {
    for (int page : {0, 9, 6, 7})
        if (allowed(mask, page))
            return page;
    return -1;
}
bool Operators::authenticate(Store &store, const QString &user, const QString &secret) {
    QSqlQuery q(store.db);
    q.prepare("SELECT name,salt,verifier,rights FROM local_operator WHERE name=? AND active=1");
    q.addBindValue(user.trimmed());
    if (!q.exec())
        return false;
    bool found = q.next();
    auto salt = found ? q.value(1).toByteArray() : saltBytes();
    auto check = verifier(secret, salt);
    if (!found || check.size() != 32 || check != q.value(2).toByteArray() || landing(q.value(3).toInt()) < 0)
        return false;
    store.operatorName = q.value(0).toString();
    store.permissions = q.value(3).toInt();
    return true;
}
bool Operators::login(Store &store) {
    QSqlQuery count(store.db);
    if (!count.exec("SELECT count(*) FROM local_operator") || !count.next())
        return false;
    if (!count.value(0).toInt())
        return true;
    count.finish();
    QDialog box;
    box.setWindowTitle("TOFU6指挥系统 · 本机登录");
    box.setObjectName("operatorLogin");
    box.setMinimumWidth(395);
    auto *f = new QFormLayout(&box);
    auto *account = new QLineEdit, *secret = new QLineEdit;
    secret->setEchoMode(QLineEdit::Password);
    account->setObjectName("loginName");
    secret->setObjectName("loginPassword");
    f->addRow("操作员", account);
    f->addRow("本机密码", secret);
    auto *info = new QLabel("使用本机用户管理中创建的账号。");
    f->addRow(info);
    auto *go = new QPushButton("登录");
    go->setObjectName("operatorEnter");
    go->setDefault(true);
    f->addRow(go);
    connect(go, &QPushButton::clicked, &box, [&] {
        if (authenticate(store, account->text(), secret->text())) {
            store.log("系统", "本机登录");
            box.accept();
            return;
        }
        info->setText("账号或密码不正确，或账号尚未启用。");
        secret->clear();
        secret->setFocus();
        go->setEnabled(false);
        QTimer::singleShot(1000, go, [go] { go->setEnabled(true); });
    });
    return box.exec() == QDialog::Accepted;
}
Operators::Operators(Store &store) : s(store) {
    auto *v = new QVBoxLayout(this);
    auto *row = new QHBoxLayout;
    v->addLayout(row);
    auto add = [=](QString title, QString key, auto fn) {
        auto *b = new QPushButton(title);
        row->addWidget(b);
        b->setObjectName("operator" + key);
        connect(b, &QPushButton::clicked, this, fn);
        return b;
    };
    add("添加", "Add", [this] {
        table->clearSelection();
        showRow(-1);
        name->setFocus();
    });
    add("保存", "Save", [this] { save(); })->setProperty("primary", true);
    remove = add("删除", "Delete", [this] { erase(false); });
    add("撤销", "Undo", [this] { showRow(table->selectedItems().isEmpty() ? -1 : table->currentRow()); });
    add("清空普通用户", "Clear", [this] { erase(true); });
    row->addStretch();
    add("导入", "Import", [this] { importList(); });
    add("导出", "Export", [this] { output(3); });
    add("打印", "Print", [this] { output(0); });
    add("Excel", "Excel", [this] { output(2); });
    table = new QTableWidget(0, 5);
    table->setObjectName("operators");
    table->setHorizontalHeaderLabels({"用户名称", "用户类型", "状态", "模块权限", "备注"});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    table->setAlternatingRowColors(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    v->addWidget(table, 1);
    connect(table, &QTableWidget::itemSelectionChanged, this,
            [this] { showRow(table->selectedItems().isEmpty() ? -1 : table->currentRow()); });
    auto *form = new QGridLayout;
    v->addLayout(form);
    auto field = [=](QString title, QString key, int r, int c) {
        auto *e = new QLineEdit;
        e->setObjectName("operator" + key);
        form->addWidget(new QLabel(title), r, c);
        form->addWidget(e, r, c + 1);
        return e;
    };
    name = field("用户名称", "Name", 0, 0);
    remarks = field("备注", "Note", 0, 2);
    remarks->setMaxLength(200);
    password = field("本机密码", "Password", 1, 0);
    repeat = field("确认密码", "Repeat", 1, 2);
    for (auto *e : {password, repeat}) {
        e->setEchoMode(QLineEdit::Password);
        e->setMaxLength(128);
        e->setPlaceholderText("至少 10 个字符，修改时留空可保留原密码");
    }
    auto *perms = new QHBoxLayout;
    v->addLayout(perms);
    admin = new QCheckBox("管理员");
    admin->setObjectName("operatorAdmin");
    perms->addWidget(admin);
    for (int i = 0; i < labels.size(); ++i) {
        auto *box = new QCheckBox(labels[i]);
        box->setObjectName("right" + QString::number(i));
        rights << box;
        perms->addWidget(box);
    }
    connect(admin, &QCheckBox::toggled, this, [this](bool on) {
        for (int i = 0; i < rights.size(); ++i) {
            rights[i]->setEnabled(!on && i != 5);
            if (on || i == 5)
                rights[i]->setChecked(on);
        }
    });
    status = new QLabel;
    status->setObjectName("operatorStatus");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    v->addWidget(status);
    auto *note = new QLabel("仅管理本机界面入口。首次保存管理员后，下次打开需要登录，请妥善保管密码。导入的普"
                            "通用户需设置密码后启用。");
    note->setWordWrap(true);
    v->addWidget(note);
    reload();
}
void Operators::reload() {
    QSignalBlocker g(table);
    table->setRowCount(0);
    QSqlQuery q("SELECT id,name,rights,note,active FROM local_operator ORDER BY id", s.db);
    while (q.next()) {
        int r = table->rowCount(), bits = q.value(2).toInt();
        table->insertRow(r);
        QStringList values{q.value(1).toString(), bits == owner ? "管理员" : "操作员",
                           q.value(4).toBool() ? "启用" : "待设密码", listRights(bits),
                           q.value(3).toString()};
        for (int c = 0; c < 5; ++c)
            table->setItem(r, c, new QTableWidgetItem(values[c]));
        table->item(r, 0)->setData(Qt::UserRole, q.value(0));
        table->item(r, 3)->setData(Qt::UserRole, bits);
        table->item(r, 3)->setToolTip(values[3]);
    }
    showRow(-1);
}
void Operators::showRow(int row) {
    id = row < 0 ? 0 : table->item(row, 0)->data(Qt::UserRole).toLongLong();
    password->clear();
    repeat->clear();
    name->setText(row < 0 ? "" : table->item(row, 0)->text());
    remarks->setText(row < 0 ? "" : table->item(row, 4)->text());
    const int mask =
        row < 0 ? (table->rowCount() ? 1 : owner) : table->item(row, 3)->data(Qt::UserRole).toInt();
    const bool self = id && s.operatorName == name->text();
    admin->setChecked(mask == owner);
    admin->setEnabled(table->rowCount() && !self);
    for (int i = 0; i < rights.size(); ++i) {
        rights[i]->setChecked(mask & (1 << i));
        rights[i]->setEnabled(!admin->isChecked() && i != 5);
    }
    name->setReadOnly(self);
    remove->setEnabled(id && !self);
    status->setText(table->rowCount() ? "模块权限在用户下次登录时生效。"
                                      : "当前沿用系统账号。首次创建的本机用户必须为管理员。");
}
void Operators::save() {
    int mask = 0;
    for (int i = 0; i < rights.size(); ++i)
        if (rights[i]->isChecked())
            mask |= 1 << i;
    if (admin->isChecked())
        mask = owner;
    const auto user = name->text().trimmed(), pass = password->text();
    if (!validName(user) || landing(mask) < 0) {
        status->setText("名称限 1 至 40 个文字、数字或 ._- ，至少选择一个主页面。");
        return;
    }
    QSqlQuery q(s.db);
    bool fresh = !id;
    if (id) {
        q.prepare("SELECT active,rights FROM local_operator WHERE id=?");
        q.addBindValue(id);
        if (!q.exec() || !q.next()) {
            status->setText("请刷新用户表。");
            return;
        }
        fresh = !q.value(0).toBool();
        if (q.value(1).toInt() == owner && mask != owner) {
            status->setText("请用另一位管理员登录，再删除不需要的管理员。");
            return;
        }
        q.finish();
    }
    if ((fresh || !pass.isEmpty() || !repeat->text().isEmpty()) &&
        (pass.size() < 10 || pass != repeat->text())) {
        status->setText("请填写两次一致的本机密码，至少 10 个字符。");
        return;
    }
    if (!table->rowCount() && mask != owner)
        return;
    bool change = !pass.isEmpty();
    q.prepare(
        id ? "UPDATE local_operator SET name=?,rights=?,note=?" +
                 QString(change ? ",salt=?,verifier=?,active=1" : "") + " WHERE id=?"
           : QString(
                 "INSERT INTO local_operator(name,rights,note,salt,verifier,active) VALUES(?,?,?,?,?,1)"));
    q.addBindValue(user);
    q.addBindValue(mask);
    q.addBindValue(remarks->text());
    if (change) {
        auto salt = saltBytes();
        auto value = verifier(pass, salt);
        if (value.size() != 32) {
            status->setText("无法保存本机密码。");
            return;
        }
        q.addBindValue(salt);
        q.addBindValue(value);
    }
    if (id)
        q.addBindValue(id);
    if (!q.exec() || q.numRowsAffected() != 1) {
        status->setText("保存失败，请检查用户名称是否重复。");
        return;
    }
    if (!table->rowCount())
        s.operatorName = user;
    s.log("系统", "保存本机用户 " + user);
    reload();
    status->setText("已保存 " + user);
}
void Operators::erase(bool all) {
    if (!all && !id)
        return;
    if (QMessageBox::question(this, "本机用户",
                              all ? "删除全部普通操作员？管理员保留。" : "确认删除选中的本机用户？",
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    QSqlQuery q(s.db);
    q.prepare(all ? "DELETE FROM local_operator WHERE rights<>127"
                  : "DELETE FROM local_operator WHERE id=? AND name<>? AND (rights<>127 OR (SELECT count(*) "
                    "FROM local_operator WHERE rights=127 AND active=1)>1)");
    if (!all) {
        q.addBindValue(id);
        q.addBindValue(s.operatorName);
    }
    if (!q.exec() || !q.numRowsAffected()) {
        status->setText("没有可删除的条目。当前和最后一位管理员必须保留。");
        return;
    }
    s.log("系统", QString("移除本机用户 %1 项").arg(q.numRowsAffected()));
    reload();
}
void Operators::output(int mode) {
    tableoutput::Rows rows;
    QJsonArray entries;
    for (int i = 0; i < table->rowCount(); ++i) {
        auto val = [this, i](int col) { return table->item(i, col)->text(); };
        rows.append({QString::number(i + 1), val(0), val(1), val(2), val(3) + "  " + val(4)});
        entries << QJsonObject{
            {"name", val(0)}, {"rights", table->item(i, 3)->data(Qt::UserRole).toInt()}, {"note", val(4)}};
    }
    if (mode == 3) {
        auto path =
            QFileDialog::getSaveFileName(this, "导出用户清单，不含凭据", "users.json", "JSON (*.json)");
        if (path.isEmpty())
            return;
        auto bytes = QJsonDocument(entries).toJson();
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit())
            status->setText("用户清单导出失败。");
        else
            status->setText("已导出不含密码的清单。");
    } else if (!tableoutput::write(this, s.db,
                                   {"本机用户", {"序号", "用户名", "类型", "状态", "模块权限及备注"}}, rows,
                                   mode))
        status->setText("输出失败。");
}
void Operators::importList() {
    if (!table->rowCount()) {
        status->setText("请先保存本机管理员。");
        return;
    }
    QFile input(QFileDialog::getOpenFileName(this, "导入普通用户清单", {}, "JSON (*.json)"));
    if (input.fileName().isEmpty())
        return;
    if (!input.open(QIODevice::ReadOnly) || input.size() > 1024 * 1024) {
        status->setText("无法读取用户清单。");
        return;
    }
    const auto array = QJsonDocument::fromJson(input.readAll()).array();
    if (array.isEmpty() || array.size() > 500 || !s.db.transaction()) {
        status->setText("需提供 1 至 500 条用户记录。");
        return;
    }
    int added = 0;
    for (auto v : array) {
        auto o = v.toObject();
        int mask = o["rights"].toInt(-1);
        if (mask == owner)
            continue;
        QSqlQuery q(s.db);
        q.prepare("INSERT INTO local_operator(name,rights,note,active) VALUES(?,?,?,0)");
        q.addBindValue(o["name"].toString());
        q.addBindValue(mask);
        q.addBindValue(o["note"].toString().left(200));
        if (mask < 0 || mask > 127 || (mask & 32) || landing(mask) < 0 || !validName(o["name"].toString()) ||
            !q.exec()) {
            s.db.rollback();
            status->setText("格式、权限或重复用户名有误，已取消整批导入。");
            return;
        }
        ++added;
    }
    if (!s.db.commit()) {
        s.db.rollback();
        status->setText("导入失败。");
        return;
    }
    reload();
    status->setText(QString("导入 %1 个待设密码账号，已跳过管理员。").arg(added));
}
