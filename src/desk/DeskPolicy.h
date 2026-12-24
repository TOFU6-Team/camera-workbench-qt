#pragma once
#include <QtWidgets>
class Store;
namespace desk {
void loginPreference(QFormLayout *form, bool testing, const QString &testRoot);
void retentionPreference(QFormLayout *form, Store &store, bool testing);
QString classLabel(int id);
class IdleMonitor final : public QObject {
  public:
    IdleMonitor(QWidget *window, QSpinBox *seconds, std::function<void()> enter);

  private:
    bool eventFilter(QObject *, QEvent *) override;
    QTimer deadline;
    QWidget *root;
    QSpinBox *limit;
    void reset();
};
} // namespace desk
