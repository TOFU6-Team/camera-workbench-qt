#pragma once
#include <QSqlQuery>
#include <QString>
#include <QStringList>
class QPagedPaintDevice;
namespace LogReport {
struct Columns {
    QString name = "操作日志";
    QStringList titles = {"ID", "本机时间", "模块", "来源", "日志内容"};
};
bool excel(const QString &file, QSqlQuery query, const Columns &columns = {});
bool pdf(const QString &file, QSqlQuery query, const Columns &columns = {});
bool render(QPagedPaintDevice &device, QSqlQuery query, const Columns &columns = {});
} // namespace LogReport
