#pragma once
#include <QtWidgets>
#include <functional>
#include <memory>
class Store;

// Four physical serial roles. Configuration is persistent, open handles and forwarding are not.
class SerialBridge final : public QWidget {
    Q_OBJECT
  public:
    // Keep the UI, relay queue and stream parser independent of the physical driver.
    struct Transport {
        virtual ~Transport() = default;
        virtual int read(char *data, int capacity) = 0;
        virtual int write(const QByteArray &data) = 0;
    };
    using OpenPort = std::function<std::unique_ptr<Transport>(const QString &, int)>;
    static QString portName(const QString &input);
    SerialBridge(const QList<QComboBox *> &ports, const QList<QComboBox *> &rates, Store &db,
                 QWidget *parent, OpenPort openPort = {});
    ~SerialBridge() override;
    void closePorts();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
