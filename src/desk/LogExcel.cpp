#include "LogReport.h"
#include <QSaveFile>
#include <QSqlError>
#include <QSqlRecord>
#include <QVariant>
#include <QtEndian>
#include <array>

namespace {
QByteArray word(quint16 value) {
    value = qToLittleEndian(value);
    return QByteArray(reinterpret_cast<const char *>(&value), 2);
}
QByteArray dword(quint32 value) {
    value = qToLittleEndian(value);
    return QByteArray(reinterpret_cast<const char *>(&value), 4);
}

// ZIP32, stored entries. Patch local headers after streaming each entry so that
// even a forward-only query can be exported without retaining all rows.
class Archive {
    QSaveFile file;
    QByteArray directory, name;
    quint32 offset = 0, crc = 0;
    int entries = 0;

    bool put(const QByteArray &bytes) {
        return file.pos() + bytes.size() <= 0xffffffffLL && file.write(bytes) == bytes.size();
    }

  public:
    explicit Archive(const QString &path) : file(path) {}
    bool open() { return file.open(QIODevice::WriteOnly); }
    bool start(const QByteArray &path) {
        offset = quint32(file.pos());
        name = path;
        crc = 0xffffffffu;
        return put(QByteArray(30 + name.size(), '\0'));
    }
    bool write(const QByteArray &bytes) {
        static constexpr auto table = [] {
            std::array<quint32, 256> values{};
            for (quint32 i = 0; i < values.size(); ++i) {
                quint32 c = i;
                for (int bit = 0; bit < 8; ++bit)
                    c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
                values[i] = c;
            }
            return values;
        }();
        for (unsigned char b : bytes)
            crc = table[(crc ^ b) & 0xff] ^ (crc >> 8);
        return put(bytes);
    }
    bool finish() {
        const auto end = file.pos();
        const quint32 size = quint32(end - offset - 30 - name.size());
        const QByteArray common = word(20) + word(0) + word(0) + word(0) + word(33) + dword(~crc) +
                                  dword(size) + dword(size) + word(name.size()) + word(0);
        directory += dword(0x02014b50) + word(20) + common + QByteArray(10, '\0') + dword(offset) + name;
        ++entries;
        return file.seek(offset) && put(dword(0x04034b50) + common + name) && file.seek(end);
    }
    bool add(const QByteArray &path, const QByteArray &bytes) {
        return start(path) && write(bytes) && finish();
    }
    bool commit() {
        const auto end = dword(0x06054b50) + dword(0) + word(entries) + word(entries) +
                         dword(directory.size()) + dword(file.pos()) + word(0);
        return put(directory) && put(end) && file.commit();
    }
};

// Preserve literal SpreadsheetML escape sequences and encode XML-forbidden
// characters. User text only ever enters an inline string, never a formula.
QByteArray text(const QString &value) {
    QString out;
    out.reserve(value.size());
    const auto isEscape = [&](qsizetype i) {
        if (i + 6 >= value.size() || value.at(i + 1) != 'x' || value.at(i + 6) != '_')
            return false;
        for (int j = 2; j <= 5; ++j) {
            const auto digit = value.at(i + j).toLower();
            if (!((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f')))
                return false;
        }
        return true;
    };
    for (qsizetype i = 0; i < value.size(); ++i) {
        const ushort c = value.at(i).unicode();
        if (c == '_' && isEscape(i))
            out += "_x005F_";
        else if ((c < 32 && c != '\n' && c != '\t') || c >= 0xfffe)
            out += QString("_x%1_").arg(c, 4, 16, QChar('0'));
        else
            out += value.at(i);
    }
    return out.toHtmlEscaped().toUtf8();
}

bool parts(Archive &zip, bool localLog) {
    return zip.add("[Content_Types].xml",
                   R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="xml" ContentType="application/xml"/>
<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>
<Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>
<Override PartName="/xl/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml"/>
</Types>)") &&
           zip.add("_rels/.rels",
                   R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/>
</Relationships>)") &&
           zip.add("xl/workbook.xml",
                   QByteArray(R"(<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"
 xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">
<sheets><sheet name="%S" sheetId="1" r:id="rId1"/></sheets></workbook>)")
                       .replace("%S", localLog ? "本地日志" : "明细")) &&
           zip.add("xl/_rels/workbook.xml.rels",
                   R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet1.xml"/>
<Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/>
</Relationships>)") &&
           zip.add("xl/styles.xml",
                   R"(<styleSheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
<fonts count="2"><font><sz val="11"/><color rgb="FF24354A"/><name val="Calibri"/></font>
<font><b/><sz val="11"/><color rgb="FFFFFFFF"/><name val="Calibri"/></font></fonts>
<fills count="4"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill>
<fill><patternFill patternType="solid"><fgColor rgb="FF326B93"/><bgColor indexed="64"/></patternFill></fill>
<fill><patternFill patternType="solid"><fgColor rgb="FFEFF5FA"/><bgColor indexed="64"/></patternFill></fill></fills>
<borders count="1"><border><left/><right/><top/><bottom/><diagonal/></border></borders>
<cellStyleXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0"/></cellStyleXfs>
<cellXfs count="3">
<xf numFmtId="49" fontId="0" fillId="0" borderId="0" xfId="0" applyAlignment="1"><alignment vertical="top" wrapText="1"/></xf>
<xf numFmtId="49" fontId="1" fillId="2" borderId="0" xfId="0" applyFont="1" applyFill="1" applyAlignment="1"><alignment vertical="center" horizontal="center"/></xf>
<xf numFmtId="49" fontId="0" fillId="3" borderId="0" xfId="0" applyFill="1" applyAlignment="1"><alignment vertical="top" wrapText="1"/></xf>
</cellXfs><cellStyles count="1"><cellStyle name="Normal" xfId="0" builtinId="0"/></cellStyles>
</styleSheet>)");
}
} // namespace

bool LogReport::excel(const QString &file, QSqlQuery query, const Columns &fields) {
    Archive zip(file);
    const auto &titles = fields.titles;
    const int n = titles.size();
    // SQLite positions a forward-only query at AfterLastRow when the selection is empty.
    if (n < 5 || n > 8 || !query.isActive() || !query.isSelect() ||
        query.record().count() < (fields.originalLog ? 8 : n) || (fields.originalLog && n != 7) ||
        query.isValid() || !zip.open() || !parts(zip, fields.originalLog) ||
        !zip.start("xl/worksheets/sheet1.xml"))
        return false;
    QByteArray data = R"(<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
<sheetViews><sheetView workbookViewId="0"><pane ySplit="1" topLeftCell="A2" activePane="bottomLeft" state="frozen"/>
<selection pane="bottomLeft" activeCell="A2" sqref="A2"/></sheetView></sheetViews>
<sheetFormatPr defaultRowHeight="18"/><cols>)";
    if (fields.targetSheet) {
        data += R"(<col min="1" max="1" width="25" customWidth="1"/>
<col min="2" max="6" width="18" customWidth="1"/>)";
    } else if (fields.originalLog) {
        int at = 0;
        for (int width : {10, 24, 18, 12, 16, 68, 14}) {
            const auto id = QByteArray::number(++at);
            data += "<col min=\"" + id + "\" max=\"" + id + "\" width=\"" + QByteArray::number(width) +
                    "\" customWidth=\"1\"/>";
        }
    } else {
        data +=
            R"(<col min="1" max="1" width="14" customWidth="1"/><col min="2" max="2" width="28" customWidth="1"/>
<col min="3" max="3" width="17" customWidth="1"/><col min="4" max="4" width="25" customWidth="1"/>
<col min="5" max="5" width="86" customWidth="1"/>)";
        if (n > 5)
            data += "<col min=\"6\" max=\"" + QByteArray::number(n) + "\" width=\"18\" customWidth=\"1\"/>";
    }
    data += "</cols><sheetData>";
    int row = 0;
    do {
        if (++row > 1048576)
            return false;
        const auto index = QByteArray::number(row);
        const char style = row == 1 ? '1' : row % 2 ? '2' : '0';
        data += "<row r=\"" + index + (row == 1 ? "\" ht=\"26\" customHeight=\"1\">" : "\">");
        for (int column = 0; column < n; ++column) {
            const QString value = row == 1 ? titles.at(column) : fields.value(query, column);
            if (value.size() > 32767)
                return false;
            data += QByteArray("<c r=\"") + char('A' + column) + index + "\" s=\"" + style +
                    "\" t=\"inlineStr\"><is><t xml:space=\"preserve\">" + text(value) + "</t></is></c>";
        }
        data += "</row>";
        if (data.size() >= 65536) {
            if (!zip.write(data))
                return false;
            data.clear();
        }
    } while (query.next());
    data += QByteArray("</sheetData><autoFilter ref=\"A1:") + char('A' + n - 1) + QByteArray::number(row) +
            "\"/></worksheet>";
    return (fields.expectedRows < 0 || row == fields.expectedRows + 1) && !query.lastError().isValid() &&
           zip.write(data) && zip.finish() && zip.commit();
}
