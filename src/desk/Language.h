#pragma once

#include <QString>

namespace ui {
void installLanguage();
bool english();
QString text(const QString &source);
// For generated model and band captions only. Never pass a device name or raw report.
QString codedCaption(const QString &value);
} // namespace ui
