#include "JournalOutput.h"
#include "Journal.h"
#include "Language.h"
#include "Operators.h"
#include "Store.h"
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <QtWidgets>

namespace journal {
namespace {
const LogReport::Columns localFields{
    "本地日志", {"序号", "时间", "用户", "通道", "类型", "内容", "备注"}, true};
const LogReport::Columns fullFields{
    "操作日志", {"ID", "本机时间", "模块", "来源", "日志内容", "设备通道", "日志类型", "用户"}};

QString destination(QWidget *owner, Output mode, bool local) {
    const bool pdf = mode == Output::Pdf;
    const auto name =
        local ? ui::text("本地日志") + "_" + QDateTime::currentDateTime().toString("yyyy-MM-dd-HH-mm-ss")
              : QStringLiteral("logs");
    QFileDialog picker(owner, ui::text("导出筛选日志"));
    picker.setFileMode(QFileDialog::AnyFile);
    picker.setAcceptMode(QFileDialog::AcceptSave);
    QStringList filters{pdf ? "PDF (*.pdf)" : "Excel (*.xlsx)"};
    if (!pdf && local)
        filters.prepend("Excel XML (*.xls)");
    picker.setNameFilters(filters);
    auto suffix = [&picker](const QString &filter) {
        picker.setDefaultSuffix(filter.contains("*.xls)")    ? "xls"
                                : filter.contains("*.xlsx)") ? "xlsx"
                                                             : "pdf");
    };
    suffix(filters.first());
    QObject::connect(&picker, &QFileDialog::filterSelected, &picker, suffix);
    picker.selectFile(name);
    if (picker.exec() != QDialog::Accepted)
        return {};
    return picker.selectedFiles().value(0);
}

QByteArray digest(const QString &path) {
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || info.isSymLink() || info.size() <= 0 || !file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file) || file.error() != QFile::NoError)
        return {};
    return hash.result();
}

bool logAction(Store &store, bool print, Report report, const QString &name) {
    bool failed = false;
    QObject guard;
    QObject::connect(&store, &Store::errorOccurred, &guard, [&] { failed = true; });
    if (report == Report::Table)
        store.log("用户操作", (print ? QStringLiteral("打印") : QStringLiteral("导出")) + name);
    else if (report == Report::Targets)
        store.log("用户操作", print ? "打印Target statistics" : "导出Target statistics");
    else
        store.log("用户操作", print ? "打印本地日志" : "导出本地日志");
    return !failed;
}

void permissionChanged(QWidget *owner, Report report = Report::LocalLog) {
    if (report == Report::Table) {
        QMessageBox::warning(owner, ui::text("权限变化"),
                             ui::text("操作员、权限或筛选条件已变化，已停止后续操作。"));
        return;
    }
    QMessageBox::warning(owner, ui::text("权限变化"),
                         ui::text(report == Report::Targets
                                      ? "操作员、统计权限或查询条件已变化，已停止后续操作。"
                                      : "操作员或日志权限已变化，已停止后续操作。"));
}

void askOpen(QWidget *owner, Report report, const QString &path, const QByteArray &expected,
             const std::function<bool()> &allowed, const QString &tableName) {
    const auto unavailable = [&] {
        QMessageBox::warning(owner, ui::text("打开失败"), ui::text("导出文件已改变或无法读取，请重新导出。"));
    };
    if (expected.isEmpty())
        return unavailable();
    QMessageBox prompt(QMessageBox::Question, ui::text("询问"),
                       report == Report::Table ? ui::text("已导出%1，是否现在打开？").arg(ui::text(tableName))
                                               : ui::text(report == Report::Targets
                                                              ? "导出Target statistics成功, 确定现在就打开吗?"
                                                              : "导出本地日志成功, 确定现在就打开吗?"),
                       QMessageBox::Ok | QMessageBox::Cancel, owner);
    prompt.setObjectName(report == Report::Table     ? "tableOpenResult"
                         : report == Report::Targets ? "statisticsOpenResult"
                                                     : "journalOpenResult");
    if (report == Report::Table) {
        prompt.button(QMessageBox::Ok)->setObjectName("tableOpenFile");
        prompt.button(QMessageBox::Cancel)->setObjectName("tableKeepClosed");
    }
    prompt.setTextFormat(Qt::PlainText);
    prompt.button(QMessageBox::Ok)->setText(ui::text("确定"));
    prompt.button(QMessageBox::Cancel)->setText(ui::text("取消"));
    prompt.setDefaultButton(QMessageBox::Cancel);
    prompt.setEscapeButton(QMessageBox::Cancel);
    if (prompt.exec() != QMessageBox::Ok)
        return;
    if (!allowed())
        return permissionChanged(owner, report);
    if (digest(path) != expected)
        return unavailable();
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        QMessageBox::warning(owner, ui::text("打开失败"),
                             ui::text("文件已保存，系统无法打开。请检查默认应用。"));
}
} // namespace

void completed(QWidget *owner, Store &store, Report report, const QString &path,
               const std::function<bool()> &allowed, const QString &tableName) {
    if (!allowed())
        return;
    // Log the completed output, after the SQL cursor used for the file is closed.
    // The row belongs to the next report, never to the one just written.
    const bool print = path.isEmpty();
    const auto expected = print ? QByteArray() : digest(path);
    if (!logAction(store, print, report, tableName)) {
        if (allowed())
            QMessageBox::warning(owner, ui::text("操作记录失败"),
                                 ui::text(print ? "已生成打印预览，但未能写入操作记录。"
                                                : "文件已保存，但未能写入操作记录。请检查工作库。"));
        return;
    }
    if (!print && allowed())
        askOpen(owner, report, path, expected, allowed, tableName);
}

bool allowCount(QWidget *owner, Output mode, qint64 count) {
    const int max = mode == Output::Excel ? 100000 : 5000;
    const auto title = ui::text("本地日志");
    if (count < 0)
        return false;
    if (count > max) {
        QMessageBox::warning(
            owner, title,
            ui::text("共 %1 条记录，超过本次输出上限 %2 条。请缩小查询范围。").arg(count).arg(max));
        return false;
    }
    return count <= max / 10 ||
           QMessageBox::question(owner, title,
                                 ui::text("共 %1 条记录，输出可能需要较长时间。是否继续？").arg(count),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

void output(QWidget *owner, Store &store, Output mode, bool original,
            const std::function<QSqlQuery(bool count)> &select) {
    const auto user = store.operatorName;
    auto allowed = [&] { return Operators::allowed(store.permissions, 7) && store.operatorName == user; };
    if (!allowed())
        return;
    auto counter = select(true);
    if (!counter.next()) {
        QMessageBox::warning(owner, ui::text("输出失败"), ui::text("无法读取筛选后的日志。"));
        return;
    }
    const auto total = counter.value(0).toLongLong();
    const auto sql = counter.lastQuery();
    const auto filters = counter.boundValues();
    counter.finish();
    if (!allowCount(owner, mode, total))
        return;
    if (!allowed())
        return permissionChanged(owner);

    const auto &fields = original ? localFields : fullFields;
    QString path;
    if (mode != Output::Print) {
        path = destination(owner, mode, original);
        if (path.isEmpty())
            return;
        if (!allowed())
            return permissionChanged(owner);
        const QFileInfo file(path);
        const auto ext = file.suffix().toLower();
        if (file.isSymLink() || file.isDir() ||
            (mode == Output::Pdf ? ext != "pdf" : ext != "xlsx" && (!original || ext != "xls"))) {
            QMessageBox::warning(owner, ui::text("输出失败"), ui::text("请核对文件扩展名和保存位置。"));
            return;
        }
    }
    // A filter, permission or result count may have changed while a modal prompt was open.
    auto current = select(true);
    if (!current.next() || current.value(0).toLongLong() != total || current.lastQuery() != sql ||
        current.boundValues() != filters) {
        QMessageBox::information(owner, ui::text("本地日志"),
                                 ui::text("日志数量或查询条件已变化，请重新输出。"));
        return;
    }
    current.finish();
    auto query = select(false);
    bool ok = query.isActive() && query.isSelect();
    bool previewed = false;
    if (ok && mode == Output::Print) {
        // QPrintPreviewDialog can ask for the same pages repeatedly. Keep the exact rows
        // for this one preview, including when the live table receives more events.
        QList<QStringList> snapshot;
        while (query.next()) {
            QStringList cells;
            for (int i = 0; i < fields.titles.size(); ++i)
                cells << fields.value(query, i);
            snapshot.append(cells);
            if (snapshot.size() > total)
                break;
        }
        ok = !query.lastError().isValid() && snapshot.size() == total;
        query.finish();
        if (ok) {
            QPrinter printer(QPrinter::HighResolution);
            if (original) {
                printer.setResolution(96);
                printer.setPageSize(QPageSize(QPageSize::A4));
                printer.setPageMargins({10, 12, 10, 12}, QPageLayout::Millimeter);
            }
            printer.setPageOrientation(QPageLayout::Landscape);
            printer.setDocName(fields.name);
            QPrintPreviewDialog dialog(&printer, owner);
            dialog.setObjectName("tablePreview");
            dialog.setWindowTitle(ui::text("打印预览") + " · " + ui::text(fields.name));
            QObject::connect(&dialog, &QPrintPreviewDialog::paintRequested, &dialog, [&](QPrinter *target) {
                ok = allowed() && LogReport::render(*target, QSqlQuery(store.db), fields, &snapshot);
                previewed |= ok;
            });
            dialog.exec();
            ok = ok && previewed;
        }
    } else if (ok && mode == Output::Pdf) {
        ok = LogReport::pdf(path, std::move(query), fields);
    } else if (ok && path.endsWith(".xls", Qt::CaseInsensitive)) {
        ok = legacyExcel(path, std::move(query), fields);
    } else if (ok) {
        ok = LogReport::excel(path, std::move(query), fields);
    }
    if (!allowed())
        return;
    if (!ok) {
        QMessageBox::warning(owner, ui::text("输出失败"), ui::text("请检查日志、文件路径或打印机状态。"));
        return;
    }
    completed(owner, store, Report::LocalLog, path, allowed);
    // A modal prompt may have occupied the entire automatic refresh interval.
    auto *page = qobject_cast<Journal *>(owner);
    auto *live = owner->findChild<QCheckBox *>("journalLive");
    auto *number = owner->findChild<QSpinBox *>("journalDestination");
    if (allowed() && page && live && live->isChecked() && number && number->value() == 1)
        page->refresh();
}
} // namespace journal
