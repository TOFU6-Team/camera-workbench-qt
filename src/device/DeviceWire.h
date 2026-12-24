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
    bool retryable() const { return transientFailure; }
    bool idle() const { return ready() && !current && queue.isEmpty(); }
    void close();
    void cancel();
    void shutdown();
  signals:
    void response(int code, const QByteArray &data, const QString &issue, const QByteArray &frame);
    void status(int code, const QString &text);
    void online();
    void ended();

  private:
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
