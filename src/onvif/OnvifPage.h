#pragma once

#include <QWidget>
#include <memory>

class OnvifPage final : public QWidget {
    Q_OBJECT
  public:
    explicit OnvifPage(QWidget *parent = nullptr);
    ~OnvifPage() override;
    void setHost(const QString &ip);
    void setProfileEndpoint(const QString &ip, const QString &endpoint);
    void stopAll();
    void setEndpoint(const QUrl &url);
    static int selfTest();
  signals:
    void streamSelected(const QString &url);

  protected:
    void hideEvent(QHideEvent *event) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
