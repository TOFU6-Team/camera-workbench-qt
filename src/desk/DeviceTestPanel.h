#pragma once
#include <QList>
#include <QStringList>
#include <QWidget>

class Store;
class QLabel;
class QPushButton;
class QProgressBar;
class QTableWidget;

// A session-local checklist. No transport, authentication or device commands.
class DeviceTestPanel final : public QWidget {
    Q_OBJECT
  public:
    explicit DeviceTestPanel(Store &store, QWidget *parent = nullptr);

  private:
    struct Device {
        int id;
        QString name, address, kind;
        bool enabled;
        bool matches(const Device &other) const;
    };
    enum class Verdict { Pass, Fail, Unknown };
    struct Run {
        Device device;
        QList<Verdict> answers;
        bool stopped = false;
    };

    Store &store;
    QList<Device> devices;
    QList<Run> runs;
    QStringList steps;
    bool recording = false;
    QTableWidget *deviceList, *items, *summary, *log;
    QPushButton *refresh, *start, *stop, *pass, *fail, *unknown;
    QProgressBar *progress;
    QLabel *status;

    const Device *selection() const;
    const Run *latest() const;
    void reload();
    void updateView();
    void begin();
    void mark(Verdict answer);
    void halt(const QString &reason);
    void updateSummary();
    void appendLog(const QString &step, const QString &result);
    static QString caption(Verdict answer);
};
