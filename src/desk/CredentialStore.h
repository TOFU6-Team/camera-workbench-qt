#pragma once
#include <QString>

namespace vault {
enum class Action { Store, Read, Remove };
bool access(Action mode, const QString &identity, QString &account, QString &secret);
bool supported();
} // namespace vault
