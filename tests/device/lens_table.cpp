#include "device/LensTable.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>

#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "lens table failure at" << __LINE__ << #expr;                                     \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

namespace {
bool write(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
int inspect(const QString &path, bool zoom, const QStringList &keys, const QStringList &codes) {
    auto db = QSqlDatabase::addDatabase("QSQLITE", "lens-read");
    db.setConnectOptions("QSQLITE_OPEN_READONLY");
    db.setDatabaseName(path);
    CHECK(db.open());
    QSqlQuery query(db);
    CHECK(query.exec("PRAGMA integrity_check") && query.next() && query.value(0).toString() == "ok");
    CHECK(query.exec("PRAGMA table_info(lsp_focus)") && query.next());
    CHECK(query.value(1).toString() == "focus" && query.value(2).toString() == (zoom ? "INT" : "TEXT"));
    CHECK(query.value(3).toInt() == 1 && query.value(5).toInt() == 1 && query.next());
    CHECK(query.value(1).toString() == "code" && query.value(2).toString() == "TEXT");
    CHECK(query.value(3).toInt() == 1 && !query.value(5).toInt() && !query.next());
    CHECK(query.exec("select focus,code,typeof(focus),typeof(code) from lsp_focus order by rowid"));
    for (int i = 0; i < keys.size(); ++i) {
        CHECK(query.next());
        CHECK(query.value(0).toString() == keys[i] && query.value(1).toString() == codes[i]);
        CHECK(query.value(2).toString() == (zoom ? "integer" : "text") &&
              query.value(3).toString() == "text");
    }
    CHECK(!query.next());
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir root;
    CHECK(root.isValid());
    const auto input = root.filePath("倍率表.txt");
    const auto output = root.filePath("倍率表.db");
    const auto originalConnections = QSqlDatabase::connectionNames();
    const QStringList names{"可见光焦距", "红外焦距", "激光焦距", "可见光聚焦", "红外聚焦"};
    CHECK(LensTable::types() == names);
    int rows = -1;
    for (int type = 0; type < 5; ++type) {
        const bool zoom = type < 3;
        QByteArray content("\xef\xbb\xbf");
        if (zoom)
            content +=
                type == 2 ? "1=FF\n2=0a\n10=0 1" : " 01 = 00 0A\r\n[section]\r\n\r\n2=00\t0a\n10=0x00fF";
        else
            content += "0A=00 10\na=12 34 56\n  10 = 0'1";
        CHECK(write(input, content));
        CHECK(LensTable::validate(input, type, rows).isEmpty() && rows == 3 && !QFileInfo::exists(output));
        CHECK(LensTable::convert(input, type, output, rows).isEmpty() && rows == 3);
        CHECK(read(input) == content && read(output).startsWith("SQLite format 3"));
        const QStringList keys = zoom ? QStringList{"10", "20", "100"} : QStringList{"0A", "a", "10"};
        const QStringList codes = !zoom       ? QStringList{"0010", "123456", "0'1"}
                                  : type == 2 ? QStringList{"FF", "0a", "01"}
                                              : QStringList{"000A", "000a", "0x00fF"};
        CHECK(!inspect(output, zoom, keys, codes));
        QSqlDatabase::removeDatabase("lens-read");
        const auto database = read(output);
        CHECK(!LensTable::convert(input, type, output, rows).isEmpty() && !rows && read(output) == database);
        CHECK(!LensTable::convert(input, type, input, rows).isEmpty() && !rows && read(input) == content);
        CHECK(QFile::remove(output));
    }
    struct Bad {
        int type;
        int line;
        QByteArray data;
    };
    const QList<Bad> errors{{0, 4, "[section]\n1=FF\n\n2=0A"},
                            {1, 2, "01=AB\n02=10"},
                            {2, 2, "2=AB\n1=CD"},
                            {2, 2, "1=AB\n01=CD"},
                            {3, 2, "0A=01\n09=00"},
                            {4, 2, "AB=a\nAB=b"},
                            {0, 1, "1=xx"},
                            {0, 1, "1=   "},
                            {1, 1, "214748365=00"},
                            {3, 1, "G=FB"},
                            {0, 1, "=03"},
                            {3, 1, "A="},
                            {0, 1, QByteArray("1=A\0B", 5)},
                            {0, 0, "[section]\n \n"},
                            {-1, 0, "1=1"},
                            {5, 0, "1=1"}};
    for (const auto &test : errors) {
        CHECK(write(input, test.data));
        const auto expected = LensTable::validate(input, test.type, rows);
        CHECK(!expected.isEmpty() && !rows);
        CHECK(!test.line || expected.contains(QString("第 %1 行").arg(test.line)));
        CHECK(LensTable::convert(input, test.type, output, rows) == expected && !rows);
        CHECK(read(input) == test.data && !QFileInfo::exists(output));
    }
    CHECK(write(input, "1=01"));
    CHECK(!LensTable::convert(input, 0, root.filePath("missing/out.db"), rows).isEmpty() && !rows);
    CHECK(!LensTable::validate(root.filePath("missing.txt"), 1, rows).isEmpty() && !rows);
    CHECK(QDir(root.path()).entryList(QDir::Files | QDir::Hidden).size() == 1);
    CHECK(QSqlDatabase::connectionNames() == originalConnections);
    qInfo()
        << "PASS 5 original lens types, database schema and values, malformed rows, no overwrite and cleanup";
    return 0;
}
