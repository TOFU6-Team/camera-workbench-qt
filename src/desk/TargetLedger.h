#pragma once
#include <QDate>
#include <QString>
#include <functional>
#include "tofu/TargetHistory.h"
class Store;

namespace desk::targets {
// Used by both the screen and the six-column report. Raw messages keep their own totals.
QString reportSource();
QString synchronize(QWidget *dialog, Store &store, const QString &ip, int port, int channel,
                    const tofu::TargetHistory::Days &days, const std::function<bool()> &valid, bool &applied);
QString erase(QWidget *parent, Store &store, bool all, QDate day, const QString &source, int channel,
              const std::function<bool()> &valid);
} // namespace desk::targets
