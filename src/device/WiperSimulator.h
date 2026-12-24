#pragma once
#include <QDialog>

// A self-contained virtual controller. It never receives a camera session or endpoint.
class WiperSimulator final : public QDialog {
    Q_OBJECT
  public:
    explicit WiperSimulator(QWidget *parent = nullptr);
    ~WiperSimulator() override;

  signals:
    void exchanged(const QByteArray &request, const QByteArray &reply, qint64 elapsed);

  protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *object, QEvent *event) override;

  private:
    struct Impl;
    Impl *d = nullptr;
};
