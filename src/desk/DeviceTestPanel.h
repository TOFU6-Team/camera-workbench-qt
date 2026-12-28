#pragma once
#include <QList>
#include <QStringList>
#include <QWidget>
#include <functional>

class Store;
class QLabel;
class QPushButton;
class QProgressBar;
class QTableWidget;
class QHBoxLayout;
class SimDevice;
class MotionCheck;

// Session-local checklist. Only the isolated practice window can attach a runner.
class DeviceTestPanel final : public QWidget {
    Q_OBJECT
  public:
    explicit DeviceTestPanel(Store &store, QWidget *parent = nullptr);
    void enablePractice(SimDevice &server, int profileId, std::function<bool()> available);
    void stopPractice();

  protected:
    void hideEvent(QHideEvent *event) override;

  private:
    struct Device {
        int id;
        QString name, address, kind;
        bool enabled;
        int control, data;
        bool matches(const Device &other) const;
    };
    enum class Verdict { Pass, Fail, Unknown };
    struct Run {
        Device device;
        QList<Verdict> answers;
        bool stopped = false;
        bool practice = false;
        QString reason;
    };

    Store &store;
    QList<Device> devices;
    QList<Run> runs;
    QStringList steps;
    bool recording = false;
    QTableWidget *deviceList, *items, *summary, *log;
    QPushButton *refresh, *start, *stop, *pass, *fail, *unknown;
    QProgressBar *progress;
    QHBoxLayout *controls;
    QLabel *status;
    QLabel *notice;
    QPushButton *automatic = nullptr;
    MotionCheck *check = nullptr;
    std::function<bool()> canTest;

    const Device *selection() const;
    const Run *latest() const;
    int stepCount(bool practice) const;
    void reload();
    void updateView();
    void begin(bool practice);
    void mark(Verdict answer, const QString &detail = {});
    void halt(const QString &reason);
    void updateSummary();
    void appendLog(const QString &step, const QString &result);
    static QString caption(Verdict answer);
};
