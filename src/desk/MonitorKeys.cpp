#include "MonitorKeys.h"
#include "Language.h"
#include "simulation/Isolation.h"

const QList<MonitorKeys::Binding> &MonitorKeys::bindings() {
    // frmModule dispatches a logical key, not the user's remapped key.
    // In frmIpcPtz F targets btnPtzFocusIn and G targets btnPtzFocusOut.
    static const QList<Binding> list{{"top", "上", Qt::Key_W, Hold, 0, "motion8"},
                                     {"bottom", "下", Qt::Key_S, Hold, 0, "motion16"},
                                     {"left", "左", Qt::Key_A, Hold, 0, "motion4"},
                                     {"right", "右", Qt::Key_D, Hold, 0, "motion2"},
                                     {"zoomin", "变倍 +", Qt::Key_Q, Hold, 0, "monitorZoomIn"},
                                     {"zoomout", "变倍 −", Qt::Key_E, Hold, 0, "monitorZoomOut"},
                                     {"focusout", "聚焦 +", Qt::Key_F, Hold, 0, "monitorFocusIn"},
                                     {"focusin", "聚焦 −", Qt::Key_G, Hold, 0, "monitorFocusOut"},
                                     {"ptspless", "手动速度 −", Qt::Key_C, Speed, -1},
                                     {"ptspadd", "手动速度 +", Qt::Key_V, Speed, 1},
                                     {"ptzswitch", "切换云台与预置全景", Qt::Key_B, ChangePanel},
                                     {"closeai", "关闭 AI", Qt::Key_U, Mode, 0},
                                     {"detection", "目标识别", Qt::Key_Z, Mode, 2},
                                     {"autotrack", "自动跟踪", Qt::Key_X, Mode, 3},
                                     {"roitrack", "框选跟踪", Qt::Key_R, Mode, 5},
                                     {"p2track", "点选跟踪", Qt::Key_T, Mode, 6},
                                     {"wavetrack", "波门跟踪", Qt::Key_M, Mode, 5},
                                     {"presetpos1", "预置位第 1 行", Qt::Key_F1, Preset, 0},
                                     {"presetpos2", "预置位第 2 行", Qt::Key_F2, Preset, 1},
                                     {"presetpos3", "预置位第 3 行", Qt::Key_F3, Preset, 2},
                                     {"presetpos4", "预置位第 4 行", Qt::Key_F4, Preset, 3}};
    // The two additional bindings only exist inside the loopback practice desktop.
    // No fallback to an iris, lamp or PTZ command in a regular session.
    if (!isolation::simulated())
        return list;
    static const QList<Binding> practice = list + QList<Binding>{
        {"lampon", ui::english() ? "Spot on (demo)" : "激光打开（演练）", Qt::Key_J, Hold, 0, "btnPtzApertureIn"},
        {"lampoff", ui::english() ? "Spot off (demo)" : "激光关闭（演练）", Qt::Key_K, Hold, 0, "btnPtzApertureOut"}};
    return practice;
}

bool MonitorKeys::valid(const QKeySequence &key) {
    if (key.isEmpty())
        return true;
    const auto k = key[0].key();
    return key.count() == 1 && key[0].keyboardModifiers() == Qt::NoModifier &&
           ((k >= Qt::Key_A && k <= Qt::Key_Z) || (k >= Qt::Key_F1 && k <= Qt::Key_F12));
}

MonitorKeys::MonitorKeys(QWidget *view, QWidget *controls, std::function<bool()> visible,
                         std::function<bool()> authorized)
    : QObject(view), monitor(view), panel(controls), canView(std::move(visible)),
      canControl(std::move(authorized)) {
    // Disable the table's standalone F1–F4 fallback, including after an explicit unbind.
    if (auto *table = panel->findChild<QTableWidget *>("monitorPresets"))
        table->setProperty("customPresetKeys", true);
    qApp->installEventFilter(this);
}

QKeySequence MonitorKeys::key(int index) const {
    const int value = byKey.key(index, 0);
    return value ? QKeySequence(value) : QKeySequence();
}

void MonitorKeys::reload(const QList<QShortcut *> &navigation) {
    release();
    byKey.clear();
    QSet<int> occupied;
    for (const auto *shortcut : navigation)
        if (!shortcut->key().isEmpty() && valid(shortcut->key()))
            occupied.insert(shortcut->key()[0].key());
    QSettings settings;
    for (int i = 0; i < bindings().size(); ++i) {
        const auto &b = bindings().at(i);
        const auto name = "desktop/monitorKey/" + b.id;
        const auto seq = settings.contains(name) ? QKeySequence::fromString(settings.value(name).toString(),
                                                                            QKeySequence::PortableText)
                                                 : QKeySequence(b.key);
        if (seq.isEmpty() || !valid(seq))
            continue;
        const int k = seq[0].key();
        if (occupied.contains(k)) {
            byKey.remove(k); // Conflicting settings on disk must not pick a motion command arbitrarily.
            continue;
        }
        byKey.insert(k, i);
        occupied.insert(k);
    }
    updateHints();
}

void MonitorKeys::updateHints() {
    if (!panel)
        return;
    // Reflect the effective bindings after conflicts and unassigned keys have been resolved.
    QStringList presets, speed, modes;
    for (int i = 0; i < bindings().size(); ++i) {
        const auto &b = bindings().at(i);
        const auto sequence = key(i);
        const auto shortcut =
            sequence.isEmpty() ? ui::text("未绑定") : ui::text("快捷键 %1").arg(sequence.toString());
        const auto hint = ui::text(b.label) + "  ·  " + shortcut;
        if (b.action == Preset) {
            presets << hint;
            if (auto *go = panel->findChild<QAbstractButton *>("cameraPreset0Row" + QString::number(b.value)))
                go->setToolTip(go->accessibleName() + "  ·  " + shortcut + "\n" + ui::text("调用前需确认。"));
        } else if (b.action == Hold) {
            if (auto *button = panel->findChild<QAbstractButton *>(b.button)) {
                if (!button->property("holdHint").isValid())
                    button->setProperty("holdHint", ui::text(button->toolTip()));
                auto status = shortcut;
                if (!armed && !sequence.isEmpty())
                    status += "  ·  " + ui::text("按住控制键尚未启用");
                button->setToolTip(button->property("holdHint").toString() + "\n" + status);
            }
        } else if (b.action == Speed)
            speed << hint;
        else if (b.action == Mode)
            modes << hint;
        else if (b.action == ChangePanel) {
            for (const auto *id : {"monitorMotion", "monitorPanorama"})
                if (auto *tab = panel->findChild<QAbstractButton *>(id))
                    tab->setToolTip(hint);
        }
    }
    if (auto *table = panel->findChild<QTableWidget *>("monitorPresets"))
        table->setToolTip(presets.join('\n'));
    if (auto *slider = panel->findChild<QSlider *>("monitorHandSpeed"))
        slider->setToolTip(speed.join('\n'));
    if (auto *box = panel->findChild<QComboBox *>("monitorAI")) {
        if (!box->property("modeHint").isValid())
            box->setProperty("modeHint", ui::text(box->toolTip()));
        box->setToolTip(box->property("modeHint").toString() + "\n" + modes.join('\n'));
    }
}

void MonitorKeys::release(bool notify) {
    const auto button = held;
    held.clear();
    heldKey = 0;
    if (button) {
        button->setDown(false);
        if (notify)
            emit button->released();
    }
}

bool MonitorKeys::eventFilter(QObject *target, QEvent *event) {
    if (!monitor || !panel)
        return false;
    const auto type = event->type();
    // MonitorPanel::event and hideEvent already send the stop in these cases.
    if (heldKey && target == panel && (type == QEvent::WindowDeactivate || type == QEvent::Hide))
        release(false);
    if (heldKey && ((type == QEvent::FocusOut &&
                     static_cast<QFocusEvent *>(event)->reason() != Qt::ActiveWindowFocusReason) ||
                    type == QEvent::MouseButtonPress || (type == QEvent::Hide && target == held) ||
                    (type == QEvent::EnabledChange && target == held && held && !held->isEnabled())))
        release();
    if (type != QEvent::KeyPress && type != QEvent::KeyRelease)
        return false;
    auto *ev = static_cast<QKeyEvent *>(event);
    if (type == QEvent::KeyRelease) {
        if (!heldKey || ev->key() != heldKey)
            return false;
        if (!ev->isAutoRepeat())
            release();
        return true;
    }
    if (heldKey && ev->key() != heldKey && !ev->isAutoRepeat()) {
        release();
        if (byKey.contains(ev->key()))
            return true;
    }
    auto *widget = qobject_cast<QWidget *>(target);
    if (!widget || !byKey.contains(ev->key()) || ev->modifiers() != Qt::NoModifier || !monitor->isVisible() ||
        !panel->isVisible() || !panel->isEnabled() || widget->window() != monitor->window() ||
        !monitor->window()->isActiveWindow() || QApplication::activeModalWidget() ||
        QApplication::activePopupWidget() || !canView())
        return false;
    auto *focus = QApplication::focusWidget();
    for (auto *field : {focus, widget}) {
        if (!field)
            continue;
        if (qobject_cast<QLineEdit *>(field) || qobject_cast<QTextEdit *>(field) ||
            qobject_cast<QPlainTextEdit *>(field) || qobject_cast<QAbstractSpinBox *>(field) ||
            qobject_cast<QComboBox *>(field) || qobject_cast<QKeySequenceEdit *>(field) ||
            (qobject_cast<QAbstractItemView *>(field) && field->objectName() != "monitorPresets"))
            return false;
    }
    if (!ev->isAutoRepeat() && !heldKey && QApplication::mouseButtons() == Qt::NoButton)
        invoke(bindings().at(byKey.value(ev->key())), ev->key());
    return true;
}

void MonitorKeys::invoke(const Binding &b, int key) {
    auto button = [&](const QString &name) -> QAbstractButton * {
        auto *item = panel->findChild<QAbstractButton *>(name);
        return item && item->isEnabled() && item->isVisible() ? item : nullptr;
    };
    if (b.action == ChangePanel) {
        auto *motion = button("monitorMotion");
        auto *panorama = button("monitorPanorama");
        if (motion && panorama)
            (motion->isChecked() ? panorama : motion)->click();
        return;
    }
    if (b.action == Speed) {
        auto *slider = panel->findChild<QSlider *>("monitorHandSpeed");
        if (slider && slider->isEnabled() && slider->isVisible())
            slider->setValue(slider->value() + b.value * slider->singleStep());
        return;
    }
    if (!canControl())
        return;
    if (b.action == Hold) {
        if (auto *target = button(b.button); armed && target && !target->isDown()) {
            held = target;
            heldKey = key;
            target->setDown(true);
            emit target->pressed();
        }
    } else if (b.action == Preset) {
        auto *table = panel->findChild<QTableWidget *>("monitorPresets");
        if (table && table->isVisible() && table->isEnabled()) {
            table->scrollToItem(table->item(b.value, 0));
            if (auto *go = button("cameraPreset0Row" + QString::number(b.value)))
                go->click();
        }
    } else if (b.action == Mode) {
        auto *box = panel->findChild<QComboBox *>("monitorAI");
        auto *apply = button("monitorSetAI");
        if (!box || !box->isVisible() || !box->isEnabled() || !apply)
            return;
        for (int i = 0; i < box->count(); ++i) {
            if (box->itemData(i).toInt() == b.value &&
                box->itemData(i, Qt::UserRole + 1).toBool() == (b.id == "wavetrack")) {
                box->setCurrentIndex(i);
                apply->click();
                break;
            }
        }
    }
}
