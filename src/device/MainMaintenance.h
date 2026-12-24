#pragma once
#include "tofu/FirmwareTransfer.h"
#include <QWidget>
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
    std::function<bool(int, const QByteArray &)> request;
    std::function<void(const QString &, bool, bool)> complete;
    void refresh();
    void disconnected();
    void reply(int code, const QByteArray &data, const QString &issue);
    bool online() const { return operation != None && operation != Trial; }

  private:
    enum Operation { None, Restart, Restore, Update, Trial } operation = None;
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
    void chooseFile(bool simulate);
    void send(int code, const QByteArray &data = {});
    void finish(const QString &text, bool acknowledged = false);
};
