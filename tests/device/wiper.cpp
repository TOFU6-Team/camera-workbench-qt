// The dedicated wiper demo is compiled only into this test executable. Fixed
// inner frames end at the on-screen log. There is no device or socket target.
#include "desk/ConsoleStyle.h"
#include "device/DevicePage.h"
#include "device/DeviceWire.h"
#include "device/MonitorPanel.h"
#include <QtWidgets>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QUuid>

namespace {
#define CHECK(test)                                                                                          \
    do {                                                                                                     \
        if (!(test)) {                                                                                       \
            qCritical() << __LINE__ << #test;                                                                \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)

template <class F> bool waitFor(F ready, int ms = 2500) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return ready();
}

enum Step {
    Start,
    Stop,
    Home,
    Left,
    Right,
    Zero,
    AutoSettings,
    AutoHigh,
    AutoLow,
    ManualSettings,
    AdjustEnd,
    Adjust
};
const char *const samples[] = {"01060037001039C8",
                               "010600380001C9C7",
                               "01060037000439C7",
                               "01060037008039A4",
                               "01060037004039F4",
                               "0106003A00016807",
                               "011001B100030600140009000AD4A8",
                               "010601B000014811",
                               "010601B0000089D1",
                               "011001B1000306000000000000B4AE",
                               "010600178000580E"};

quint16 crc(const QByteArray &bytes) {
    quint16 value = 0xffff;
    for (quint8 b : bytes) {
        value ^= b;
        for (int n = 0; n < 8; ++n)
            value = (value >> 1) ^ ((value & 1) ? 0xa001 : 0);
    }
    return value;
}

class Demo final : public QWidget {
    QTimer timer;
    struct Event {
        Step step;
        int milliamps;
        Event(Step action, int value = 0) : step(action), milliamps(value) {}
    };
    QQueue<Event> queue;
    QElapsedTimer clock;
    QPlainTextEdit *log;
    QPushButton *held = nullptr;
    bool automatic = false;

    void showStep(Event action) {
        const auto step = action.step;
        QByteArray frame;
        if (step == Adjust) {
            frame = QByteArray::fromHex("0106001e");
            frame.append(char(action.milliamps >> 8));
            frame.append(char(action.milliamps & 255));
            const quint16 checksum = crc(frame);
            frame.append(char(checksum & 255));
            frame.append(char(checksum >> 8));
        } else {
            frame = QByteArray::fromHex(samples[step]);
        }
        const auto when = clock.elapsed();
        if (times.size() >= 100)
            times.removeFirst();
        if (frames.size() >= 100)
            frames.removeFirst();
        times << when;
        frames << frame;
        const QStringList names{"启动",     "停止",       "回零",       "左转",     "右转",       "置零",
                                "自动参数", "自动第二步", "自动第三步", "手动参数", "微调第二步", "微调电流"};
        log->appendPlainText(QString("%1 ms    %2    %3    %4")
                                 .arg(when, 6)
                                 .arg(names.at(step), QString::fromLatin1(frame.toHex(' ').toUpper()),
                                      crc(frame) == 0 ? "CRC ✓" : "CRC ×"));
    }

    void tick() {
        showStep(queue.dequeue());
        if (!queue.isEmpty())
            timer.start();
    }

    void enqueue(const QList<Event> &steps) {
        for (auto step : steps)
            queue.enqueue(step);
        if (!timer.isActive())
            tick();
    }

    void release() {
        if (held) {
            held->setDown(false);
            held = nullptr;
            showStep(Stop);
        }
    }

    bool event(QEvent *e) override {
        if (e->type() == QEvent::WindowDeactivate || e->type() == QEvent::Hide) {
            release();
            timer.stop();
            queue.clear();
        }
        return QWidget::event(e);
    }

  public:
    QList<QByteArray> frames;
    QList<qint64> times;
    Demo() {
        setWindowTitle("专用雨刷 · 仅模拟");
        resize(790, 580);
        clock.start();
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 16, 18, 16);
        auto *title = new QLabel("专用雨刷    /    离线模拟");
        title->setStyleSheet("font-size:20px; font-weight:600;");
        layout->addWidget(title);
        layout->addWidget(
            new QLabel("仅记录模拟序列，不连接设备。按住左转或右转，松开停止。停止键会再执行回零。"));
        auto *buttons = new QHBoxLayout;
        layout->addLayout(buttons);
        auto key = [buttons](const QString &name, const QString &text) {
            auto *button = new QPushButton(text);
            button->setObjectName(name);
            button->setMinimumHeight(32);
            buttons->addWidget(button);
            return button;
        };
        auto *start = key("ptnStart", "启动");
        auto *stop = key("ptnStop", "停止");
        auto *home = key("ptnZero", "回零");
        auto *mode = key("ptnAutoMan", "手动");
        auto *zero = key("ptnClear", "置零");
        auto *left = key("ptnLeft", "左转");
        auto *right = key("ptnRight", "右转");
        connect(start, &QPushButton::clicked, this, [this] { showStep(Start); });
        connect(home, &QPushButton::clicked, this, [this] { showStep(Home); });
        connect(zero, &QPushButton::clicked, this, [this] { showStep(Zero); });
        connect(stop, &QPushButton::clicked, this, [this] { enqueue({Stop, Home}); });
        connect(mode, &QPushButton::clicked, this, [this, mode] {
            automatic = !automatic;
            mode->setText(automatic ? "自动" : "手动");
            if (automatic)
                enqueue({AutoSettings, AutoHigh, AutoLow});
            else
                enqueue({ManualSettings, Stop, Home});
        });
        for (auto *button : {left, right}) {
            connect(button, &QPushButton::pressed, this, [this, button, left] {
                release();
                held = button;
                showStep(button == left ? Left : Right);
            });
            connect(button, &QPushButton::released, this, [this, button] {
                if (held == button)
                    release();
            });
        }
        auto *adjust = new QHBoxLayout;
        layout->addLayout(adjust);
        auto *current = new QLineEdit;
        current->setObjectName("lineEdit_adjust");
        current->setMaximumWidth(110);
        current->setPlaceholderText("0 – 2000");
        auto *hint = new QLabel("输入整数后按回车或移开焦点");
        adjust->addWidget(new QLabel("微调"));
        adjust->addWidget(current);
        adjust->addWidget(new QLabel("mA"));
        adjust->addSpacing(12);
        adjust->addWidget(hint);
        adjust->addStretch();
        connect(current, &QLineEdit::editingFinished, this, [this, current, hint] {
            bool ok = false;
            const int value = current->text().trimmed().toUShort(&ok);
            if (!ok || value > 2000) {
                hint->setText("电流须为 0 至 2000 mA 的整数");
                return;
            }
            hint->setText(QString("模拟微调 %1 mA").arg(value));
            enqueue({Event(Adjust, value), AdjustEnd});
        });
        timer.setSingleShot(true);
        timer.setTimerType(Qt::PreciseTimer);
        timer.setInterval(50);
        connect(&timer, &QTimer::timeout, this, &Demo::tick);
        layout->addWidget(new QLabel("本次运行记录    ·    内层数据    ·    队列间隔 50 ms"));
        layout->addWidget(log = new QPlainTextEdit, 1);
        log->setReadOnly(true);
        log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        log->setMaximumBlockCount(100);
    }
};

bool demoCheck(QDir output) {
    Demo demo;
    demo.show();
    QApplication::processEvents();
    auto key = [&](const char *name) { return demo.findChild<QPushButton *>(name); };
    for (auto *name : {"ptnStart", "ptnStop", "ptnZero", "ptnClear", "ptnAutoMan", "ptnLeft", "ptnRight"})
        CHECK(key(name) && key(name)->isVisible());
    auto check = [&](const char *hex) {
        return !demo.frames.isEmpty() && demo.frames.takeFirst() == QByteArray::fromHex(hex);
    };
    key("ptnStart")->click();
    key("ptnZero")->click();
    key("ptnClear")->click();
    CHECK(check("01060037001039C8") && check("01060037000439C7") && check("0106003A00016807"));
    for (auto *name : {"ptnLeft", "ptnRight"}) {
        auto *button = key(name);
        auto mouse = [button](bool down) {
            const QPointF point(button->rect().center());
            QMouseEvent e(down ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease, point,
                          button->mapToGlobal(point), Qt::LeftButton, down ? Qt::LeftButton : Qt::NoButton,
                          Qt::NoModifier);
            QApplication::sendEvent(button, &e);
        };
        mouse(true);
        CHECK(button->isDown() && check(button == key("ptnLeft") ? "01060037008039A4" : "01060037004039F4"));
        mouse(false);
        CHECK(check("010600380001C9C7") && demo.frames.isEmpty());
    }
    demo.times.clear();
    auto *mode = key("ptnAutoMan");
    CHECK(mode->text() == "手动");
    mode->click();
    CHECK(mode->text() == "自动" && demo.frames.size() == 1);
    mode->click();
    key("ptnStop")->click();
    CHECK(mode->text() == "手动" && waitFor([&] { return demo.frames.size() == 8; }));
    for (int i = 1; i < demo.times.size(); ++i)
        CHECK(demo.times[i] - demo.times[i - 1] >= 48);
    for (const auto &bytes : demo.frames)
        CHECK(crc(bytes) == 0);
    CHECK(check("011001B100030600140009000AD4A8") && check("010601B000014811") && check("010601B0000089D1"));
    CHECK(check("011001B1000306000000000000B4AE") && check("010600380001C9C7") && check("01060037000439C7"));
    CHECK(check("010600380001C9C7") && check("01060037000439C7"));
    for (auto *value : samples)
        CHECK(crc(QByteArray::fromHex(value)) == 0);
    CHECK(crc(QByteArray::fromHex("010600380001C9C6")) != 0);
    auto *adjust = demo.findChild<QLineEdit *>("lineEdit_adjust");
    CHECK(adjust && adjust->isVisible());
    auto edit = [adjust](const QString &text) {
        adjust->setText(text);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(adjust, &enter);
    };
    for (auto *bad : {"-1", "2001", "1.1", "not-a-number"}) {
        edit(bad);
        CHECK(demo.frames.isEmpty());
    }
    for (auto pair : {qMakePair("0", "0106001E0000E9CC"), qMakePair("2000", "0106001E07D0EA60")}) {
        edit(pair.first);
        CHECK(waitFor([&] { return demo.frames.size() == 2; }) && check(pair.second) &&
              check("010600178000580E"));
    }
    CHECK(demo.grab().save(output.filePath("wiper-demo.png")));
    mode->click();
    QEvent deactivate(QEvent::WindowDeactivate);
    QApplication::sendEvent(&demo, &deactivate);
    CHECK(!waitFor([&] { return demo.frames.size() > 1; }, 130));
    qInfo() << "PASS isolated wiper demo, 7 buttons, direction release, 50 ms FIFO, 0-2000 mA, CRC and "
               "cancellation";
    return true;
}

// Only the ordinary monitor goes through the application session. Its peer is
// a synthetic, authenticated camera on a temporary loopback port.
bool ordinaryCheck(QDir output) {
    using namespace CameraWire;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    const QString account = "fixture", secret = QUuid::createUuid().toString();
    DevicePage page;
    QWidget host;
    auto *panel = qobject_cast<MonitorPanel *>(page.createMonitorPanel(&host));
    CHECK(panel);
    host.resize(280, 790);
    panel->resize(host.size());
    host.show();
    auto *mode = panel->findChild<QComboBox *>("monitorWiperMode");
    auto *raw = panel->findChild<QSpinBox *>("monitorWiper");
    auto *apply = panel->findChild<QPushButton *>("monitorSetWiper");
    CHECK(mode && raw && apply && !mode->isEnabled() && !apply->isEnabled());
    CHECK(!panel->findChild<QPushButton *>("ptnLeft"));
    panel->present(ip, true, false, false, 0, {{0x0B44, QByteArray::fromHex("0000")}}, 0x0B44);
    CHECK(!mode->isEnabled() && !apply->isEnabled() && mode->currentIndex() == 0);
    panel->present(ip, true, false, false, 0, {{0x0B44, QByteArray::fromHex("0001")}}, 0x0B44);
    CHECK(!mode->isEnabled() && !apply->isEnabled() && mode->currentData().toInt() == 1);
    page.setMonitorTarget(ip);
    CHECK(page.connectFromMonitor(ip, server.serverPort(), account, secret));
    CHECK(waitFor([&] { return server.hasPendingConnections(); }));
    auto *peer = server.nextPendingConnection();
    auto expect = [&](int code, const QByteArray &data = {}) {
        const auto packet = encode(code, data);
        return waitFor([&] { return peer->bytesAvailable() >= packet.size(); }) &&
               peer->read(packet.size()) == packet;
    };
    CHECK(expect(0x0A01, loginPayload(ip, account, secret)));
    peer->write(encode(0x0A01, QByteArray(1, 0)));
    for (int code : {0x0E05, 0x0B1E}) {
        CHECK(expect(code));
        peer->write(example(code));
    }
    const QList<QPair<int, QByteArray>> reads{{0x0B09, QByteArray(2, 0)},
                                              {0x0B13, QByteArray(1, 9) + ip.toLatin1()},
                                              {0x0B34, QByteArray(17, 0)},
                                              {0x0B05, QByteArray::fromHex("000500")},
                                              {0x0B20, QByteArray::fromHex("0010")},
                                              {0x0D08, QByteArray::fromHex("00010000003700")},
                                              {0x0B44, QByteArray::fromHex("0001")}};
    for (const auto &read : reads) {
        CHECK(expect(read.first, read.first == 0x0D08 ? QByteArray(1, 1) : QByteArray()));
        peer->write(encode(read.first, read.second));
    }
    CHECK(waitFor([&] { return mode->isEnabled() && apply->isEnabled(); }));
    CHECK(mode->isVisible() && mode->currentData().toInt() == 1 && raw->value() == 1);
    panel->ensureWidgetVisible(mode, 0, 0);
    CHECK(host.grab().save(output.filePath("wiper-mode.png")));
    auto press = [mode](int code) {
        QKeyEvent down(QEvent::KeyPress, code, Qt::NoModifier), up(QEvent::KeyRelease, code, Qt::NoModifier);
        QApplication::sendEvent(mode, &down);
        QApplication::sendEvent(mode, &up);
    };
    auto confirm = [&](bool accept, bool switchChannel = false) {
        bool shown = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &page, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                shown = box->text().contains(ip);
                if (switchChannel)
                    page.setMonitorTarget("127.0.0.2");
                box->button(accept ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
        timer.start(25);
        apply->click();
        return shown;
    };
    auto verify = [&](int wanted, int returned) {
        CHECK(raw->value() == wanted && !peer->bytesAvailable() && confirm(true));
        CHECK(expect(0x0B45, QByteArray(1, char(wanted))) && !apply->isEnabled());
        peer->write(encode(0x0B45, QByteArray(1, 0)));
        CHECK(expect(0x0B44));
        peer->write(encode(0x0B44, QByteArray(1, 0) + char(returned)));
        CHECK(waitFor([&] { return apply->isEnabled(); }));
        CHECK(raw->value() == returned && mode->currentData().toInt() == returned);
        return true;
    };
    press(Qt::Key_Up);
    CHECK(raw->value() == 0 && confirm(false) && !peer->bytesAvailable());
    CHECK(confirm(true, true) && !mode->isEnabled() && !apply->isEnabled());
    page.setMonitorTarget(ip);
    CHECK(mode->currentData().toInt() == 1 && !peer->bytesAvailable());
    press(Qt::Key_Up);
    CHECK(verify(0, 0));
    press(Qt::Key_Down);
    CHECK(verify(1, 1));
    QTimer::singleShot(25, &page, [] {
        if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            dialog->setIntValue(255);
            dialog->accept();
        }
    });
    press(Qt::Key_Down);
    CHECK(verify(255, 2) && mode->currentText() == "2");
    peer->abort();
    CHECK(waitFor([&] { return !mode->isEnabled() && !apply->isEnabled(); }));
    CHECK(mode->currentIndex() == -1);
    qInfo()
        << "PASS ordinary wiper, login, confirmation, cancel, switch, 0/1, raw 255, mismatch and disconnect";
    return true;
}
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir temp;
    if (!temp.isValid())
        return 2;
    app.setOrganizationName("wiper-test");
    app.setApplicationName("wiper");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    app.setStyle("Fusion");
    console::theme();
    if (app.arguments().value(1) == "--demo") {
        Demo demo;
        demo.show();
        return app.exec();
    }
    QDir output(app.arguments().value(1, temp.path()));
    return output.mkpath(".") && demoCheck(output) && ordinaryCheck(output) ? 0 : 1;
}
