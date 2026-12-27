#pragma once
#include "desk/MonitorKeys.h"
#include "device/CameraTools.h"
#include "device/MonitorPanel.h"

// Exercise real Qt controls with synthetic readbacks. No session or transport is attached.
static bool monitorKeyChecks(const QDir &out) {
#define KEY_CHECK(test)                                                                                      \
    do {                                                                                                     \
        if (!(test)) {                                                                                       \
            qCritical() << "Monitor key failed" << __LINE__ << #test;                                        \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
    QWidget window;
    auto *layout = new QVBoxLayout(&window);
    auto *entry = new QLineEdit;
    layout->addWidget(entry);
    auto *panel = new MonitorPanel(&window);
    layout->addWidget(panel);
    QWidget receiver;
    receiver.setFocusPolicy(Qt::StrongFocus);
    layout->addWidget(&receiver);
    bool monitorVisible = true, allowed = true;
    MonitorKeys keys(&window, panel, [&] { return monitorVisible; }, [&] { return allowed; });
    keys.reload({});
    QList<int> motion;
    int stopped = 0;
    QList<QList<int>> modes;
    QObject::connect(panel, &MonitorPanel::moveLens, panel, [&](int value) { motion << value; });
    QObject::connect(panel, &MonitorPanel::releaseLens, panel, [&] { ++stopped; });
    QObject::connect(panel, &MonitorPanel::modify, panel, [&](int code, const QList<int> &v) {
        if (code == 0x0B09)
            modes.append(v);
    });
    auto present = [&](bool busy) {
        panel->present("127.0.0.1", true, busy, true, 0,
                       {{0x0B09, QByteArray(2, 0)}, {0x0D08, QByteArray::fromHex("00010000003700")}}, 0);
        panel->tools->refresh("127.0.0.1", 1, 0, !busy, {}, false);
    };
    present(false);
    window.resize(425, 735);
    window.show();
    window.activateWindow();
    receiver.setFocus();
    auto run = [&](int key, QEvent::Type type = QEvent::KeyPress, bool repeat = false,
                   Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QCoreApplication::processEvents();
        QKeyEvent ev(type, key, mods, QString(), repeat);
        QApplication::sendEvent(&receiver, &ev);
    };
    KEY_CHECK(MonitorKeys::bindings().size() == 21);
    auto *slider = panel->findChild<QSlider *>("monitorHandSpeed");
    const auto before = slider->value();
    run(Qt::Key_V);
    KEY_CHECK(slider->value() == before + 1);
    run(Qt::Key_C);
    KEY_CHECK(slider->value() == before);
    run(Qt::Key_V, QEvent::KeyPress, true);
    run(Qt::Key_V, QEvent::KeyPress, false, Qt::ControlModifier);
    entry->setFocus();
    run(Qt::Key_V);
    receiver.setFocus();
    monitorVisible = false;
    run(Qt::Key_V);
    monitorVisible = true;
    KEY_CHECK(slider->value() == before);
    run(Qt::Key_W);
    keys.armed = true;
    allowed = false;
    run(Qt::Key_W);
    run(Qt::Key_Z);
    allowed = true;
    present(true);
    run(Qt::Key_W);
    run(Qt::Key_Z);
    KEY_CHECK(motion.isEmpty() && modes.isEmpty());
    present(false);
    const QList<int> letters{Qt::Key_W, Qt::Key_S, Qt::Key_A, Qt::Key_D,
                             Qt::Key_Q, Qt::Key_E, Qt::Key_F, Qt::Key_G};
    for (const auto letter : letters) {
        const int size = motion.size();
        run(letter);
        run(letter, QEvent::KeyRelease, true);
        run(letter, QEvent::KeyPress, true);
        KEY_CHECK(motion.size() == size + 1 && stopped == size);
        run(letter, QEvent::KeyRelease);
        KEY_CHECK(stopped == size + 1);
    }
    KEY_CHECK(motion == QList<int>({8, 16, 4, 2, 32, 64, 256, 128}));
    run(Qt::Key_W);
    QEvent away(QEvent::WindowDeactivate);
    QApplication::sendEvent(&window, &away);
    // MonitorPanel already requests a stop on deactivation. The key release
    // must not send another stop or resume movement.
    const int afterLostFocus = stopped;
    run(Qt::Key_W, QEvent::KeyRelease);
    KEY_CHECK(afterLostFocus == 9 && stopped == afterLostFocus);
    for (int key : {Qt::Key_U, Qt::Key_Z, Qt::Key_X, Qt::Key_R, Qt::Key_T, Qt::Key_M})
        run(key);
    KEY_CHECK(modes == QList<QList<int>>({{0, 0, 0, 0, 0},
                                          {2, 0, 0, 0, 0},
                                          {3, 0, 0, 0, 0},
                                          {5, 0, 0, 0, 0},
                                          {6, 0, 0, 20, 20},
                                          {5, 0, 0, 128, 128}}));
    run(Qt::Key_B);
    auto *table = panel->findChild<QTableWidget *>("monitorPresets");
    KEY_CHECK(table && table->isVisible());
    run(Qt::Key_W);
    KEY_CHECK(motion.size() == 9);
    for (int row = 0; row < 4; ++row) {
#ifdef Q_OS_WIN
        const int number = row + 1;
#else
        const int number = row < 2 ? 100 + row : row;
#endif
        KEY_CHECK(table->item(row, 0)->text().toInt() == number);
        window.activateWindow();
        receiver.setFocus();
        QApplication::processEvents();
        bool asked = false;
        QObject scope;
        QTimer::singleShot(30, &scope, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                asked = box->text().contains("127.0.0.1") &&
                        box->text().contains(QString("调用预置位 %1 ·").arg(number));
                box->button(QMessageBox::Cancel)->click();
            }
        });
        run(Qt::Key_F1 + row);
        qInfo() << "Preset key" << row + 1 << "dialog" << asked << "selected row" << table->currentRow();
        KEY_CHECK(asked && table->currentRow() == row && !panel->tools->busy());
        receiver.setFocus();
    }
    window.activateWindow();
    QApplication::processEvents();
    QSettings().setValue("desktop/monitorKey/presetpos1", "");
    keys.reload({});
    table->setFocus();
    QKeyEvent old(QEvent::KeyPress, Qt::Key_F1, Qt::NoModifier);
    QApplication::sendEvent(table, &old);
    KEY_CHECK(table->currentRow() == 3);
    receiver.setFocus();
    run(Qt::Key_B);
    KEY_CHECK(slider->isVisible());
    QSettings().setValue("desktop/monitorKey/ptspadd", "H");
    keys.reload({});
    run(Qt::Key_V);
    KEY_CHECK(slider->value() == before);
    run(Qt::Key_H);
    KEY_CHECK(slider->value() == before + 1);
    QShortcut conflict(QKeySequence("F1"), &window);
    QSettings().remove("desktop/monitorKey");
    keys.reload({&conflict});
    KEY_CHECK(keys.key(17).isEmpty());
    KEY_CHECK(window.grab().save(out.filePath("monitor-key-panel.png")));
    qInfo() << "PASS 21 monitor shortcuts, 8 hold/release paths, 6 mode choices, 4 preset cancellations, "
               "speed and tabs";
    return true;
#undef KEY_CHECK
}
