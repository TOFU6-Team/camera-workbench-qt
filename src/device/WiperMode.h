#pragma once
#include <QWidget>

class QSpinBox;
class QComboBox;

// Stage changes in the monitor's existing setting editor. Only Apply may
// request a write, through the shared session and confirmation flow.
class WiperMode final : public QWidget {
  public:
    explicit WiperMode(QSpinBox *field);
    static void setAvailable(QSpinBox *field, bool enabled);

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void refresh();
    QSpinBox *raw;
    QComboBox *mode;
    quint64 revision = 0;
};
