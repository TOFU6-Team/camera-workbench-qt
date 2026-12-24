#include "Workbench.h"
#include "Language.h"
#include "SqlWorkspace.h"
#include <QtConcurrent>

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
        QSqlQuery q(store.accounts());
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
using namespace workspace;
class DatabaseDialog final : public QDialog {
  public:
    using QDialog::QDialog;
    bool busy = false;
    void reject() override {
        if (!busy)
            QDialog::reject();
    }
};

QString prefix(const Backend &backend) {
    return "workspace/profiles/" + backend.label + "/";
}
void remember(const Connection &server) {
    QSettings cfg;
    auto base = prefix(server.backend);
    cfg.setValue(base + "name", server.name);
    cfg.setValue(base + "host", server.host);
    cfg.setValue(base + "port", server.port);
    cfg.setValue(base + "user", server.user);
    cfg.setValue("workspace/last", server.backend.label);
    // Never store passwords in settings or in account exports.
}

bool editDatabase(Store &store, QWidget *parent, bool startup) {
    if (store.permissions != 127)
        return false;
    DatabaseDialog dialog(parent);
    dialog.setObjectName(startup ? "databaseStartupDialog" : "databaseDialog");
    dialog.setWindowTitle(ui::text(startup ? "选择本次工作库" : "数据库设置"));
    dialog.resize(615, 350);
    auto *layout = new QVBoxLayout(&dialog);
    auto *selection = new QLabel(
        store.remote() ? ui::text("本次工作库　%1 / %2").arg(store.db.hostName(), store.db.databaseName())
                       : ui::text("本次工作库　本机 SQLite"));
    selection->setTextFormat(Qt::PlainText);
    layout->addWidget(selection);
    auto *form = new QFormLayout;
    auto *type = new QComboBox;
    type->setObjectName("databaseType");
    for (const auto &b : backends())
        type->addItem(b.label, b.driver);
    const auto at = type->findText(QSettings().value("workspace/last", "Sqlite").toString());
    type->setCurrentIndex(at < 0 ? 1 : at);
    form->addRow("数据库类型", type);
    layout->addLayout(form);
    auto *stack = new QStackedWidget;
    auto *filePane = new QWidget, *network = new QWidget;
    stack->addWidget(filePane);
    stack->addWidget(network);
    layout->addWidget(stack);
    auto *fileForm = new QFormLayout(filePane);
    fileForm->setContentsMargins(0, 0, 0, 0);
    auto *fileMode = new QComboBox;
    fileMode->setObjectName("databaseFileMode");
    fileMode->addItems({"SQLite · 当前数据库", "SQLite · 其他文件"});
    fileForm->addRow("本机数据库", fileMode);
    auto *server = new QFormLayout(network);
    server->setContentsMargins(0, 0, 0, 0);
    auto *name = new QLineEdit, *host = new QLineEdit, *user = new QLineEdit, *password = new QLineEdit;
    auto *port = new QSpinBox;
    port->setRange(1, 65535);
    port->setObjectName("databasePort");
    name->setObjectName("databaseName");
    host->setObjectName("databaseHost");
    user->setObjectName("databaseUser");
    password->setObjectName("databasePassword");
    password->setEchoMode(QLineEdit::Password);
    for (auto *edit : {name, host, user, password})
        edit->setMaxLength(edit == password ? 512 : 255);
    auto *driverInfo = new QLabel, *nameLabel = new QLabel, *hostLabel = new QLabel("主机与端口");
    driverInfo->setObjectName("databaseDriver");
    server->addRow("数据库驱动", driverInfo);
    server->addRow(nameLabel, name);
    auto *endpoint = new QWidget;
    auto *endpointLayout = new QHBoxLayout(endpoint);
    endpointLayout->setContentsMargins(0, 0, 0, 0);
    endpointLayout->addWidget(host, 1);
    endpointLayout->addWidget(port);
    server->addRow(hostLabel, endpoint);
    server->addRow("数据库用户", user);
    server->addRow("数据库密码", password);
    auto *ask = new QCheckBox("启动时选择工作库");
    ask->setObjectName("databaseAskOnStartup");
    ask->setChecked(QSettings().value("workspace/ask").toBool());
    QObject::connect(ask, &QCheckBox::clicked, &dialog, [&](bool enabled) {
        if (store.permissions == 127)
            QSettings().setValue("workspace/ask", enabled);
    });
    auto *path = new QLineEdit;
    path->setObjectName("databasePath");
    auto *note = new QLabel;
    note->setWordWrap(true);
    auto *status = new QLabel;
    status->setObjectName("databaseStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto *fileRow = new QHBoxLayout;
    auto *browse = new QPushButton("选择文件…");
    browse->setObjectName("databaseBrowse");
    fileRow->addWidget(path, 1);
    fileRow->addWidget(browse);
    fileForm->addRow("数据库文件", fileRow);
    layout->addWidget(ask);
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
    auto *backup = add("databaseBackup", store.remote() ? "备份本机 SQLite" : "备份当前库");
    buttons->addStretch();
    QPushButton *use = nullptr;
    auto *local = add("databaseLocal", "使用本机库");
    local->setVisible(startup);
    auto *close = add("databaseClose", startup ? "退出" : "关闭");
    auto activeFile = [&] { return fileMode->currentIndex() == 0; };
    auto backend = [&] { return backends().at(type->currentIndex()); };
    auto isFile = [&] { return backend().driver == "QSQLITE"; };
    auto config = [&] {
        return Connection{
            backend(),        name->text().trimmed(), host->text().trimmed(), user->text().trimmed(),
            password->text(), port->value()};
    };
    auto *watcher = new QFutureWatcher<Result>(&dialog);
    auto clear = [&] {
        status->clear();
        if (use)
            use->setEnabled(false);
    };
    auto busy = [&](bool on) {
        dialog.busy = on;
        for (QWidget *widget : QList<QWidget *>{type, stack, test, init, ask, close, local})
            widget->setEnabled(!on);
        if (use)
            use->setEnabled(false);
    };
    auto fileChange = [&] {
        path->setReadOnly(activeFile());
        path->setText(activeFile() ? store.accounts().databaseName() : QString());
        path->setPlaceholderText(ui::text("输入 SQLite 文件的完整路径"));
        backup->setVisible(isFile() && !activeFile());
        browse->setVisible(!activeFile());
        note->setText(activeFile()
                          ? ui::text("连接测试只读。初始化只补建缺失的表和索引，保留当前数据。")
                          : ui::text("测试已有文件，或填写新文件路径以创建空库或备份。当前工作库保持不变。"));
        clear();
    };
    auto change = [&] {
        clear();
        password->clear();
        const auto b = backend();
        stack->setCurrentWidget(isFile() ? filePane : network);
        stack->setFixedHeight(stack->currentWidget()->sizeHint().height() + 10);
        backup->hide();
        init->setVisible(isFile() || b.native());
        if (use)
            use->setVisible(startup && b.native());
        if (isFile()) {
            fileChange();
            return;
        }
        QSettings cfg;
        const auto base = prefix(b);
        nameLabel->setText(ui::text(b.dsn() ? "数据源名称" : "数据库名"));
        name->setText(cfg.value(base + "name").toString());
        host->setText(cfg.value(base + "host").toString());
        port->setValue(cfg.value(base + "port", b.port).toInt());
        user->setText(cfg.value(base + "user").toString());
        endpoint->setVisible(!b.dsn());
        hostLabel->setVisible(!b.dsn());
        const bool installed = QSqlDatabase::isDriverAvailable(b.driver);
        driverInfo->setText(installed ? b.driver + "  " + ui::text("已安装")
                                      : ui::text("未安装数据库驱动 %1。").arg(b.driver));
        stack->setFixedHeight(network->sizeHint().height() + 10);
        note->setText(ui::text(b.native()
                                   ? "只初始化已创建的空数据库。连接成功后记住地址和用户名，不保存密码。"
                               : b.dsn() ? "请先在系统中配置 ODBC 数据源。仅测试连接，不切换工作库。"
                                         : "请安装厂商提供的 Qt 驱动。此类型仅测试连接。"));
    };
    for (auto *field : {name, host, user, password})
        QObject::connect(field, &QLineEdit::textChanged, &dialog, clear);
    QObject::connect(port, &QSpinBox::valueChanged, &dialog, clear);
    QObject::connect(type, &QComboBox::currentIndexChanged, &dialog, change);
    QObject::connect(fileMode, &QComboBox::currentIndexChanged, &dialog, fileChange);
    change();
    auto start = [&](bool create) {
        if (store.permissions != 127 || dialog.busy)
            return;
        const auto request = config();
        auto problem = request.validate();
        if (!problem.isEmpty()) {
            status->setText(problem);
            return;
        }
        if (create) {
            if (!request.backend.native())
                return;
            QMessageBox question(QMessageBox::Question, dialog.windowTitle(),
                                 ui::text("确认在指定空库中创建工作表和索引？"),
                                 QMessageBox::Yes | QMessageBox::No, &dialog);
            question.setTextFormat(Qt::PlainText);
            question.setInformativeText(request.backend.label + "   " + request.host + ":" +
                                        QString::number(request.port) + " / " + request.name);
            question.setDefaultButton(QMessageBox::No);
            if (question.exec() != QMessageBox::Yes || store.permissions != 127 || !dialog.isVisible())
                return;
        }
        busy(true);
        status->setText(ui::text(create ? "正在核对并初始化…" : "正在测试数据库连接…"));
        watcher->setFuture(QtConcurrent::run([request, create] { return inspect(request, create); }));
    };
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, &dialog, [&] {
        const auto result = watcher->result();
        busy(false);
        if (store.permissions != 127) {
            password->clear();
            dialog.reject();
            return;
        }
        if (result.connected)
            remember(config());
        if (!result.connected)
            password->clear();
        status->setText(result.message);
        if (result.ready && startup && !use) {
            use = new QPushButton(ui::text("使用此工作库"));
            use->setObjectName("databaseUse");
            use->setAutoDefault(false);
            buttons->insertWidget(buttons->indexOf(local), use);
            QObject::connect(use, &QPushButton::clicked, &dialog, [&] {
                if (!startup || store.permissions != 127 || !use->isEnabled())
                    return;
                busy(true);
                const auto issue = attach(store, config());
                busy(false);
                password->clear();
                if (issue.isEmpty())
                    dialog.accept();
                else
                    status->setText(issue);
            });
        }
        if (use)
            use->setEnabled(result.ready);
    });
    QObject::connect(local, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(path, &QLineEdit::textChanged, status, &QLabel::clear);
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        QFileDialog chooser(&dialog, ui::text("选择数据库文件"), path->text());
        chooser.setFileMode(QFileDialog::AnyFile);
        chooser.setNameFilters({"SQLite (*.sqlite *.db *.sqlite3)", "*"});
        if (chooser.exec() && !chooser.selectedFiles().isEmpty())
            path->setText(chooser.selectedFiles().first());
    });
    QObject::connect(test, &QPushButton::clicked, &dialog, [&] {
        if (!isFile())
            return start(false);
        status->setText(checkFile(QDir::fromNativeSeparators(path->text())));
    });
    auto write = [&](bool copy) {
        if (!isFile()) {
            if (!copy)
                start(true);
            return;
        }
        const bool active = activeFile();
        const auto file = active ? store.accounts().databaseName() : QDir::fromNativeSeparators(path->text());
        if (store.permissions != 127 || (active && copy))
            return;
        if (!active && (!QFileInfo(file).isAbsolute() || QFileInfo::exists(file))) {
            status->setText(ui::text("请输入不存在的绝对路径，已有文件不会被覆盖。"));
            return;
        }
        auto prompt =
            copy && store.remote()
                ? ui::text("仅备份本机 SQLite，不含服务器数据。备份含操作员验证信息。确认继续？")
            : copy   ? ui::text(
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
        const QString error =
            active ? Store::initializeSchema(store.accounts()) : createFile(file, store, copy);
        if (!error.isEmpty()) {
            status->setText(error);
            return;
        }
        store.log("系统", copy ? "备份本机数据库" : active ? "检查并补建本机表和索引" : "新建空数据库");
        status->setText((copy ? ui::text("备份完成。") : ui::text("初始化完成。")) + checkFile(file));
    };
    QObject::connect(init, &QPushButton::clicked, &dialog, [&] { write(false); });
    QObject::connect(backup, &QPushButton::clicked, &dialog, [&] { write(true); });
    const bool ok = dialog.exec() == QDialog::Accepted;
    if (!watcher->isFinished() && watcher->isRunning())
        watcher->waitForFinished();
    return ok;
}
} // namespace

void Workbench::databaseSettings() {
    editDatabase(store, this, false);
}

bool workspace::chooseOnStartup(Store &store) {
    if (store.permissions != 127 || !QSettings().value("workspace/ask").toBool())
        return true;
    return editDatabase(store, nullptr, true);
}
