#pragma once
#include "device/DeviceWire.h"
#include <QTcpSocket>

// On slow runners a 5 s keepalive can precede any control command. Acknowledge
// only a complete, exact heartbeat. Never discard any other command or payload.
inline qint64 controlBytes(QTcpSocket *peer) {
    static const auto pulse = QByteArray::fromHex("eb900000000a030002000f04fa90");
    while (peer->bytesAvailable()) {
        const auto prefix = peer->peek(pulse.size());
        if (prefix.isEmpty() || !pulse.startsWith(prefix))
            break;
        if (prefix.size() < pulse.size())
            return 0;
        peer->read(pulse.size());
        peer->write(CameraWire::encode(0x0A03, QByteArray(1, 0)));
    }
    return peer->bytesAvailable();
}
