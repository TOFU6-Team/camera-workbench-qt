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
    if (!columns.originalLog || columns.titles.size() != 7 || !rows.isActive() || !rows.isSelect() ||
        rows.record().count() < 8 || rows.isValid() || !output.open(QIODevice::WriteOnly))
        return false;
    QXmlStreamWriter xml(&output);
    xml.writeStartDocument();
    xml.writeProcessingInstruction("mso-application", "progid=\"Excel.Sheet\"");
    xml.writeStartElement("Workbook");
    const QString ns = "urn:schemas-microsoft-com:office:spreadsheet";
    xml.writeDefaultNamespace(ns);
    xml.writeNamespace(ns, "ss");
    xml.writeStartElement("Styles");
    for (const QString &id : QStringList{"Title", "Header", "Body"}) {
        xml.writeStartElement("Style");
        xml.writeAttribute("ss:ID", id);
        xml.writeEmptyElement("Alignment");
        xml.writeAttribute("ss:Vertical", "Center");
        xml.writeAttribute("ss:Horizontal", "Center");
        xml.writeAttribute("ss:WrapText", "1");
        if (id != "Body") {
            xml.writeEmptyElement("Font");
            xml.writeAttribute("ss:Bold", "1");
            xml.writeAttribute("ss:Size", id == "Title" ? "14" : "11");
        }
        if (id == "Header") {
            xml.writeEmptyElement("Interior");
            xml.writeAttribute("ss:Color", "#DCDCDC");
            xml.writeAttribute("ss:Pattern", "Solid");
        }
        xml.writeEndElement();
    }
    xml.writeEndElement();
    auto cell = [&](const QString &text, const QString &style) {
        xml.writeStartElement("Cell");
        xml.writeAttribute("ss:StyleID", style);
        if (style == "Title")
            xml.writeAttribute("ss:MergeAcross", "6");
        xml.writeStartElement("Data");
        // No user content is interpolated into XML markup or a Formula attribute.
        xml.writeAttribute("ss:Type", "String");
        xml.writeCharacters(xmlText(text));
        xml.writeEndElement();
        xml.writeEndElement();
    };
    auto beginSheet = [&](int page) {
        xml.writeStartElement("Worksheet");
        xml.writeAttribute("ss:Name", columns.name + (page > 1 ? " " + QString::number(page) : QString()));
        xml.writeStartElement("Table");
        for (int width : {60, 160, 120, 100, 100, 400, 90}) {
            xml.writeEmptyElement("Column");
            xml.writeAttribute("ss:Width", QString::number(width));
        }
        xml.writeStartElement("Row");
        xml.writeAttribute("ss:Height", "26");
        cell(columns.name, "Title");
        xml.writeEndElement();
        xml.writeStartElement("Row");
        for (const QString &title : columns.titles)
            cell(title, "Header");
        xml.writeEndElement();
    };
    auto endSheet = [&] {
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
        for (int i = 0; i < columns.titles.size(); ++i) {
            const auto value = columns.value(rows, i);
            if (value.size() > 32767)
                return false;
            cell(value, "Body");
        }
        xml.writeEndElement();
        ++count;
    }
    endSheet();
    xml.writeEndElement();
    xml.writeEndDocument();
    return !rows.lastError().isValid() && !xml.hasError() && output.commit();
}
