#include "LensTable.h"
#include "desk/Language.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryFile>
#include <QUuid>
#include <limits>

namespace LensTable {
QStringList types() {
    return {"可见光焦距", "红外焦距", "激光焦距", "可见光聚焦", "红外聚焦"};
}

namespace {
struct Row {
    int line;
    QVariant key;
    QString code;
};

QString at(int line, const QString &message) {
    return ui::text("第 %1 行，%2").arg(line).arg(ui::text(message));
}

QString parse(const QString &input, int type, QList<Row> &entries) {
    if (type < 0 || type >= types().size())
        return "请选择倍率表类型";
    QFile file(input);
    if (!QFileInfo(input).isFile() || !file.open(QIODevice::ReadOnly))
        return "无法读取倍率表文件";
    const bool zoom = type < 3;
    QSet<QString> keys;
    int previousKey = -1, previousCode = -1, line = 0;
    while (!file.atEnd()) {
        ++line;
        const auto raw = file.readLine();
        if (file.error() != QFile::NoError)
            return at(line, "读取倍率表失败");
        if (raw.contains('\0'))
            return at(line, "不是有效的文本文件");
        // The original accepts section labels, comments and empty lines without a key/value separator.
        const auto text = QString::fromUtf8(raw);
        const auto equal = text.indexOf('=');
        if (equal < 0)
            continue;
        const auto key = text.left(equal).simplified();
        const auto code = text.mid(equal + 1).simplified().remove(' ');
        if (key.isEmpty() || code.isEmpty())
            return at(line, "等号两侧均需填写内容");
        if (text.contains(QChar::ReplacementCharacter))
            return at(line, "请使用 UTF-8 或 ASCII 文本");
        bool ok = false;
        const int number = key.toInt(&ok, zoom ? 10 : 16);
        if (!ok || number < 0)
            return at(line, zoom ? "焦距必须为非负十进制整数" : "聚焦键必须为非负十六进制整数");
        if (zoom && number > std::numeric_limits<int>::max() / 10)
            return at(line, "焦距乘以 10 后超出整数范围");
        if (number < previousKey)
            return at(line, zoom ? "焦距不能递减" : "聚焦键按十六进制数值不能递减");
        // Zoom uses INT focus = 10 * key. Focus has a TEXT primary key, so '0A' and 'A' differ.
        const auto focus = zoom ? QVariant(number * 10) : QVariant(key);
        if (keys.contains(focus.toString()))
            return at(line, "主键重复");
        if (zoom) {
            const int value = code.toInt(&ok, 16);
            if (!ok || value < 0)
                return at(line, "焦距代码必须为非负十六进制整数");
            if (type < 2 && value < previousCode)
                return at(line, "可见光或红外焦距代码按十六进制数值不能递减");
            previousCode = value;
        }
        keys.insert(focus.toString());
        previousKey = number;
        entries.append(Row{line, focus, code});
    }
    if (entries.isEmpty())
        return "没有可转换的数据，请检查是否包含“键=代码”";
    return {};
}

QString writeTable(QSqlDatabase &db, const QList<Row> &entries, bool zoom) {
    if (!db.open() || !db.transaction())
        return ui::text("无法创建倍率表数据库，") + db.lastError().text();
    QSqlQuery query(db);
    const auto schema = zoom ? "create table lsp_focus(focus INT PRIMARY KEY NOT NULL, code  TEXT NOT NULL)"
                             : "create table lsp_focus(focus TEXT PRIMARY KEY NOT NULL, code  TEXT NOT NULL)";
    if (!query.exec(schema) || !query.prepare("insert into lsp_focus(focus,code) values(?,?)"))
        return ui::text("创建倍率表失败，") + query.lastError().text();
    for (const auto &entry : entries) {
        query.bindValue(0, entry.key);
        query.bindValue(1, entry.code);
        if (!query.exec())
            return at(entry.line, ui::text("写入失败，") + query.lastError().text());
    }
    query.finish();
    if (!db.commit())
        return ui::text("提交倍率表失败，") + db.lastError().text();
    return {};
}
} // namespace

QString validate(const QString &input, int type, int &rows) {
    rows = 0;
    QList<Row> entries;
    const auto error = parse(input, type, entries);
    if (error.isEmpty())
        rows = int(entries.size());
    return error;
}

QString convert(const QString &input, int type, const QString &output, int &rows) {
    rows = 0;
    const QFileInfo target(output);
    if (output.trimmed().isEmpty() || target.exists() || target.isSymLink())
        return "请选择新数据库文件，不能覆盖输入文件或已有文件";
    if (!target.absoluteDir().exists())
        return "输出目录不存在";
    QList<Row> entries;
    const auto error = parse(input, type, entries);
    if (!error.isEmpty())
        return error;

    // SQLite must never open the requested destination. Publish the committed
    // database only after all query and database handles have been released.
    QTemporaryFile temp(target.absoluteDir().filePath(".lens-XXXXXX"));
    if (!temp.open())
        return ui::text("不能在输出目录创建临时文件，") + temp.errorString();
    const auto path = temp.fileName();
    temp.close();
    const auto connection = QUuid::createUuid().toString();
    QString result;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
        db.setDatabaseName(path);
        result = writeTable(db, entries, type < 3);
        if (!result.isEmpty() && db.isOpen())
            db.rollback();
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
    if (!result.isEmpty())
        return result;
    if (!temp.rename(target.absoluteFilePath()))
        return ui::text("保存数据库失败，") + temp.errorString();
    temp.setAutoRemove(false);
    rows = int(entries.size());
    return {};
}
} // namespace LensTable
