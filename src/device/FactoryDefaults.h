#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>

namespace factory {
struct Step {
    QString label;
    int write;
    QByteArray data;
    int read = 0;
    int delayAfter = 0;
};

using Snapshot = QHash<int, QByteArray>;
const QList<int> &queries();
QByteArray readBody(int code);
bool validValue(int code, const QByteArray &data);
QList<Step> plan(const Snapshot &before);
QByteArray expected(const Step &step);
bool matches(const Step &step, const QByteArray &reply);
Snapshot example();
} // namespace factory
