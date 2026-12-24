#pragma once
#include <QList>
#include <QMap>
#include <QStringList>

namespace CameraWire {
struct Field {
    QString title;
    int value;
    int low, high;
    QMap<int, QString> choices;
};
struct Setting {
    int writeCode = 0;
    QList<Field> fields;
    QString detail;
    bool writable() const;
};
Setting decode(int query, const QByteArray &payload, int algorithm);
QByteArray pack(int query, const QByteArray &response, const QList<int> &values);
bool testSettings();
} // namespace CameraWire
