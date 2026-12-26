#include "Isolation.h"

namespace {
quint16 control = 0, data = 0;
}

bool isolation::enterSimulation(quint16 devicePort, quint16 dataPort) {
    if (simulated() || !devicePort || !dataPort || devicePort == dataPort)
        return false;
    control = devicePort;
    data = dataPort;
    return true;
}
bool isolation::simulated() { return control != 0; }
bool isolation::controlAllowed(const QString &ip, int port) {
    return !simulated() || (ip == "127.0.0.1" && port == control);
}
bool isolation::dataAllowed(const QString &ip, int port) {
    return !simulated() || (ip == "127.0.0.1" && port == data);
}
