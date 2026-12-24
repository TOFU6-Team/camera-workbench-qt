#include "JournalOutput.h"
#include <QSaveFile>
#include <QSqlError>
#include <QSqlRecord>
#include <QXmlStreamWriter>

namespace {
QString xmlText(QString value) {
    // XML 1.0 cannot represent C0 controls or unpaired UTF-16 surrogates.
    for (qsizetype i = 0; i < value.size(); ++i) {
        const QChar ch = value.at(i);
        if (ch.isHighSurrogate() && i + 1 < value.size() && value.at(i + 1).isLowSurrogate()) {
            ++i;
        } else if ((ch.unicode() < 32 && ch != '\t' && ch != '\n' && ch != '\r') || ch.isSurrogate() ||
                   ch.unicode() >= 0xfffe) {
            value[i] = QChar::ReplacementCharacter;
        }
    }
    return value;
}
} // namespace

// The original XLS writer produces Excel 2003 XML, not a BIFF compound document.
bool journal::legacyExcel(const QString &path, QSqlQuery rows, const LogReport::Columns &columns) {
    QSaveFile output(path);
    const auto widths =
        columns.originalLog ? QList<int>{60, 160, 120, 100, 100, 400, 90} : columns.tableWidths;
    if (widths.isEmpty() || columns.titles.size() != widths.size() || !rows.isActive() || !rows.isSelect() ||
        rows.record().count() < (columns.originalLog ? 8 : widths.size()) || rows.isValid() ||
        !output.open(QIODevice::WriteOnly))
        return false;
    QXmlStreamWriter xml(&output);
    xml.writeStartDocument();
    xml.writeProcessingInstruction("mso-application", "progid=\"Excel.Sheet\"");
    xml.writeStartElement("Workbook");
    const QString ns = "urn:schemas-microsoft-com:office:spreadsheet";
    const QString excel = "urn:schemas-microsoft-com:office:excel";
    xml.writeDefaultNamespace(ns);
    xml.writeNamespace(ns, "ss");
    xml.writeNamespace(excel, "x");
    xml.writeStartElement("Styles");
    for (const QString &id : QStringList{"Default", "s_title", "s_center"}) {
        xml.writeStartElement("Style");
        xml.writeAttribute("ss:ID", id);
        xml.writeEmptyElement("Alignment");
        xml.writeAttribute("ss:Vertical", "Center");
        xml.writeAttribute("ss:Horizontal", "Center");
        xml.writeAttribute("ss:WrapText", "1");
        xml.writeEmptyElement("Font");
        xml.writeAttribute("ss:FontName", "Microsoft Yahei");
        xml.writeAttribute("x:CharSet", "134");
        xml.writeAttribute("ss:Color", "#000000");
        xml.writeAttribute("ss:Bold", id == "s_title" ? "1" : "0");
        xml.writeAttribute("ss:Size", id == "s_title" ? "15" : "10");
        xml.writeEndElement();
    }
    xml.writeEndElement();
    auto cell = [&](const QString &text, const QString &style, bool numeric = false) {
        xml.writeStartElement("Cell");
        if (!style.isEmpty())
            xml.writeAttribute("ss:StyleID", style);
        if (style == "s_title")
            xml.writeAttribute("ss:MergeAcross", QString::number(widths.size() - 1));
        xml.writeStartElement("Data");
        // No user content is interpolated into XML markup or a Formula attribute.
        // Preserve oversized IDs as text instead of losing precision in Excel.
        numeric = numeric && text.size() <= 15 && QString::number(text.toULongLong()) == text;
        xml.writeAttribute("ss:Type", numeric ? "Number" : "String");
        xml.writeCharacters(xmlText(text));
        xml.writeEndElement();
        xml.writeEndElement();
    };
    auto beginSheet = [&](int page) {
        xml.writeStartElement("Worksheet");
        xml.writeAttribute("ss:Name", columns.name + (page > 1 ? " " + QString::number(page) : QString()));
        xml.writeStartElement("Table");
        xml.writeAttribute("ss:ExpandedColumnCount", QString::number(widths.size()));
        xml.writeAttribute("ss:DefaultColumnWidth", "54");
        xml.writeAttribute("ss:DefaultRowHeight", "18");
        xml.writeAttribute("x:FullColumns", "1");
        xml.writeAttribute("x:FullRows", "1");
        for (int width : widths) {
            xml.writeEmptyElement("Column");
            xml.writeAttribute("ss:AutoFitWidth", "0");
            xml.writeAttribute("ss:Width", QString::number(width));
        }
        xml.writeStartElement("Row");
        xml.writeAttribute("ss:AutoFitHeight", "0");
        xml.writeAttribute("ss:Height", "22");
        cell(columns.name, "s_title");
        xml.writeEndElement();
        xml.writeStartElement("Row");
        xml.writeAttribute("ss:AutoFitHeight", "0");
        for (const QString &title : columns.titles)
            cell(title, "s_center");
        xml.writeEndElement();
    };
    auto endSheet = [&] {
        xml.writeEndElement();
        xml.writeStartElement("WorksheetOptions");
        xml.writeDefaultNamespace(excel);
        xml.writeStartElement("PageSetup");
        xml.writeEmptyElement("Layout");
        xml.writeAttribute("x:Orientation", "Landscape");
        for (const auto &tag : {"Header", "Footer"}) {
            xml.writeEmptyElement(tag);
            xml.writeAttribute("x:Margin", "0.3");
        }
        xml.writeEmptyElement("PageMargins");
        xml.writeAttribute("x:Bottom", "0.75");
        xml.writeAttribute("x:Left", "0.7");
        xml.writeAttribute("x:Right", "0.7");
        xml.writeAttribute("x:Top", "0.75");
        xml.writeEndElement();
        xml.writeEndElement();
        xml.writeEndElement();
    };
    int count = 0;
    beginSheet(1);
    while (rows.next()) {
        if (count >= 100000)
            return false;
        if (count && count % 65534 == 0) {
            endSheet();
            beginSheet(2);
        }
        xml.writeStartElement("Row");
        xml.writeAttribute("ss:AutoFitHeight", "1");
        for (int i = 0; i < columns.titles.size(); ++i) {
            const auto value = columns.value(rows, i);
            if (value.size() > 32767)
                return false;
            cell(value, {}, columns.originalLog && (i == 0 || i == 3));
        }
        xml.writeEndElement();
        ++count;
    }
    endSheet();
    xml.writeEndElement();
    xml.writeEndDocument();
    return !rows.lastError().isValid() && !xml.hasError() && output.commit();
}
