// Drive the actual preset widgets using a recording callback and temporary settings only.
#include "device/CameraTools.h"
#include "device/Panorama.h"
#include <QtEndian>
#include <QtWidgets>

namespace {
#define CHECK(test)                                                                                          \
    do {                                                                                                     \
        if (!(test)) {                                                                                       \
            qCritical() << __LINE__ << #test;                                                                \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)

bool exercise(bool reopen) {
    QWidget window;
    auto *layout = new QVBoxLayout(&window);
    auto *motion = new QVBoxLayout, *view = new QVBoxLayout;
    layout->addLayout(motion);
    layout->addLayout(view);
    auto *tools = new CameraTools(&window, motion, view, new QLabel(&window), new QSlider(&window),
                                  new QLabel(&window));
    auto *table = window.findChild<QTableWidget *>("monitorPresets");
    CHECK(table && table->rowCount() == 20);
    const QString ip = "127.0.0.1";
    QList<QByteArray> sent;
    tools->submit = [&](int code, const QByteArray &packet) {
        if (code != 0x0D0C)
            qFatal("Unexpected preset command");
        sent.append(packet);
        return true;
    };
    auto bind = [&](const QString &host, int id = 1, bool enabled = true) {
        tools->refresh(host, id, 1, enabled, {}, false);
    };
    bind(ip);
    window.resize(580, 560);
    window.show();
    auto focus = [&] {
        window.activateWindow();
        table->setFocus();
        QCoreApplication::processEvents();
    };
    focus();
    CHECK(table->isVisible() && table->isEnabled());
    auto marked = [&](int row) {
        for (int col : {0, 1}) {
            auto *cell = table->item(row, col);
            if (cell->foreground().color() != QColor(Qt::red) || !cell->toolTip().contains("未读回"))
                return false;
        }
        return true;
    };
    auto action = [&](int row, int column, bool confirm, bool invalidate = false) {
        focus();
        QString message;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                message = box->text();
                if (invalidate)
                    tools->cancelConfirmation();
                box->button(confirm ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        timer.start(10);
        if (column == 2) {
            QKeyEvent press(QEvent::KeyPress, Qt::Key_F1 + row, Qt::NoModifier);
            QApplication::sendEvent(table, &press);
        } else {
            qobject_cast<QPushButton *>(table->cellWidget(row, column))->click();
        }
        return message.contains(ip) && message.contains(table->item(row, 0)->text()) &&
               message.contains(table->item(row, 1)->text());
    };
    auto success = [&] { return tools->receive(0x0D0C, QByteArray(1, 0), {}); };
    if (reopen) {
        CHECK(marked(2) && table->item(2, 0)->text() == "513");
        CHECK(action(2, 4, true) && sent.takeFirst().toHex() == "01ff010005020109");
        CHECK(marked(2) && success() && !marked(2));
        bind("127.0.0.2");
        bind(ip);
        CHECK(!marked(2));
        return true;
    }
    CHECK(!marked(2));
    table->item(2, 0)->setText("513");
    table->item(2, 1)->setText("West");
    const QList<QByteArray> moves{"01ff01000700646c", "01ff01000700656d", "01ff01000702010b",
                                  "01ff01000700030b"};
    for (int row = 0; row < 4; ++row) {
        CHECK(action(row, 2, false) && sent.isEmpty());
        CHECK(action(row, 2, true) && sent.size() == 1 && sent.takeFirst().toHex() == moves.at(row));
        CHECK(tools->busy() && success() && !tools->busy() && !marked(row));
    }
    CHECK(action(2, 2, true, true) && sent.isEmpty());
    {
        QShortcut page(QKeySequence(Qt::Key_F3), &window);
        CHECK(!action(2, 2, true) && sent.isEmpty());
    }
    bind(ip, 1, false);
    CHECK(!action(2, 2, true) && sent.isEmpty());
    bind(ip);
    CHECK(action(2, 3, true) && sent.takeFirst().toHex() == "01ff010003020107");
    CHECK(!marked(2) && tools->receive(0x0D0C, {}, "请求超时") && !marked(2));
    CHECK(action(2, 3, true) && sent.size() == 1);
    sent.clear();
    CHECK(!tools->receive(0x0B17, QByteArray(1, 0), {}) && !marked(2));
    CHECK(success() && marked(2));
    CHECK(action(2, 4, false) && sent.isEmpty() && marked(2));
    CHECK(action(2, 4, true) && sent.size() == 1);
    sent.clear();
    CHECK(tools->receive(0x0D0C, QByteArray(1, 3), "拒绝") && marked(2));
    table->item(2, 0)->setText("514");
    CHECK(!marked(2));
    table->item(2, 0)->setText("513");
    CHECK(marked(2));
    bind(ip, 2);
    CHECK(!marked(2));
    bind("127.0.0.2");
    CHECK(!marked(2));
    bind(ip);
    CHECK(marked(2));
    auto *scan = window.findChild<Panorama *>("cameraPanorama");
    CHECK(scan);
    scan->show();
    auto *current = scan->findChild<QPushButton *>("scanCurrent");
    auto *reverse = scan->findChild<QCheckBox *>("scanReversed");
    auto *yaw = scan->findChild<QDoubleSpinBox *>("scanYaw");
    CHECK(current && reverse && yaw && !current->isEnabled());
    reverse->click();
    for (int value : {100, -250, 0, 35999}) {
        QByteArray pose(14, 0);
        qToBigEndian<qint32>(value, pose.data() + 2);
        scan->telemetry(pose);
        current->click();
        CHECK(yaw->value() == (value == 100 ? -1.01 : value == -250 ? 2.50 : 0.));
    }
    CHECK(sent.isEmpty());
    return true;
}
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir directory;
    if (!directory.isValid())
        return 1;
    app.setOrganizationName("preset-test");
    app.setApplicationName("temporary");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    if (!exercise(false) || !exercise(true))
        return 2;
    qInfo()
        << "PASS preset F1-F4, conflicts, confirmed updates, device isolation, reload and reverse heading";
    return 0;
}
