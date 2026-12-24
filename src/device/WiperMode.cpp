#include "WiperMode.h"
#include "desk/Language.h"
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QSignalBlocker>
#include <QSpinBox>

WiperMode::WiperMode(QSpinBox *field) : raw(field), mode(new QComboBox(this)) {
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(mode);
    mode->setObjectName("monitorWiperMode");
    mode->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    mode->setPlaceholderText("—");
    mode->setToolTip("原版雨刷模式为 0 手动、1 自动。其他原值请按固件说明核对。选择后点应用并确认。");
    mode->addItem("0 手动", 0);
    mode->addItem("1 自动", 1);
    mode->addItem("原值…", -1);
    raw->setParent(this);
    raw->hide();
    raw->installEventFilter(this);
    connect(raw, &QSpinBox::valueChanged, this, &WiperMode::refresh);
    connect(mode, &QComboBox::activated, this, [this](int index) {
        if (index < 0 || !raw->isEnabled() || !isVisible())
            return refresh();
        const int selected = mode->itemData(index).toInt();
        if (selected >= 0) {
            raw->setValue(selected);
        } else {
            refresh();
            const auto before = revision;
            bool ok = false;
            const int value = QInputDialog::getInt(this, ui::text("雨刷模式"),
                                                   ui::text("设备原始参数，须按对应固件确认含义"),
                                                   raw->value(), 0, 255, 1, &ok);
            if (ok && before == revision && isVisible() && raw->isEnabled())
                raw->setValue(value);
        }
        refresh();
    });
    refresh();
}

void WiperMode::setAvailable(QSpinBox *field, bool enabled) {
    field->setEnabled(enabled);
    // Manual and "no reading" both have value 0. The spin box emits no
    // valueChanged signal on that transition.
    if (auto *editor = dynamic_cast<WiperMode *>(field->parentWidget())) {
        const bool showingValue = editor->mode->currentIndex() >= 0;
        if (showingValue != field->specialValueText().isEmpty())
            editor->refresh();
    }
}

void WiperMode::refresh() {
    ++revision;
    const QSignalBlocker block(mode);
    const int value = raw->value();
    const bool known = raw->specialValueText().isEmpty();
    mode->setEnabled(known && raw->isEnabled());
    if (mode->count() == 4)
        mode->removeItem(3);
    if (known && value > 1)
        mode->addItem(QString::number(value), value);
    mode->setCurrentIndex(known ? mode->findData(value) : -1);
}

bool WiperMode::eventFilter(QObject *watched, QEvent *event) {
    if (watched == raw && event->type() == QEvent::EnabledChange)
        refresh();
    return QWidget::eventFilter(watched, event);
}
