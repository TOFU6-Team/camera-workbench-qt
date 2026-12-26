#pragma once

#include <QJsonObject>
#include <QTcpSocket>
#include <QTimer>
#include <optional>

// A one-shot, unauthenticated reader. No workbench session, arbitrary command,
// payload, login, keepalive, proxy, discovery or retry API.
class ReadOnlyProbe final : public QObject {
    Q_OBJECT
  public:
    explicit ReadOnlyProbe(std::optional<quint16> loopbackPort = std::nullopt);
    ~ReadOnlyProbe() override;

    enum class State { Idle, Connecting, Version, Model, Complete, Cancelled, Timeout, Failed, Invalid, Denied };
    State state() const { return current; }
    bool running() const;
    bool accepts(const QString &ip) const;
    bool start(const QString &ip);
    void cancel();
    void clear();

    QStringList versions() const { return fields; }
    int combination() const { return value; }
    int denialCode() const { return denied; }
    QJsonObject summary() const;

  signals:
    void changed();

  private:
    void reset();
    void sendQuery(State step);
    void consume();
    void finish(State outcome);

    const std::optional<quint16> localPort;
    QTcpSocket socket;
    QTimer deadline;
    State current = State::Idle;
    QByteArray buffer;
    qsizetype stale = 0, received = 0;
    QStringList fields;
    int value = -1, denied = -1, requests = 0;
    QString when;
};
