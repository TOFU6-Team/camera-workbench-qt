#pragma once
#include <QByteArray>
#include <QImage>
#include <QPolygon>
class QWidget;

namespace CameraWire {
// The original editor only creates zone one. Reject unrecognised or multi-zone layouts.
bool singleFence(const QByteArray &reply, QPolygon &points);
bool pickReference(QWidget *parent, const QImage &snapshot, QPoint &reference);
bool pickBox(QWidget *parent, const QImage &snapshot, QList<int> &values);
QByteArray editFence(QWidget *parent, const QString &host, const QImage &snapshot, const QPolygon &existing,
                     QString &change, bool ignore = false);
} // namespace CameraWire
