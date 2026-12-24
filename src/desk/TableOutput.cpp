#include "TableOutput.h"
#include "JournalOutput.h"
#include "Language.h"
#include "Store.h"
#include <QPrintPreviewDialog>
#include <QPrinter>

namespace {
QString destination(QWidget *parent, const QString &title, bool pdf) {
    QFileDialog picker(parent, ui::text("导出%1").arg(ui::text(title)));
    picker.setFileMode(QFileDialog::AnyFile);
    picker.setAcceptMode(QFileDialog::AcceptSave);
    picker.setNameFilters(pdf ? QStringList{"PDF (*.pdf)"}
                              : QStringList{"Excel XML (*.xls)", "Excel (*.xlsx)"});
    picker.setDefaultSuffix(pdf ? "pdf" : "xls");
    if (!pdf)
        QObject::connect(&picker, &QFileDialog::filterSelected, &picker, [&](const QString &filter) {
            picker.setDefaultSuffix(filter.contains("*.xlsx)") ? "xlsx" : "xls");
        });
    picker.selectFile(title + "_" + QDateTime::currentDateTime().toString("yyyy-MM-dd-HH-mm-ss"));
    return picker.exec() == QDialog::Accepted ? picker.selectedFiles().value(0) : QString();
}

// The existing file writers take a QSqlQuery. Use a fresh memory-only connection
// for the selected public columns. Neither the accounts nor the work DB is staged.
bool save(const tableoutput::Table &table, const QString &path, const QString &suffix) {
    const auto connection = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto cleanup = qScopeGuard([&] { QSqlDatabase::removeDatabase(connection); });
    auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
    db.setDatabaseName(":memory:");
    if (!db.open())
        return false;
    QStringList fields, values;
    for (int n = 0; n < table.fields.titles.size(); ++n) {
        fields << QString("c%1 TEXT").arg(n);
        values << "?";
    }
    QSqlQuery q(db);
    if (!q.exec("CREATE TABLE output_rows(" + fields.join(",") + ")") ||
        !q.prepare("INSERT INTO output_rows VALUES(" + values.join(",") + ")"))
        return false;
    for (const auto &row : table.rows) {
        if (row.size() != fields.size())
            return false;
        for (int col = 0; col < row.size(); ++col)
            q.bindValue(col, row[col]);
        if (!q.exec())
            return false;
    }
    if (!q.exec("SELECT * FROM output_rows ORDER BY rowid"))
        return false;
    if (suffix == "xls")
        return journal::legacyExcel(path, std::move(q), table.fields);
    if (suffix == "xlsx")
        return LogReport::excel(path, std::move(q), table.fields);
    return LogReport::pdf(path, std::move(q), table.fields);
}
} // namespace

bool tableoutput::write(QWidget *parent, Store &store, const Table &original, const Table &extended, int mode,
                        const std::function<bool()> &permitted) {
    const auto user = store.operatorName, connection = store.db.connectionName();
    auto allowed = [&] {
        return permitted() && user == store.operatorName && connection == store.db.connectionName();
    };
    auto denied = [&] {
        QMessageBox::warning(parent, ui::text("权限变化"),
                             ui::text("操作员、权限或筛选条件已变化，已停止后续操作。"));
    };
    if (!allowed() || mode < 0 || mode > 2)
        return true;
    const auto &title = original.fields.name;
    if (original.rows.isEmpty()) {
        QMessageBox::information(parent, ui::text(title), ui::text("没有可输出的记录。"));
        return true;
    }
    QString path;
    if (!mode) {
        QPrinter printer(QPrinter::HighResolution);
        printer.setPageOrientation(QPageLayout::Landscape);
        printer.setDocName(title);
        QPrintPreviewDialog dialog(&printer, parent);
        dialog.setObjectName("tablePreview");
        dialog.setWindowTitle(ui::text("打印预览") + " · " + ui::text(title));
        bool ok = false;
        QObject::connect(&dialog, &QPrintPreviewDialog::paintRequested, &dialog, [&](QPrinter *target) {
            ok = allowed() &&
                 LogReport::render(*target, QSqlQuery(store.accounts()), original.fields, &original.rows);
        });
        dialog.exec();
        if (!allowed()) {
            denied();
            return true;
        }
        if (!ok)
            return false;
    } else {
        path = destination(parent, title, mode == 1);
        if (path.isEmpty())
            return true;
        if (!allowed()) {
            denied();
            return true;
        }
        const QFileInfo file(path);
        const QString suffix = file.suffix().toLower();
        if (file.isSymLink() || file.isDir() ||
            (mode == 1 ? suffix != "pdf" : (suffix != "xls" && suffix != "xlsx")))
            return false;
        const auto &table = suffix == "xlsx" ? extended : original;
        if (!save(table, path, suffix))
            return false;
    }
    journal::completed(parent, store, journal::Report::Table, path, allowed, title);
    return true;
}
