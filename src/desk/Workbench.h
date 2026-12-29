#pragma once
#include <QtWidgets>
#include <optional>
#include "Access.h"
#include "AlarmClip.h"

class AlarmQueue;
class Workbench final : public QMainWindow {
    Q_OBJECT
  public:
    Workbench(Store &s, int initial, bool checking = false);
    ~Workbench() override;
    bool check(const QString &dir);
    bool attachSimulation(class SimDevice &server);

  protected:
    void closeEvent(QCloseEvent *event) override;

  private:
    class DevicePage *device;
    QPointer<class SimDevice> practiceServer;
    QPointer<class DeviceTestPanel> testPanel;
    int practiceProfileId = 0;
    class TofuPage *tofu;
    class VideoPage *video;
    class OnvifPage *onvif;
    class LocalAIPage *localAI;
    class Fleet *fleet;
    class Atlas *atlas;
    class Journal *events = nullptr, *logs = nullptr;
    void ensureAuxiliaryPage(int index);
    QStackedWidget *stack;
    QWidget *mast, *side, *monitor, *devices, *controls;
    QTreeWidget *tree;
    QLineEdit *search;
    QTableWidget *messages, *alerts;
    QLabel *session;
    QCheckBox *link;
    QPushButton *analyze;
    QPushButton *returnFrom48 = nullptr;
    QMap<int, QToolButton *> headings, sections;
    Store &store;
    Profile current;
    QString authenticatedHost;
    bool joined = false, checking, immersive = false, previousFull = false;
    QTimer retry;
    bool restarting = false;
    int attempts = 0, page = -1, pairedChannel = 0;
    Access active;
    struct Restart {
        Access plan;
        int channel;
        bool prompt;
    };
    std::optional<Restart> restart;
    std::optional<bool> restoreRetry;
    bool viaMonitor = false, monitorSession = false;
    void bindDeviceActions();
    void abortRestart();
    void reconnectAfterRestart(const QString &ip, int dataPort);
    void detachChannel(int channel);
    QMap<int, Access> linkedChannels;
    void requestTofuPair(const QString &ip, int controlPort, int dataPort);
    void bindServices(const Access &a);
    QWidget *buildDevices();
    QWidget *buildPreferences();
    QWidget *buildSerial();
    QList<QShortcut *> navigation;
    class MonitorKeys *monitorKeys = nullptr;
    int messageLimit = 100, alarmLimit = 100;
    int tipMs = 5000, alarmGap = -1;
    QElapsedTimer lastAlarm, lastUpload;
    QString lastUploadSource;
    void monitorPreferences(QFormLayout *form);
    void editShortcuts();
    void databaseSettings();
    QWidget *extraClock, *primaryBar;
    QTimer *alarmRepeat;
    int alarmSoundsLeft = 0;
    desk::AlarmClip alarmClip;
    bool eventAlarmPlaying = false;
    void signalAlarm(bool fromOnvif = false);
    AlarmQueue *alarmQueue = nullptr;
    void openAlarmRow(int row);
    void bindAlarmSources();
    void handleAlarm(const QString &ip, int dataPort, const QByteArray &jpeg);
    QLabel *subtitle;
    int lastOptions = 10;
    void renderProfiles();
    void report(const QString &text, bool alarm = false);
    void route(const Profile &item, int action);
    void setPage(int index);
    void setImmersive(bool on);
    void stop();
    void enroll(Profile p = {}, bool edit = true, int stream = -1, bool fromTree = false);
    void connectPlan(const Access &a);
    void dial();
    void openData(const QString &ip, bool authorized);
    void unbind();
    void cancelAccess();
    int eventChannel(const QString &ip, int dataPort = 0) const;
    void displayTarget();
    bool selectedControlReady() const;
#ifdef Q_OS_WIN
    QPointer<QDialog> monitorSettings;
    void showMonitorSettings();
    void closeMonitorSettings();
#endif
    void lookup();
};
