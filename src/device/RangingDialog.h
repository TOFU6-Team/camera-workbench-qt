#pragma once
#include <QDialog>
#include <memory>

class RangingDialog final : public QDialog {
    Q_OBJECT
  public:
    RangingDialog(const QString &cameraIp, const QString &rangingIp, QWidget *parent = nullptr);
    ~RangingDialog() override;

  protected:
    void hideEvent(QHideEvent *event) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
