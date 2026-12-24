#include "TargetSheet.h"
#include "Language.h"
#include "JournalOutput.h"
#include "LogReport.h"
#include "Operators.h"
#include "Store.h"
#include "TargetDashboard.h"
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <QSqlQueryModel>
#include <QtWidgets>

namespace desk {
QString targetName(int index) {
    static const QStringList defaults{"Person", "Car", "Ship", "UAV"};
    auto name = QSettings().value(QString("stats/label%1").arg(161 + index)).toString().trimmed();
    return name.isEmpty() ? defaults.at(index) : name;
}

namespace {
QString destination(QWidget *owner, bool pdf) {
    QFileDialog dialog(owner, ui::text("导出目标统计"));
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilters(pdf ? QStringList{"PDF (*.pdf)"}
                              : QStringList{"Excel XML (*.xls)", "Excel (*.xlsx)"});
    dialog.setDefaultSuffix(pdf ? "pdf" : "xls");
    if (!pdf)
        QObject::connect(&dialog, &QFileDialog::filterSelected, &dialog, [&](const QString &filter) {
            dialog.setDefaultSuffix(filter.contains("xlsx") ? "xlsx" : "xls");
        });
    dialog.selectFile("Target statistics_" + QDateTime::currentDateTime().toString("yyyy-MM-dd-HH-mm-ss"));
    if (dialog.exec() != QDialog::Accepted)
        return {};
    const auto path = dialog.selectedFiles().value(0);
    const QFileInfo file(path);
    const auto ext = file.suffix().toLower();
    if (file.isSymLink() || file.isDir() || (pdf ? ext != "pdf" : ext != "xls" && ext != "xlsx")) {
        QMessageBox::warning(owner, ui::text("输出失败"), ui::text("请核对文件扩展名和保存位置。"));
        return {};
    }
    return path;
}

// The original XLS uses the SpreadsheetML 2003 XML dialect. Headers may be user-defined.
bool writeXls(const QString &path, QSqlQuery &rows, const LogReport::Columns &fields) {
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    QXmlStreamWriter xml(&out);
    xml.writeStartDocument();
    xml.writeProcessingInstruction("mso-application", "progid=\"Excel.Sheet\"");
    xml.writeStartElement("Workbook");
    const auto ns = QStringLiteral("urn:schemas-microsoft-com:office:spreadsheet");
    xml.writeDefaultNamespace(ns);
    xml.writeNamespace(ns, "ss");
    auto cell = [&](QString value, bool title = false) {
        xml.writeStartElement("Cell");
        if (title)
            xml.writeAttribute("ss:MergeAcross", "5");
        xml.writeStartElement("Data");
        xml.writeAttribute("ss:Type", "String");
        xml.writeCharacters(value);
        xml.writeEndElement();
        xml.writeEndElement();
    };
    auto close = [&] {
        xml.writeEndElement();
        xml.writeEndElement();
    };
    int count = 0;
    while (rows.next()) {
        if (count >= fields.expectedRows)
            return false;
        if (count % 65534 == 0) {
            if (count)
                close();
            xml.writeStartElement("Worksheet");
            xml.writeAttribute("ss:Name", fields.name + (count ? " 2" : ""));
            xml.writeStartElement("Table");
            for (int width : {160, 100, 100, 100, 100, 100}) {
                xml.writeEmptyElement("Column");
                xml.writeAttribute("ss:Width", QString::number(width));
            }
            xml.writeStartElement("Row");
            cell(fields.name, true);
            xml.writeEndElement();
            xml.writeStartElement("Row");
            for (const auto &label : fields.titles)
                cell(label);
            xml.writeEndElement();
        }
        xml.writeStartElement("Row");
        for (int i = 0; i < 6; ++i)
            cell(rows.value(i).toString());
        xml.writeEndElement();
        ++count;
    }
    if (count != fields.expectedRows || rows.lastError().isValid())
        return false;
    close();
    xml.writeEndElement();
    xml.writeEndDocument();
    return !xml.hasError() && out.commit();
}

void showTable(QWidget *owner, QSqlQuery rows, const LogReport::Columns &fields) {
    QDialog dialog(owner);
    dialog.setWindowTitle(ui::text("小时统计表"));
    dialog.setObjectName("statisticsHourlyDialog");
    auto *layout = new QVBoxLayout(&dialog);
    auto *table = new QTableView;
    table->setObjectName("statisticsHourlyRows");
    auto *model = new QSqlQueryModel(table);
    model->setQuery(std::move(rows));
    if (model->lastError().isValid()) {
        QMessageBox::warning(owner, ui::text("查询失败"), model->lastError().text());
        return;
    }
    table->setModel(model);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    for (int i = 0; i < 6; ++i) {
        model->setHeaderData(i, Qt::Horizontal, fields.titles[i]);
        table->setColumnWidth(i, i ? 100 : 160);
    }
    layout->addWidget(table);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Close)->setObjectName("statisticsHourlyClose");
    buttons->button(QDialogButtonBox::Close)->setText(ui::text("关闭"));
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(710, 490);
    dialog.exec();
}
} // namespace

void outputTargetSheet(QWidget *owner, Store &store, int mode, QDate from, QDate until, bool compare,
                       const std::function<QSqlQuery()> &select, const std::function<bool()> &unchanged) {
    const auto user = store.operatorName;
    auto allowed = [&] {
        return Operators::allowed(store.permissions, 5) && user == store.operatorName && unchanged();
    };
    if (!allowed())
        return;
    LogReport::Columns fields{"Target statistics", {"SaveTime", "VideoCh"}};
    for (int i = 0; i < 4; ++i)
        fields.titles << targetName(i);
    fields.targetSheet = true;
    auto rows = select();
    auto fail = [&] {
        QMessageBox::warning(owner, ui::text("输出失败"), ui::text("请检查统计数据、文件路径或打印机状态。"));
    };
    if (!rows.isActive())
        return fail();
    if (mode == 3)
        return showTable(owner, std::move(rows), fields);
    // Keep the same query result through the save dialog and the whole print preview.
    const int limit = mode == 2 ? 100000 : 5000;
    if (rows.seek(limit)) {
        QMessageBox::warning(owner, ui::text("目标统计"),
                             ui::text("统计结果超过 %1 行，请缩小查询范围。").arg(limit));
        return;
    }
    if (rows.lastError().isValid() || !rows.last())
        return fail();
    const int total = rows.at() + 1;
    fields.expectedRows = total;
    rows.seek(-1);
    if (total > limit / 10 &&
        QMessageBox::question(owner, ui::text("目标统计"),
                              ui::text("共 %1 条记录，输出可能需要较长时间。是否继续？").arg(total),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    if (!allowed())
        return;
    const auto path = mode ? destination(owner, mode == 1) : QString();
    if ((mode && path.isEmpty()) || !allowed())
        return;
    auto completed = [&] { journal::completed(owner, store, journal::Report::Targets, path, allowed); };
    if (mode == 2) {
        const bool xml = path.endsWith(".xls", Qt::CaseInsensitive);
        if (!(xml ? writeXls(path, rows, fields) : LogReport::excel(path, std::move(rows), fields)))
            return fail();
        if (xml)
            rows.finish();
        return completed();
    }
    TargetDashboard::Data graph;
    graph.setRange(from.toString(Qt::ISODate), until.toString(Qt::ISODate), compare);
    fields.collect = [&](const QSqlQuery &row) {
        const auto stamp = row.value(0).toString();
        for (int i = 0; i < 4; ++i)
            graph.add(stamp.mid(11, 2).toInt(), 161 + i, row.value(i + 2).toLongLong(),
                      compare && stamp.left(10) == graph.comparison.label);
    };
    fields.appendix = [&] { return TargetDashboard::report(graph); };
    if (mode == 1) {
        if (!LogReport::pdf(path, std::move(rows), fields))
            return fail();
        return completed();
    }
    QList<QStringList> snapshot;
    while (rows.next()) {
        fields.collect(rows);
        QStringList data;
        for (int i = 0; i < 6; ++i)
            data << rows.value(i).toString();
        snapshot.append(data);
    }
    if (snapshot.size() != total || rows.lastError().isValid())
        return fail();
    rows.finish();
    QPrinter printer(QPrinter::HighResolution);
    printer.setPageSize(QPageSize(QPageSize::A4));
    printer.setPageOrientation(QPageLayout::Landscape);
    printer.setDocName(fields.name);
    QPrintPreviewDialog preview(&printer, owner);
    preview.setWindowTitle(ui::text("打印预览 · 目标统计"));
    bool ok = false;
    QObject::connect(&preview, &QPrintPreviewDialog::paintRequested, &preview, [&](QPrinter *target) {
        ok = allowed() && LogReport::render(*target, QSqlQuery(store.db), fields, &snapshot);
    });
    preview.exec();
    if (!ok && allowed())
        return fail();
    if (ok)
        completed();
}
} // namespace desk
