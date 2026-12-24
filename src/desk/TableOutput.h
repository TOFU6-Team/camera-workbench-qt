#pragma once
#include "LogReport.h"
#include <QtWidgets>
class Store;

namespace tableoutput {
using Rows = QList<QStringList>;
struct Table {
    LogReport::Columns fields;
    Rows rows;
};
bool write(QWidget *parent, Store &store, const Table &original, const Table &extended, int mode,
           const std::function<bool()> &permitted);
} // namespace tableoutput
