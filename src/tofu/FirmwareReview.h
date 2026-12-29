#pragma once

#include "desk/Language.h"
#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>

namespace tofu {
// Shared by the monitor and 48M review dialogs. Interface ordering is a
// routing hint, not a selection when several local addresses are available.
inline void bindFirmwareInterfaces(QComboBox *choice, const QStringList &options, QCheckBox *consent,
                                   QPushButton *next) {
    choice->setObjectName("firmwareLocalInterface");
    choice->setPlaceholderText(ui::english() ? "Select a local IPv4 address" : "请选择本机 IPv4 地址");
    choice->addItems(options);
    choice->setCurrentIndex(options.size() == 1 ? 0 : -1);
    auto ready = [=] { next->setEnabled(consent->isChecked() && choice->currentIndex() >= 0); };
    QObject::connect(consent, &QCheckBox::toggled, next, ready);
    QObject::connect(choice, &QComboBox::currentIndexChanged, next, ready);
    ready();
}
} // namespace tofu
