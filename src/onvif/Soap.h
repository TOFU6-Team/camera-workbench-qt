#pragma once
#include <QList>
#include <QMap>
#include <QString>
#include <QUrl>

namespace onvif {
enum class Method { Device, Capabilities, Profiles, Stream, EventCapabilities, Subscribe, Pull };
struct Profile {
    QString name, token, codec, width, height, rate, bitrate;
    bool video = false, audio = false;
};
struct Response {
    QMap<QString, QString> info;
    QList<Profile> profiles;
    QString endpoint, stream, error;
    QList<QPair<QString, bool>> events;
    // Difference on the device clock. Absent times use the requested duration.
    qint64 leaseMs = -1;
};

QString action(Method method);
QByteArray envelope(Method method, const QString &username, const QString &password,
                    const QString &profile = {}, int pullSeconds = 60);
Response parse(Method method, const QByteArray &data);
bool permitted(const QUrl &device, const QUrl &other, bool video, bool allowPort);
} // namespace onvif
