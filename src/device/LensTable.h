#pragma once

#include <QStringList>

namespace LensTable {
// type is the zero-based index in types(). A nonempty result is an error, rows is zero on failure.
QStringList types();
QString validate(const QString &input, int type, int &rows);
QString convert(const QString &input, int type, const QString &output, int &rows);
} // namespace LensTable
