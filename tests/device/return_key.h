#pragma once

#include <QtWidgets>

// Send the keystroke to the focused widget, allowing normal Qt dialog propagation.
// Counting clicks also catches a second default button, even when isDefault()
// still reports true on Cancel.
inline bool returnCancels(QDialog *dialog, QWidget *focus, QPushButton *apply, QPushButton *cancel,
                          int key = Qt::Key_Return) {
    focus->setFocus();
    QObject scope;
    int submitted = 0, cancelled = 0;
    QObject::connect(apply, &QPushButton::clicked, &scope, [&] { ++submitted; });
    QObject::connect(cancel, &QPushButton::clicked, &scope, [&] { ++cancelled; });
    const bool safeDefault = cancel->isDefault() && !apply->isDefault();
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QApplication::sendEvent(focus, &press);
    const bool ok = safeDefault && !submitted && cancelled == 1 && !dialog->isVisible() &&
                    dialog->result() == QDialog::Rejected;
    qInfo() << (ok ? "PASS" : "FAIL") << dialog->objectName() << key << "cancel only"
            << safeDefault << "apply clicks" << submitted << "cancel clicks" << cancelled;
    if (dialog->isVisible())
        dialog->done(QDialog::Rejected);
    return ok;
}
