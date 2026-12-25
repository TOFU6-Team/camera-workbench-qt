#pragma once

#include <QWidget>
#include <memory>
#include <functional>

class OnvifPage final : public QWidget {
    Q_OBJECT
  public:
    explicit OnvifPage(QWidget *parent = nullptr);
    ~OnvifPage() override;
    void setHost(const QString &ip);
    void setProfileEndpoint(const QString &ip, const QString &endpoint);
    void stopAll();
    void checkSubscription(const QString &removedName = {});
    void setEndpoint(const QUrl &url);
    static int selfTest();
    std::function<QString(const QUrl &)> eventDevice;

  signals:
    void eventAlarm(bool active);
    void eventReceived(const QString &name, const QString &ip, const QString &state, bool active);
    void streamSelected(const QString &url);

  protected:
    void hideEvent(QHideEvent *event) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
