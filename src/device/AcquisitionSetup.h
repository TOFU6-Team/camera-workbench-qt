#pragma once
#include <QByteArray>
#include <QMap>
#include <QString>
#include <functional>

class QWidget;
namespace CameraWire {
class Session;
struct AcquisitionResult {
    bool sent = false;
    bool ready = false;
    bool ignoreCleared = false;
    QMap<int, QByteArray> readings;
    QString message;
};

// The operator confirmation, the five original commands and their readbacks all
// belong to the same live video and control session.
AcquisitionResult prepareCapture(QWidget *parent, Session &session, const QString &host, int channel,
                                 int address, int &awaiting, const std::function<bool()> &unchanged);
} // namespace CameraWire
