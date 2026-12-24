#pragma once
#include "Store.h"

// Original comma-delimited device tables. No file, database, or network operations.
// For a single kind (IPC, NVR or GSS), present describe() before conversion.
// Only commit a successful decode through Store::importProfiles after confirmation.
namespace FleetCsv {
QStringList columns(const QString &kind);
QString describe(const QString &kind);
// A non-empty result is a user-facing error. In that case out is always empty.
QString decode(const QByteArray &bytes, const QString &kind, QJsonArray &out);
QString encode(const QList<Profile> &rows, const QString &kind, QByteArray &out);
} // namespace FleetCsv
