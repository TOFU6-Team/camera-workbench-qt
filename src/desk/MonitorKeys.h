#pragma once
#include <QtWidgets>
#include <functional>

// Routes the original single-key monitor bindings to existing UI controls only.
class MonitorKeys final : public QObject {
  public:
    enum Kind { ChangePanel, Speed, Hold, Preset, Mode };
    struct Binding {
        QString id, label;
        int key;
        Kind action;
        int value = 0;
        QString button;
    };
    static const QList<Binding> &bindings();
    static bool valid(const QKeySequence &key);
    MonitorKeys(QWidget *monitor, QWidget *panel, std::function<bool()> canView,
                std::function<bool()> canControl);
    void reload(const QList<QShortcut *> &navigation);
    QKeySequence key(int index) const;
    bool armed = false;

  private:
    bool eventFilter(QObject *, QEvent *) override;
    void invoke(const Binding &binding, int key);
    void release(bool notify = true);
    void updateHints();
    QPointer<QWidget> monitor, panel;
    std::function<bool()> canView, canControl;
    QHash<int, int> byKey;
    QPointer<QAbstractButton> held;
    int heldKey = 0;
};
