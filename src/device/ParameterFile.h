#pragma once
#include <QList>
#include <QMap>
#include <QString>

class QWidget;

namespace ParameterFile {
// Only decoded numeric settings are portable. Never serialize a device packet.
using Readings = QMap<int, QByteArray>;
using Groups = QMap<int, QList<int>>;
Groups snapshot(const Readings &cache);
bool applicable(int code, const QByteArray &current, const QList<int> &values);
bool save(const QString &path, const Groups &groups);
Groups load(const QString &path);
Groups select(QWidget *parent, const Readings &cache, const Groups &groups, bool saving);
} // namespace ParameterFile
