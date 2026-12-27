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
    QString currentHost;
    auto bind = [&](const QString &host, int id = 1, bool enabled = true) {
        currentHost = host;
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
        return message.contains(currentHost) && message.contains(table->item(row, 0)->text()) &&
               message.contains(table->item(row, 1)->text());
    };
    auto success = [&] { return tools->receive(0x0D0C, QByteArray(1, 0), {}); };
#ifdef Q_OS_WIN
    // A fresh table uses the Windows preset.ini even after a partial edit and restart.
    for (int row = 0; row < 20; ++row) {
        if (reopen && row == 2)
            continue;
        CHECK(table->item(row, 0)->text().toInt() == row + 1);
        CHECK(table->item(row, 1)->text() == QString("Preset%1").arg(row + 1));
    }
    if (!reopen) {
        QSettings settings;
        // The old format has no version tag. Number 1 was free in that format.
        settings.setValue("camera/127.0.0.3/preset/5/0", "1");
        bind("127.0.0.3");
        QSet<int> ids;
        for (int row = 0; row < 20; ++row)
            ids.insert(table->item(row, 0)->text().toInt());
        CHECK(ids.size() == 20 && table->item(5, 0)->text() == "1" && table->item(0, 0)->text() == "100");
        settings.setValue("camera/127.0.0.4/preset/2/1", "West");
        bind("127.0.0.4");
        CHECK(table->item(2, 1)->text() == "West" && table->item(2, 0)->text() == "2");
        CHECK(table->item(1, 1)->text() == "Focus Calibration");
        // Acknowledgements belong to individual heads, the row order to the whole address.
        settings.setValue("camera/127.0.0.5/presetAck/2/100", true);
        bind("127.0.0.5");
        CHECK(!marked(0) && table->item(0, 0)->text() == "100");
        bind("127.0.0.5", 2);
        CHECK(marked(0) && action(0, 4, true) && sent.size() == 1 && success() && !marked(0));
        sent.clear();
        bind("127.0.0.5");
        CHECK(table->item(0, 0)->text() == "100");
        // A first acknowledgement on an unedited Windows table must not turn it into a legacy one.
        bind("127.0.0.6");
        CHECK(action(0, 3, true) && sent.size() == 1 && success() && marked(0));
        sent.clear();
        bind(ip);
        bind("127.0.0.6");
        CHECK(table->item(0, 0)->text() == "1" && marked(0));
        bind(ip);
        qInfo() << "PASS Windows preset defaults, legacy edits, acknowledgement-only tables and first save";
    }
#endif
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
#ifdef Q_OS_WIN
    const QList<QByteArray> moves{"01ff010007000109", "01ff01000700020a", "01ff01000702010b",
                                  "01ff01000700040c"};
#else
    const QList<QByteArray> moves{"01ff01000700646c", "01ff01000700656d", "01ff01000702010b",
                                  "01ff01000700030b"};
#endif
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
    tools->setScanDirection("127.0.0.2", 2, 1);
    CHECK(!reverse->isChecked() && !scan->isVisible());
    tools->setScanDirection(ip, 2, 1);
    CHECK(reverse->isChecked() && !current->isEnabled());
    scan->show();
    reverse->click();
    tools->setScanDirection(ip, 2, 1);
    CHECK(!reverse->isChecked() && scan->isVisible());
    tools->setScanDirection(ip, 3, 1);
    CHECK(reverse->isChecked() && !scan->isVisible());
    tools->setScanDirection(ip, 3, 0);
    CHECK(!reverse->isChecked() && sent.isEmpty());
    auto *style = scan->findChild<QComboBox *>("scanMode");
    auto *click = scan->findChild<QComboBox *>("scanClickMode");
    auto *arc = scan->findChild<QDoubleSpinBox *>("scanArc");
    auto *start = scan->findChild<QPushButton *>("scanStart");
    auto *fov = scan->findChild<QDoubleSpinBox *>("scanFov");
    CHECK(style && click && arc && start && fov && style->currentIndex() == 1 && click->currentIndex() == 1);
    CHECK(!arc->isEnabled() && arc->value() == 360);
    style->setCurrentIndex(0);
    arc->setValue(25.5);
    style->setCurrentIndex(1);
    CHECK(arc->value() == 360 && !arc->isEnabled());
    style->setCurrentIndex(0);
    CHECK(arc->value() == 25.5 && arc->isEnabled());
    style->setCurrentIndex(1);
    fov->setValue(45);
    int stops = 0;
    bool connected = true;
    tools->emergencyStop = [&](const QByteArray &body) {
        if (body.toHex() != "01ff010000000001")
            qFatal("Unexpected panorama stop");
        ++stops;
        return connected;
    };
    QString report;
    QObject::connect(tools, &CameraTools::activity, &window, [&](const QString &text) { report = text; });
    tools->image = [] { return QImage(640, 360, QImage::Format_RGB32); };
    const QByteArray pose(14, 0);
    auto begin = [&](bool allow, bool changeChannel = false, bool changeMode = false, int delay = 10) {
        scan->show();
        scan->telemetry(pose);
        current->click();
        bool checked = false;
        QTimer answer;
        QObject::connect(&answer, &QTimer::timeout, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                checked = box->text().contains("360°") && box->text().contains("手动停止");
                if (changeChannel)
                    tools->setScanDirection(ip, 4, 1);
                if (changeMode)
                    style->setCurrentIndex(0);
                box->button(allow ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        answer.start(delay);
        start->click();
        return checked;
    };
    CHECK(begin(false) && !scan->running() && sent.isEmpty() && !stops);
    CHECK(begin(true, false, true) && !scan->running() && sent.isEmpty() && !stops);
    style->setCurrentIndex(1);
    CHECK(begin(true, false, false, 1700) && !scan->running() && sent.isEmpty() && !stops);
    CHECK(begin(true, true) && !scan->running() && sent.isEmpty() && !stops && reverse->isChecked());
    CHECK(begin(true) && scan->running() && sent.size() == 1);
    tools->setScanDirection(ip, 5, 0);
    CHECK(!scan->running() && !scan->isVisible() && stops == 1 && !success());
    sent.clear();
    CHECK(begin(true) && scan->running() && sent.size() == 1);
    connected = false;
    tools->refresh({}, -1, -1, false, {}, false);
    CHECK(!scan->running() && !start->isEnabled() && stops == 2 && report.contains("未能发送停止"));
    CHECK(!success() && sent.size() == 1);
    bind(ip);
    CHECK(!scan->canAim() && !current->isEnabled() && sent.size() == 1 && stops == 2);
    connected = true;
    sent.clear();
    CHECK(begin(true) && scan->running() && sent.size() == 1);
    // Simulate a delayed acknowledgement arriving just before the next timer tick.
    QThread::msleep(1550);
    CHECK(success() && !scan->running() && sent.size() == 1 && stops == 3);
    qInfo() << "PASS profile direction, manual override, channel invalidation, cancellation, offline stop";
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
