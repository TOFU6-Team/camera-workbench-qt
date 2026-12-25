#pragma once
#include "tofu/FirmwareTransfer.h"
#include <QWidget>
#include "FactoryDefaults.h"
#include <functional>

class QLabel;
class QPushButton;
class QComboBox;
class QProgressBar;

class MainMaintenance final : public QWidget {
  public:
    MainMaintenance();
    struct Session {
        QString ip;
        QByteArray version;
        quint64 generation = 0;
        bool admin = false, ready = false;
    };
    std::function<Session()> session;
    std::function<void()> defaultsApplied;
    std::function<bool(int, const QByteArray &)> request;
    std::function<void(const QString &, bool, bool)> complete;
    void refresh();
    void disconnected();
    void reply(int code, const QByteArray &data, const QString &issue);
    bool online() const { return operation != None && operation != Trial && operation != FactoryTrial; }
    bool factoryActive() const { return operation == Factory; }
    bool expectedFactoryRequest(int code, const QByteArray &data) const;

  private:
    enum Operation { None, Restart, Restore, Update, Trial, Factory, FactoryTrial } operation = None;
    Session active;
    quint64 lastSession = 0;
    int readCode = 0, writeCode = 0;
    bool verifying = false;
    QLabel *info, *status;
    QComboBox *item;
    QProgressBar *progress;
    QPushButton *password, *restart, *restore, *upgrade, *trial, *cancel;
    tofu::FirmwareTransfer transfer;
    bool matches(const Session &before) const;
    void startAction(bool reboot);
    QPushButton *factoryTrial, *factoryStop;
    struct FactoryRun {
        factory::Snapshot snapshot;
        QList<factory::Step> steps;
        int index = 0, waitingFor = 0, sent = 0, checked = 0, acknowledged = 0;
        bool reading = false, stop = false;
        QByteArray payload;
    } run;
    quint64 runId = 0;
    void startFactory(bool simulate);
    void advanceFactory();
    void reviewFactory();
    bool factoryCurrent() const;
    void factoryReply(int code, const QByteArray &data, const QString &error);
    void endFactory(const QString &message);
    void chooseFile(bool simulate);
    void send(int code, const QByteArray &data = {});
    void finish(const QString &text, bool acknowledged = false);
};
