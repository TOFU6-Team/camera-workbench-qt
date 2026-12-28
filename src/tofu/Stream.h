#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QMap>
#include <QPolygonF>
#include <functional>

namespace tofu {

struct Target {
    QRect bounds;
    int label = -1;
    bool tracked = false;
    bool lost = false;
    QPolygonF history;
};

struct Frame {
    QString id, name, path, note;
    QSize size;
    QByteArray jpeg;
    QList<Target> targets;
    bool hasInfo = false;
    quint64 sequence = 0;
    QElapsedTimer receivedAt; // Live frames only. Decoding a cached frame must not renew its age.
};

QByteArray request(int type, const QJsonObject &json = {});
bool parseInfo(const QJsonObject &obj, QList<Target> &targets);
bool inside(const QSize &size, const QList<Target> &targets);
QSize imageSize(const QByteArray &jpeg);
QImage preview(const Frame &frame);
enum class TxtFormat { WithClass, TvmsCoordinates };
QByteArray annotations(const Frame &frame, TxtFormat format = TxtFormat::WithClass);
QByteArray csv(const QList<Frame> &frames);
bool writeFile(const QString &path, const QByteArray &data, bool newOnly = true);
QList<Frame> openFolder(const QString &path);

// Incremental TCP decoder. The same parser is used by live and offline input.
class Decoder {
  public:
    std::function<void(const QString &, const QByteArray &)> picture;
    std::function<void(const QString &, const QJsonObject &)> message;
    std::function<void(const QByteArray &)> snapshot;
    std::function<void(int)> ack;
    std::function<void(int, const QJsonObject &)> control;
    bool feed(const QByteArray &chunk);
    bool complete() const { return buffer.isEmpty() && pictures.isEmpty(); }
    // Ignore a frame already in progress when the user issued a new request.
    quint64 nextFreshPacket() const { return packets + (buffer.isEmpty() ? 0 : 1); }
    quint64 packets = 0;
    QString error;

  private:
    struct Part {
        quint32 offset;
        QByteArray payload;
    };
    struct Assembly {
        quint32 length = 0;
        int count = 0;
        QMap<int, Part> pieces;
        qint64 actual = 0;
    };
    QMap<quint64, Assembly> pictures;
    QList<QPair<quint64, QByteArray>> recentImages;
    QByteArray buffer;
    qint64 held = 0;
    int heldPieces = 0;
    bool consumePart(const char *packet, int length);
    bool consumeJson(int type, const QByteArray &data);
    bool fail(const QString &text) {
        error = text;
        return false;
    }
};

} // namespace tofu
