#pragma once
#include "LogReport.h"
#include <QtWidgets>
#include <QtSql>
namespace tableoutput {
using Rows = QList<QStringList>;
bool write(QWidget *parent, QSqlDatabase db, const LogReport::Columns &fields, const Rows &rows, int mode,
           const QString &destination = {});
} // namespace tableoutput
