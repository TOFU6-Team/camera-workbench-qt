#pragma once
#include "tofu/FirmwareTransfer.h"
#include <QTemporaryDir>
#include <QWidget>
#include <memory>

class QComboBox;
class QPushButton;
class QProgressBar;
class QLabel;
class QTableWidget;

class LensTablePage final : public QWidget {
    Q_OBJECT
  public:
    LensTablePage();
    void setSession(const QString &ip, const QByteArray &version, bool ready);
    void sessionEnded();
    void result(int code, const QString &issue);
    bool sending() const { return online && transfer.active(); }

  signals:
    void request(const QString &host, int code, const QByteArray &payload);
    void complete(const QString &message);

  private:
    void pick();
    void clearFile();
    void buttons();
    void start(bool simulate);
    void preview();
    QComboBox *kind, *local;
    QPushButton *choose, *test, *update, *cancel;
    QProgressBar *progress;
    QLabel *file, *address, *status;
    QTableWidget *sample;
    QString host, fw, chosen, preparedFor;
    int block = 0, preparedKind = 0, rows = 0;
    bool idle = false, online = false;
    quint64 revision = 0;
    std::unique_ptr<QTemporaryDir> scratch;
    tofu::FirmwareTransfer::File payload;
    tofu::FirmwareTransfer transfer;
};
