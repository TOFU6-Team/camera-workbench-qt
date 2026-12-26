#include "Workbench.h"
#include "Language.h"
#include "SqlWorkspace.h"
#include <QtConcurrent>

namespace {
// Use a different connection for the test even when checking the running database.
// Never create a missing database as a side effect of testing its name.
QString checkFile(const QString &path, bool *usable = nullptr, QJsonArray *legacy = nullptr) {
    if (legacy)
        *legacy = {};
    if (usable)
        *usable = false;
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
            if (!query.exec("PRAGMA trusted_schema=OFF") ||
                !query.exec("SELECT COUNT(*) FROM sqlite_master WHERE type='table'") || !query.next())
                result = query.lastError().text();
            else {
                result = ui::text("连接成功，读到 %1 张表。").arg(query.value(0).toInt());
                query.finish();
                if (usable) {
                    *usable = workspace::compatibleFile(db);
                    if (!*usable && legacy) {
                        const auto message = workspace::legacyProfiles(db, *legacy);
                        if (!message.isEmpty())
                            result += message;
                        else
                            result += ui::text("此文件不符合本版工作库结构，仅供检查。");
                    } else
                        result += ui::text(*usable ? "已核对工作库字段，可在启动时选择。"
                                               : "此文件不符合本版工作库结构，仅供检查。");
                }
            }
        }
    }
    QSqlDatabase::removeDatabase(id);
    return result;
}

QString createFile(const QString &path, QSqlDatabase source, bool backup, const QJsonArray &profiles = {}) {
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
        QSqlQuery q(source);
        q.prepare("VACUUM INTO ?");
        q.addBindValue(tmp.fileName());
        if (!q.exec())
            return q.lastError().text();
    } else if (!profiles.isEmpty()) {
        QString id, issue;
        {
            Store destination(tmp.fileName());
            id = destination.db.connectionName();
            // A new copy must be self-contained for the same read-only test as
            // an empty initialized file. Store normally enables WAL on open.
            QSqlQuery journal(destination.db);
            if (!destination.error.isEmpty() || !destination.importProfiles(profiles) ||
                destination.profiles().size() != profiles.size() || !workspace::compatibleFile(destination.db) ||
                !journal.exec("PRAGMA journal_mode=DELETE") || !journal.next() ||
                journal.value(0).toString() != "delete")
                issue = ui::english() ? "Failed to create the new workspace." : "新工作库转存或核对失败。";
            journal.finish();
            destination.db.close();
        }
        QSqlDatabase::removeDatabase(id);
        if (!issue.isEmpty())
            return issue;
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
    QString base = "workspace/profiles/" + backend.label + "/";
    if (backend.route != Route::Default)
        base += QString::number(int(backend.route)) + "/";
    return base;
}
void remember(const Connection &server) {
    QSettings cfg;
    auto base = prefix(server.backend);
    cfg.setValue(base + "name", server.name);
    cfg.setValue(base + "host", server.host);
    cfg.setValue(base + "port", server.port);
    cfg.setValue(base + "user", server.user);
    cfg.setValue("workspace/last", server.backend.label);
    cfg.setValue("workspace/routes/" + server.backend.label, int(server.backend.route));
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
    auto *selection = new QLabel(displayName(store));
    selection->setWordWrap(true);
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
    // A second SQLite file is an active workspace in its own right.
    const auto fileDb = store.serverSchema() ? store.accounts() : store.db;
    const auto currentPath = store.remote() && !store.serverSchema()
                                 ? QUrl(fileDb.databaseName()).toLocalFile()
                                 : fileDb.databaseName();
    auto *fileMode = new QComboBox;
    fileMode->setObjectName("databaseFileMode");
    fileMode->addItems({ui::text(store.serverSchema() ? "SQLite · 本机默认库" : "SQLite · 当前数据库"),
                        ui::text("SQLite · 其他文件")});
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
    auto *route = new QComboBox;
    route->setObjectName("databaseRoute");
    auto *routeLabel = new QLabel(ui::text("连接方式"));
    server->addRow(routeLabel, route);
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
    auto *migration = new QWidget;
    auto *migrationRow = new QHBoxLayout(migration);
    migrationRow->setContentsMargins(0, 0, 0, 0);
    migrationRow->addWidget(new QLabel(ui::english() ? "New file" : "新工作库"));
    auto *destination = new QLineEdit;
    destination->setObjectName("databaseMigrationPath");
    destination->setPlaceholderText(ui::english() ? "New workspace · absolute path to a new SQLite file"
                                                   : "新工作库 · 请输入不存在的 SQLite 文件绝对路径");
    auto *saveAs = new QPushButton(ui::english() ? "Save as…" : "另存到…");
    saveAs->setObjectName("databaseMigrationBrowse");
    saveAs->setAutoDefault(false);
    migrationRow->addWidget(destination, 1);
    migrationRow->addWidget(saveAs);
    migration->hide();
    layout->addWidget(migration);
    QJsonArray reviewed;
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
    auto *backup = add("databaseBackup", store.serverSchema() ? "备份本机 SQLite" : "备份当前库");
    buttons->addStretch();
    QPushButton *use = nullptr;
    auto *local = add("databaseLocal", "使用本机库");
    local->setVisible(startup);
    auto *close = add("databaseClose", startup ? "退出" : "关闭");
    auto activeFile = [&] { return fileMode->currentIndex() == 0; };
    QList<Backend> choices;
    auto backend = [&] { return choices.at(route->currentIndex()); };
    auto isFile = [&] { return backend().driver == "QSQLITE"; };
    auto config = [&] {
        return Connection{
            backend(),        name->text().trimmed(), host->text().trimmed(), user->text().trimmed(),
            password->text(), port->value()};
    };
    auto *watcher = new QFutureWatcher<Result>(&dialog);
    auto clear = [&] {
        reviewed = {};
        migration->hide();
        destination->clear();
        backup->setEnabled(true);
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
        path->setText(activeFile() ? currentPath : QString());
        path->setPlaceholderText(ui::text("输入 SQLite 文件的完整路径"));
        if (use)
            use->setVisible(startup && isFile() && !activeFile());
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
        init->setVisible(isFile() || b.workspaceCapable());
        if (use)
            use->setVisible(startup && (b.workspaceCapable() || (isFile() && !activeFile())));
        if (isFile()) {
            fileChange();
            return;
        }
        QSettings cfg;
        const auto base = prefix(b);
        nameLabel->setText(ui::text(b.dsn()                           ? "数据源名称"
                                    : b.route == Route::OracleService ? "服务名"
                                                                      : "数据库名"));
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
        note->setText(ui::text(
            b.route == Route::SqlServer18     ? "需安装 SQL Server ODBC 18 驱动。加密并校验证书，仅测试连接。"
            : b.route == Route::OracleService ? "需安装 Qt Oracle 插件及客户端。使用服务名，仅测试连接。"
            : b.route == Route::KingBasePg
                ? "仅适用于启用 PostgreSQL 兼容模式的 KingbaseES。请先在授权的专用测试库验证。"
            : b.label == "ODBC"
                ? "选择已配置的数据源。SQLite 和 PostgreSQL 支持初始化及使用，其他类型仅测试连接。"
            : b.native() ? "只初始化已创建的空数据库。连接成功后记住地址和用户名，不保存密码。"
            : b.dsn()    ? "请先在系统中配置 ODBC 数据源。仅测试连接，不切换工作库。"
                         : "请安装厂商提供的 Qt 驱动。此类型仅测试连接。"));
    };
    for (auto *field : {name, host, user, password})
        QObject::connect(field, &QLineEdit::textChanged, &dialog, clear);
    QObject::connect(port, &QSpinBox::valueChanged, &dialog, clear);
    auto changeType = [&] {
        const QSignalBlocker blocker(route);
        const auto base = backends().at(type->currentIndex());
        choices = routes(base);
        route->clear();
        for (const auto &b : choices) {
            const auto label = b.route == Route::SqlServer18     ? ui::text("主机与端口 · ODBC 18")
                               : b.route == Route::OracleService ? ui::text("服务名 · QOCI")
                               : b.route == Route::KingBasePg    ? ui::text("PostgreSQL 兼容 · QPSQL")
                               : b.dsn()                         ? ui::text("系统数据源 · DSN")
                                                                 : b.driver;
            route->addItem(label, int(b.route));
        }
        const int saved = QSettings().value("workspace/routes/" + base.label, 0).toInt();
        route->setCurrentIndex(qMax(0, route->findData(saved)));
        route->setVisible(choices.size() > 1);
        routeLabel->setVisible(choices.size() > 1);
        change();
    };
    QObject::connect(type, &QComboBox::currentIndexChanged, &dialog, changeType);
    QObject::connect(route, &QComboBox::currentIndexChanged, &dialog, change);
    QObject::connect(fileMode, &QComboBox::currentIndexChanged, &dialog, fileChange);
    changeType();
    if (startup && isFile()) {
        const auto saved = QSettings().value("workspace/sqliteFile").toString();
        if (!saved.isEmpty()) {
            fileMode->setCurrentIndex(1);
            path->setText(saved);
        }
    }
    auto rememberFile = [](const QString &file) {
        QSettings cfg;
        cfg.setValue("workspace/last", "Sqlite");
        cfg.setValue("workspace/sqliteFile", file);
    };
    auto allowUse = [&](bool ready) {
        if (ready && startup && !use) {
            use = new QPushButton(ui::text("使用此工作库"));
            use->setObjectName("databaseUse");
            use->setAutoDefault(false);
            buttons->insertWidget(buttons->indexOf(local), use);
            QObject::connect(use, &QPushButton::clicked, &dialog, [&] {
                if (!startup || store.permissions != 127 || !use->isEnabled())
                    return;
                busy(true);
                const auto issue = isFile() ? attachFile(store, QDir::fromNativeSeparators(path->text()))
                                            : attach(store, config());
                busy(false);
                password->clear();
                if (issue.isEmpty()) {
                    if (isFile())
                        rememberFile(QDir::fromNativeSeparators(path->text()));
                    dialog.accept();
                } else
                    status->setText(issue);
            });
        }
        if (use) {
            use->setEnabled(ready);
            if (ready)
                use->show();
        }
    };
    Connection pending{};
    QString pendingOperator;
    auto start = [&](bool create) {
        if (store.permissions != 127 || dialog.busy)
            return;
        const auto request = config();
        const auto actor = store.operatorName;
        auto problem = request.validate();
        if (!problem.isEmpty()) {
            status->setText(problem);
            return;
        }
        if (create) {
            if (!request.backend.workspaceCapable())
                return;
            QMessageBox question(QMessageBox::Question, dialog.windowTitle(),
                                 ui::text("确认在指定空库中创建工作表和索引？"),
                                 QMessageBox::Yes | QMessageBox::No, &dialog);
            question.setTextFormat(Qt::PlainText);
            question.setInformativeText(request.backend.dsn()
                                            ? "ODBC / " + request.name
                                            : request.backend.label + "   " + request.host + ":" +
                                                  QString::number(request.port) + " / " + request.name);
            question.setDefaultButton(QMessageBox::No);
            if (question.exec() != QMessageBox::Yes || store.permissions != 127 || !dialog.isVisible() ||
                !request.sameAs(config()) || actor != store.operatorName || dialog.busy)
                return;
        }
        pending = request;
        pendingOperator = actor;
        busy(true);
        status->setText(ui::text(create ? "正在核对并初始化…" : "正在测试数据库连接…"));
        watcher->setFuture(QtConcurrent::run([request, create] { return inspect(request, create); }));
    };
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, &dialog, [&] {
        const auto result = watcher->result();
        const bool current = pending.sameAs(config());
        pending = {};
        busy(false);
        if (store.permissions != 127 || store.operatorName != pendingOperator) {
            password->clear();
            dialog.reject();
            return;
        }
        if (!current) {
            clear();
            return;
        }
        if (result.connected)
            remember(config());
        if (!result.connected)
            password->clear();
        status->setText(result.message);
        allowUse(result.ready);
    });
    QObject::connect(local, &QPushButton::clicked, &dialog, [&] {
        if (store.permissions == 127)
            rememberFile({});
        dialog.accept();
    });
    QObject::connect(path, &QLineEdit::textChanged, &dialog, clear);
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        QFileDialog chooser(&dialog, ui::text("选择数据库文件"), path->text());
        chooser.setFileMode(QFileDialog::AnyFile);
        chooser.setNameFilters({"SQLite (*.sqlite *.db *.sqlite3)", "*"});
        if (chooser.exec() && !chooser.selectedFiles().isEmpty())
            path->setText(chooser.selectedFiles().first());
    });
    QObject::connect(saveAs, &QPushButton::clicked, &dialog, [&] {
        if (reviewed.isEmpty() || !isFile() || activeFile() || store.permissions != 127)
            return;
        const QFileInfo source(path->text());
        QFileDialog chooser(&dialog, ui::english() ? "New workspace" : "选择新工作库", source.absolutePath());
        chooser.setAcceptMode(QFileDialog::AcceptSave);
        chooser.setFileMode(QFileDialog::AnyFile);
        chooser.setNameFilter("SQLite (*.sqlite *.db *.sqlite3)");
        chooser.setDefaultSuffix("sqlite");
        chooser.selectFile(source.completeBaseName() + "-TOFU6.sqlite");
        if (chooser.exec() && !chooser.selectedFiles().isEmpty() && !reviewed.isEmpty())
            destination->setText(chooser.selectedFiles().first());
    });
    QObject::connect(test, &QPushButton::clicked, &dialog, [&] {
        if (!isFile())
            return start(false);
        const auto selected = QDir::fromNativeSeparators(path->text());
        bool usable = false;
        const bool other = !activeFile() && QFileInfo(selected) != QFileInfo(store.accounts().databaseName());
        clear();
        status->setText(checkFile(selected, other ? &usable : nullptr, other ? &reviewed : nullptr));
        migration->setVisible(!reviewed.isEmpty());
        backup->setEnabled(reviewed.isEmpty());
        allowUse(other && usable);
    });
    auto write = [&](bool copy) {
        if (!isFile()) {
            if (!copy)
                start(true);
            return;
        }
        const auto actor = store.operatorName;
        const bool active = activeFile();
        const auto source = QDir::fromNativeSeparators(path->text());
        const auto expected = reviewed;
        const bool migrating = !expected.isEmpty();
        const auto file = migrating ? QDir::fromNativeSeparators(destination->text())
                                    : active ? currentPath : source;
        if (migrating && copy)
            return;
        if (store.permissions != 127 || (active && copy) || dialog.busy)
            return;
        if (!active && (!QFileInfo(file).isAbsolute() || QFileInfo::exists(file))) {
            status->setText(ui::text("请输入不存在的绝对路径，已有文件不会被覆盖。"));
            return;
        }
        auto prompt =
            migrating ? (ui::english() ? QString("Copy %1 disabled profiles to a new file? Accounts, streams "
                                                 "and history will not be copied.").arg(expected.size())
                                       : QString("向新文件转存 %1 条停用档案？不复制账号、码流和历史记录。"
                                                 "原库保持不变。").arg(expected.size()))
            : copy && store.serverSchema()
                ? ui::text("仅备份本机 SQLite，不含服务器数据。备份含操作员验证信息。确认继续？")
            : copy   ? ui::text(
                           "备份包含本机操作员验证信息、设备档案、日志与告警。请妥善保管。确认备份到以下路径？")
            : active ? ui::text("确认补建当前库缺失的表和索引？已有记录将保留。")
                     : ui::text("确认创建一个空数据库？");
        QMessageBox question(QMessageBox::Question, dialog.windowTitle(), prompt,
                             QMessageBox::Yes | QMessageBox::No, &dialog);
        question.setTextFormat(Qt::PlainText);
        question.setInformativeText(migrating ? QDir::toNativeSeparators(source) + "  →  " +
                                                QDir::toNativeSeparators(file)
                                     : copy ? QDir::toNativeSeparators(currentPath) + "  →  " +
                                               QDir::toNativeSeparators(file)
                                         : QDir::toNativeSeparators(file));
        question.setDefaultButton(QMessageBox::No);
        if (question.exec() != QMessageBox::Yes || store.permissions != 127 || !dialog.isVisible() ||
            actor != store.operatorName || !isFile() || active != activeFile() ||
            source != QDir::fromNativeSeparators(path->text()) || reviewed != expected ||
            (migrating && file != QDir::fromNativeSeparators(destination->text())) || dialog.busy)
            return;
        if (migrating) {
            QJsonArray latest;
            bool usable = false;
            checkFile(source, &usable, &latest);
            if (latest != expected) {
                clear();
                status->setText(ui::english() ? "Original file changed. Test the connection again."
                                              : "原版库已变化，请重新测试连接。");
                return;
            }
        }
        const QString error = active ? Store::initializeSchema(fileDb) : createFile(file, fileDb, copy, expected);
        if (!error.isEmpty()) {
            status->setText(error);
            return;
        }
        if (migrating)
            path->setText(file);
        store.log("系统", migrating ? "转存原版停用档案"
                          : copy    ? "备份本机数据库"
                          : active  ? "检查并补建本机表和索引"
                                    : "新建空数据库");
        bool usable = false;
        status->setText((copy ? ui::text("备份完成。") : ui::text("初始化完成。")) +
                        checkFile(file, active ? nullptr : &usable));
        allowUse(!active && usable);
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
