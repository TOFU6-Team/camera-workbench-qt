#include "Workbench.h"
#include "Language.h"

namespace {
// Use a different connection for the test even when checking the running database.
// Never create a missing database as a side effect of testing its name.
QString checkFile(const QString &path) {
    const QFileInfo file(path);
    if (!file.isAbsolute() || !file.isFile() || file.isSymLink() || !file.size())
        return ui::text("请选择现有的非空 SQLite 文件。");
    const auto id = QUuid::createUuid().toString();
    QString result;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", id);
        db.setDatabaseName(path);
        db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=1500");
        if (!db.open())
            result = db.lastError().text();
        else {
            QSqlQuery query(db);
            if (!query.exec("SELECT COUNT(*) FROM sqlite_master WHERE type='table'") || !query.next())
                result = query.lastError().text();
            else
                result = ui::text("连接成功，读到 %1 张表。").arg(query.value(0).toInt());
        }
    }
    QSqlDatabase::removeDatabase(id);
    return result;
}

QString createFile(const QString &path, Store &store, bool backup) {
    const QFileInfo target(path);
    if (!target.isAbsolute() || !target.dir().exists() || target.exists() || target.isSymLink())
        return ui::text("请输入不存在的绝对路径，已有文件不会被覆盖。");
    for (const auto &suffix : {"-wal", "-shm", "-journal"})
        if (QFileInfo::exists(path + suffix))
            return ui::text("发现同名数据库附属文件，请改用新名称。");
    // A private same-directory file keeps incomplete writes out of the chosen destination.
    QTemporaryDir staging(target.dir().filePath(".tofu-db-XXXXXX"));
    if (!staging.isValid())
        return staging.errorString();
    QFile tmp(staging.filePath("new.sqlite"));
    if (backup) {
        QSqlQuery q(store.db);
        q.prepare("VACUUM INTO ?");
        q.addBindValue(tmp.fileName());
        if (!q.exec())
            return q.lastError().text();
    } else {
        const auto id = QUuid::createUuid().toString();
        QString error;
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", id);
            db.setDatabaseName(tmp.fileName());
            error = db.open() ? Store::initializeSchema(db) : db.lastError().text();
        }
        QSqlDatabase::removeDatabase(id);
        if (!error.isEmpty())
            return error;
    }
    if (!tmp.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
        return tmp.errorString();
    if (!tmp.rename(path))
        return tmp.errorString();
    return {};
}
} // namespace

void Workbench::databaseSettings() {
    if (store.permissions != 127)
        return;
    QDialog dialog(this);
    dialog.setObjectName("databaseDialog");
    dialog.setWindowTitle(ui::text("数据库设置"));
    dialog.resize(620, 255);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    auto *type = new QComboBox;
    type->setObjectName("databaseType");
    type->addItems({"SQLite · 当前数据库", "SQLite · 其他文件"});
    auto *path = new QLineEdit;
    path->setObjectName("databasePath");
    auto *note = new QLabel;
    note->setWordWrap(true);
    auto *status = new QLabel;
    status->setObjectName("databaseStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow("数据库类型", type);
    auto *fileRow = new QHBoxLayout;
    auto *browse = new QPushButton("选择文件…");
    browse->setObjectName("databaseBrowse");
    fileRow->addWidget(path, 1);
    fileRow->addWidget(browse);
    form->addRow("数据库文件", fileRow);
    layout->addLayout(form);
    layout->addWidget(note);
    layout->addWidget(status, 1);
    auto *buttons = new QHBoxLayout;
    layout->addLayout(buttons);
    auto add = [buttons](QString id, QString label) {
        auto *b = new QPushButton(label);
        b->setObjectName(id);
        b->setAutoDefault(false);
        buttons->addWidget(b);
        return b;
    };
    auto *test = add("databaseTest", "连接测试");
    auto *init = add("databaseInitialize", "初始化数据");
    auto *backup = add("databaseBackup", "备份当前库");
    buttons->addStretch();
    auto *close = add("databaseClose", "关闭");
    auto change = [&] {
        const bool active = type->currentIndex() == 0;
        path->setReadOnly(active);
        path->setText(active ? store.db.databaseName() : QString());
        path->setPlaceholderText(ui::text("输入 SQLite 文件的完整路径"));
        backup->setVisible(!active);
        browse->setVisible(!active);
        note->setText(active
                          ? ui::text("连接测试只读。初始化只补建缺失的表和索引，保留当前数据。")
                          : ui::text("测试已有文件，或填写新文件路径以创建空库或备份。当前工作库保持不变。"));
        status->clear();
    };
    change();
    connect(type, &QComboBox::currentIndexChanged, &dialog, change);
    connect(path, &QLineEdit::textChanged, status, &QLabel::clear);
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(browse, &QPushButton::clicked, &dialog, [&] {
        QFileDialog chooser(&dialog, ui::text("选择数据库文件"), path->text());
        chooser.setFileMode(QFileDialog::AnyFile);
        chooser.setNameFilters({"SQLite (*.sqlite *.db *.sqlite3)", "*"});
        if (chooser.exec() && !chooser.selectedFiles().isEmpty())
            path->setText(chooser.selectedFiles().first());
    });
    connect(test, &QPushButton::clicked, &dialog,
            [&] { status->setText(checkFile(QDir::fromNativeSeparators(path->text()))); });
    auto write = [&](bool copy) {
        const bool active = type->currentIndex() == 0;
        const auto file = active ? store.db.databaseName() : QDir::fromNativeSeparators(path->text());
        if (store.permissions != 127 || (active && copy))
            return;
        if (!active && (!QFileInfo(file).isAbsolute() || QFileInfo::exists(file))) {
            status->setText(ui::text("请输入不存在的绝对路径，已有文件不会被覆盖。"));
            return;
        }
        auto prompt =
            copy     ? ui::text(
                           "备份包含本机操作员验证信息、设备档案、日志与告警。请妥善保管。确认备份到以下路径？")
            : active ? ui::text("确认补建当前库缺失的表和索引？已有记录将保留。")
                     : ui::text("确认创建一个空数据库？");
        QMessageBox question(QMessageBox::Question, dialog.windowTitle(), prompt,
                             QMessageBox::Yes | QMessageBox::No, &dialog);
        question.setTextFormat(Qt::PlainText);
        question.setInformativeText(QDir::toNativeSeparators(file));
        question.setDefaultButton(QMessageBox::No);
        if (question.exec() != QMessageBox::Yes || store.permissions != 127)
            return;
        const QString error = active ? Store::initializeSchema(store.db) : createFile(file, store, copy);
        if (!error.isEmpty()) {
            status->setText(error);
            return;
        }
        store.log("系统", copy ? "备份本机数据库" : active ? "检查并补建本机表和索引" : "新建空数据库");
        status->setText((copy ? ui::text("备份完成。") : ui::text("初始化完成。")) + checkFile(file));
    };
    connect(init, &QPushButton::clicked, &dialog, [&] { write(false); });
    connect(backup, &QPushButton::clicked, &dialog, [&] { write(true); });
    dialog.exec();
}
