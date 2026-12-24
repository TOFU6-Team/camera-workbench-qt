#pragma once
#include <QMainWindow>
#include "Store.h"

class Workbench final : public QMainWindow {
    Q_OBJECT
  public:
    Workbench(Store &s, int initial, bool checking = false);
    bool check(const QString &dir);

  protected:
    void closeEvent(QCloseEvent *event) override;

  private:
    class DevicePage *device;
    class TofuPage *tofu;
    class VideoPage *video;
    class OnvifPage *onvif;
    class LocalAIPage *localAI;
    class Fleet *fleet;
    class Atlas *atlas;
    class Journal *events, *logs;
    class QStackedWidget *stack;
    class QListWidget *navigation;
    class QLabel *caption, *session;
    class QCheckBox *link;
    Store &store;
    Profile current;
    QString authenticatedHost;
    bool joined = false, checking;
    void route(const Profile &item, int action);
    void setPage(int index);
    void stop();
};
