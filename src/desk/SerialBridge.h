#pragma once
#include <QtWidgets>
class Store;

// Four physical serial roles. Configuration is persistent, open handles and forwarding are not.
class SerialBridge final : public QWidget {
    Q_OBJECT
  public:
    SerialBridge(const QList<QComboBox *> &ports, const QList<QComboBox *> &rates, Store &db,
                 QWidget *parent);
    ~SerialBridge() override;
    void closePorts();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
