#pragma once
#include <QDate>
#include <QSqlQuery>
#include <functional>

class Store;
class QWidget;

namespace desk {
QString targetName(int index);
void outputTargetSheet(QWidget *owner, Store &store, int mode, QDate from, QDate until, bool compare,
                       const std::function<QSqlQuery()> &select, const std::function<bool()> &unchanged);
} // namespace desk
