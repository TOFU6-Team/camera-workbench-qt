#pragma once
#include <QImage>
#include <QSqlQuery>
#include <QString>
#include <QStringList>
#include <functional>
class QPagedPaintDevice;
namespace LogReport {
struct Columns {
    QString name = "操作日志";
    QStringList titles = {"ID", "本机时间", "模块", "来源", "日志内容"};
    bool originalLog = false;
    bool targetSheet = false;
    int expectedRows = -1;
    // Optional chart page accumulated from exactly the rows being printed.
    std::function<void(const QSqlQuery &)> collect = {};
    std::function<QImage()> appendix = {};
    QList<int> tableWidths = {}; // Original column proportions for device and operator output.
    QString value(const QSqlQuery &query, int column) const;
};
bool excel(const QString &file, QSqlQuery query, const Columns &columns = {});
bool pdf(const QString &file, QSqlQuery query, const Columns &columns = {});
bool render(QPagedPaintDevice &device, QSqlQuery query, const Columns &columns = {},
            const QList<QStringList> *snapshot = nullptr);
} // namespace LogReport
