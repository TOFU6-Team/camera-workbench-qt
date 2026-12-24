#include "TableOutput.h"
#include <QPrintPreviewDialog>
#include <QPrinter>
bool tableoutput::write(QWidget *parent, QSqlDatabase db, const LogReport::Columns &fields, const Rows &rows,
                        int mode, const QString &destination) {
    QString path = destination;
    QPrinter printer(QPrinter::HighResolution);
    if (mode == 0) {
        printer.setPageOrientation(QPageLayout::Landscape);
        printer.setDocName(fields.name);

    } else if (path.isEmpty()) {
        path = QFileDialog::getSaveFileName(parent, "导出" + fields.name,
                                            fields.name + (mode == 1 ? ".pdf" : ".xlsx"),
                                            mode == 1 ? "PDF (*.pdf)" : "Excel (*.xlsx)");
        if (path.isEmpty())
            return true;
    }
    // A short-lived SQLite view of the selected rows, never containing account secrets.
    QSqlQuery q(db);
    if (!q.exec("CREATE TEMP TABLE IF NOT EXISTS printSelection(a TEXT,b TEXT,c TEXT,d TEXT,e TEXT)") ||
        !q.exec("DELETE FROM printSelection") || !q.prepare("INSERT INTO printSelection VALUES(?,?,?,?,?)"))
        return false;
    for (const auto &entry : rows) {
        for (int col = 0; col < 5; ++col)
            q.bindValue(col, entry.value(col));
        if (!q.exec())
            return false;
    }
    bool ok = true;
    const QString sql = "SELECT * FROM printSelection ORDER BY rowid";
    q.finish();
    if (mode == 0) {
        QPrintPreviewDialog dialog(&printer, parent);
        dialog.setObjectName("tablePreview");
        dialog.setWindowTitle("打印预览 · " + fields.name);
        QObject::connect(&dialog, &QPrintPreviewDialog::paintRequested, &dialog, [&](QPrinter *target) {
            ok = LogReport::render(*target, QSqlQuery(sql, db), fields);
        });
        dialog.exec();
    } else
        ok = mode == 1 ? LogReport::pdf(path, QSqlQuery(sql, db), fields)
                       : LogReport::excel(path, QSqlQuery(sql, db), fields);

    QSqlQuery clear(db);
    clear.exec("DROP TABLE temp.printSelection");
    return ok;
}
