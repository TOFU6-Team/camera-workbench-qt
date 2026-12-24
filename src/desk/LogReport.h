#pragma once
#include <QSqlQuery>
#include <QString>
class QPagedPaintDevice;
namespace LogReport {
bool excel(const QString &file, QSqlQuery query);
bool pdf(const QString &file, QSqlQuery query);
bool render(QPagedPaintDevice &device, QSqlQuery query);
} // namespace LogReport
