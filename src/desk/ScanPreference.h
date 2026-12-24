#pragma once
#include <QWidget>

class QCheckBox;
class QPushButton;
class Store;

namespace desk {
// Keep the local availability of the entry separate from the protocol's own
// enable/disable state. The scanner's stop button is outside this container.
class ScanEntry final : public QWidget {
    Q_OBJECT
  public:
    explicit ScanEntry(QPushButton *button);
    void refresh();
    bool allowed() const { return available; }

  signals:
    void availabilityChanged();

  private:
    bool available = true;
};

QCheckBox *scanPreference(Store &store, QWidget *controls);
} // namespace desk
