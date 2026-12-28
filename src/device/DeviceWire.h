#pragma once

#include <QJsonObject>
#include <QQueue>
#include <QTcpSocket>
#include <QTimer>

namespace CameraWire {
QString canonical(const QString &address);
QString hex(int code, int width = 2);
QString model(int code);
QString band(int code);
QStringList labels(int model);
QByteArray encode(int code, const QByteArray &payload = {});
QByteArray pelco(int id, int direction, int speed);
// The tunnel address belongs to the head. The inner lens address is a separate nibble.
enum class Lens { ZoomIn, ZoomOut, ZoomStop, FocusIn, FocusOut, FocusStop, Speed };
enum class Preset { Go, Set, Remove };
QByteArray lensCommand(int ptz, int camera, Lens action, int speed = 0);
enum class Pod { Work, Color, Zoom, Ratio, Heading, Pitch };
// The first three use original combo indexes. Ratio and angles are hundredths.
QByteArray podCommand(int ptz, int camera, Pod action, int value, bool reversed = false);
QByteArray wiperCommand(int ptz, bool on);
QByteArray presetCommand(int ptz, Preset action, int number);
QByteArray panoramaHeading(int ptz, int hundredths, bool reversed);
QByteArray scanPosition(int ptz, bool pitch, int hundredths, bool reversed);
QByteArray fromHex(QString text);
QByteArray loginPayload(const QString &ip, const QString &user, const QString &password);
QByteArray example(int code);
QByteArray be16(int value);
int number(const QByteArray &data, int index);
QString pretty(const QJsonObject &report);
QJsonObject inspect(const QByteArray &data);
bool test();

struct Command {
    int code;
    const char *name;
    int length;
};
const QList<Command> &catalog();
QString commandName(int code);

class Session final : public QObject {
    Q_OBJECT
  public:
    explicit Session(QObject *parent = nullptr);
    void start(const QString &ip, quint16 port, const QByteArray &login, bool keep);
    bool request(int code, const QByteArray &payload = {});
    bool control(const QByteArray &data);
    bool ready() const;
    quint16 localPort() const { return socket.localPort(); }
    bool retryable() const { return transientFailure; }
    bool idle() const { return ready() && !current && queue.isEmpty(); }
    void close();
    void cancel();
    void cancelAfterWrite();
    void shutdown();
  signals:
    void response(int code, const QByteArray &data, const QString &issue, const QByteArray &frame);
    void status(int code, const QString &text);
    void online();
    void ended();

  private:
    void finish(bool drain);
    void next();
    void consume();
    void resolve(const QByteArray &data, const QString &issue = {}, const QByteArray &frame = {});
    void fail(const QString &issue, bool transient = false);
    QTcpSocket socket;
    QTimer timeout, heartbeat;
    QByteArray buffer;
    QQueue<QPair<int, QByteArray>> queue;
    int current = 0, missed = 0;
    qsizetype bufferedBeforeRequest = 0;
    bool identified = false, transientFailure = false, protocolFault = false;
    bool active = false, persistent = false, authenticated = false, initialized = false;
};
} // namespace CameraWire
