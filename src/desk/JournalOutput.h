#pragma once
#include "LogReport.h"
#include <functional>
class QWidget;
class Store;

namespace journal {
enum class Report { LocalLog, Targets, Table };
void completed(QWidget *owner, Store &store, Report report, const QString &path,
               const std::function<bool()> &allowed, const QString &tableName = {});
enum class Output { Print, Pdf, Excel };
void output(QWidget *owner, Store &store, Output mode, bool original,
            const std::function<QSqlQuery(bool count)> &select);
bool allowCount(QWidget *owner, Output mode, qint64 count);
bool legacyExcel(const QString &path, QSqlQuery rows, const LogReport::Columns &columns);
} // namespace journal
