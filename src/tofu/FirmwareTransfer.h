#pragma once

#include <QDateTime>
#include <QHostAddress>
#include <QObject>
#include <memory>

namespace tofu {
// The test receiver and an authenticated remote device use the same block
// sender. Neither a path nor file contents is ever sent over the control link.
class FirmwareTransfer final : public QObject {
    Q_OBJECT
  public:
    struct File {
        QString path;
        qint64 size;
        QDateTime modified;
        // 0 denotes the existing .dev flow. Lens table kinds are numbered 1–5.
        int tableKind = 0;
        int blockSize = 1024;
    };
    explicit FirmwareTransfer(QObject *parent = nullptr);
    ~FirmwareTransfer() override;
    static QString check(const File &file);
    static QStringList interfaces(const QString &target);
    void simulate(const File &file);
    void start(const File &file, const QString &target, const QString &local);
    void result(int code, const QString &issue);
    void cancel(const QString &issue);
    bool active() const;
    bool awaitingInstall() const;

  signals:
    void command(int code, const QByteArray &payload);
    void progress(int percent);
    void finished(const QString &issue, qint64 size, int blocks, const QByteArray &sha256);

  private:
    struct Run;
    std::unique_ptr<Run> run;
    void finish(const QString &issue);
};
} // namespace tofu
