#pragma once
#include <QtWidgets>
#include <functional>
class Store;

class CaptureInput final : public QGroupBox {
    Q_OBJECT
  public:
    CaptureInput(Store &store, std::function<QImage(int)> source, bool testing, QWidget *parent);
    ~CaptureInput() override;
    void stop();

  private:
    struct Controller;
    std::unique_ptr<Controller> d;
};
