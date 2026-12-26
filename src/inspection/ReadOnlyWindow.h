#pragma once
#include "ReadOnlyProbe.h"
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;

class ReadOnlyWindow final : public QWidget {
    Q_OBJECT
  public:
    explicit ReadOnlyWindow(QWidget *parent = nullptr);
    explicit ReadOnlyWindow(quint16 loopbackPort, QWidget *parent = nullptr);

  protected:
    void closeEvent(QCloseEvent *event) override;

  private:
    ReadOnlyWindow(std::optional<quint16> loopbackPort, QWidget *parent);
    void refresh();
    void exportSummary();

    ReadOnlyProbe probe;
    QLineEdit *address;
    QPushButton *start, *cancel, *save;
    QLabel *status;
    QList<QLabel *> readings;
};
