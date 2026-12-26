#pragma once
#include <QString>

// Set once, before constructing any workbench service. Intentionally no path back
// to live mode in this process, including reconnects and delayed callbacks.
namespace isolation {
bool enterSimulation(quint16 devicePort, quint16 dataPort);
bool simulated();
bool controlAllowed(const QString &ip, int port);
bool dataAllowed(const QString &ip, int port);
inline QString notice() { return QStringLiteral("离线演练中，已阻止外部连接。"); }
} // namespace isolation
