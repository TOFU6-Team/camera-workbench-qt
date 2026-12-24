#include "WiperSimulator.h"
#include "DeviceWire.h"
#include "desk/Language.h"
#include <QtWidgets>
#include <QTcpServer>
#include <QTcpSocket>
#include <QNetworkProxy>
#include <algorithm>

namespace {
using ui::text;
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

constexpr int route = 7; // Fixed virtual PTZ address, unrelated to any camera profile.
QByteArray packet(Step step, int current = 0) {
    QByteArray frame;
    if (step == Adjust) {
        frame = QByteArray::fromHex("0106001e") + CameraWire::be16(current);
        const quint16 checksum = crc(frame);
        frame += char(checksum);
        frame += char(checksum >> 8);
    } else
        frame = QByteArray::fromHex(samples[step]);
    return CameraWire::encode(0x0D0C, QByteArray(1, char(route)) + frame);
}

// The travel, speed and dynamics below are visual examples, not hardware specifications.
class Mechanism final : public QWidget {
    enum Motion { Idle, Sweep, JogLeft, JogRight, Return };
    Motion motion = Idle;
    int direction = 1, stagedCurrent = -1, autoStage = 0;
    double angle = 0, origin = 0;
    QElapsedTimer elapsed;
    QTimer timer;
    QLabel *position, *state;

    void renderState() {
        if (!moving())
            timer.stop();
        const QStringList movement{"静止", "往复", "左转", "右转", "回零"};
        position->setText(text("角度 %1°    零位 %2°").arg(angle - origin, 0, 'f', 1).arg(origin, 0, 'f', 1));
        state->setText(text(automatic ? "自动" : "手动") + "    " + text(movement[motion]) +
                       QString("    %1 mA").arg(current));
        setProperty("angle", angle);
        setProperty("zero", origin);
        setProperty("moving", moving());
        setProperty("automatic", automatic);
        setProperty("current", current);
        update();
    }
    void advance() {
        const double distance = qMin<qint64>(elapsed.restart(), 80) * .095;
        if (motion == Idle)
            return;
        if (motion == Return) {
            if (qAbs(origin - angle) <= distance) {
                angle = origin;
                motion = Idle;
            } else
                angle += angle < origin ? distance : -distance;
        } else {
            angle += (motion == JogLeft ? -1 : motion == JogRight ? 1 : direction) * distance;
            if (qAbs(angle) >= 60) {
                angle = qBound(-60., angle, 60.);
                if (motion == Sweep)
                    direction = -direction;
                else
                    motion = Idle;
            }
        }
        renderState();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), QColor("#121f28"));
        const double r = qMin(height() - 30., width() * .46);
        p.translate(width() * .5, height() - 15.);
        for (int a = -60; a <= 60; a += 10) {
            p.save();
            p.rotate(a);
            p.setPen(QPen(QColor("#8299af"), 1.5));
            p.drawLine(QPointF(0, -r), QPointF(0, -r + (a % 30 ? 5 : 10)));
            p.restore();
        }
        p.save();
        p.rotate(origin);
        p.setPen(QPen(QColor("#ffba62"), 2, Qt::DashLine));
        p.drawLine(QPointF(0, 0), QPointF(0, -r));
        p.restore();
        p.rotate(angle);
        p.setPen(QPen(QColor("#bcd0da"), 5, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(0, 0), QPointF(0, -r * .64));
        p.setPen(QPen(QColor("#57d8c2"), 8, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(0, -r * .41), QPointF(0, -r * .9));
        p.setBrush(QColor("#18252f"));
        p.setPen(QPen(QColor("#90aab7"), 3));
        p.drawEllipse(QPointF(), 6, 6);
    }

  public:
    bool automatic = false;
    int current = 0;
    Mechanism(QLabel *pos, QLabel *status) : position(pos), state(status) {
        setObjectName("virtualWiper");
        setMinimumSize(240, 122);
        elapsed.start();
        connect(&timer, &QTimer::timeout, this, &Mechanism::advance);
        renderState();
    }
    bool moving() const { return motion != Idle; }
    void halt() {
        motion = Idle;
        stagedCurrent = -1;
        autoStage = 0;
        renderState();
    }
    bool accept(const QByteArray &request) {
        const auto inner = request.mid(10, request.size() - 13);
        if (inner.size() < 8 || crc(inner) != 0)
            return false;
        int index = 0;
        while (index < Adjust && inner != QByteArray::fromHex(samples[index]))
            ++index;
        const auto step = Step(index);
        const int value = step == Adjust ? CameraWire::number(inner, 4) : 0;
        if (value > 2000 || request != packet(step, value))
            return false;
        advance();
        switch (step) {
        case Start:
            motion = Sweep;
            break;
        case Stop:
            halt();
            break;
        case Home:
            motion = Return;
            break;
        case Left:
            motion = JogLeft;
            break;
        case Right:
            motion = JogRight;
            break;
        case Zero:
            origin = angle;
            motion = Idle;
            break;
        case AutoSettings:
            autoStage = 1;
            break;
        case AutoHigh:
            if (autoStage != 1)
                return false;
            autoStage = 2;
            break;
        case AutoLow:
            if (autoStage != 2)
                return false;
            autoStage = 0;
            automatic = true;
            break;
        case ManualSettings:
            autoStage = 0;
            automatic = false;
            break;
        case Adjust:
            stagedCurrent = value;
            break;
        case AdjustEnd:
            if (stagedCurrent < 0)
                return false;
            current = stagedCurrent;
            stagedCurrent = -1;
            break;
        }
        if (moving() && !timer.isActive())
            timer.start(20);
        renderState();
        return true;
    }
};
} // namespace

struct WiperSimulator::Impl {
    WiperSimulator *owner;
    QTcpSocket client;
    QTcpSocket *peer = nullptr;
    QTimer timer;
    QElapsedTimer clock;
    QPlainTextEdit *log;
    QLabel *adjustHint;
    bool adjusting = false;
    QPushButton *held = nullptr, *mode;
    Mechanism *rig;
    QWidget *commands;
    bool automatic = false, online = false;
    struct Event {
        Step step;
        int milliamps;
        Event(Step action, int value = 0) : step(action), milliamps(value) {}
    };
    QQueue<Event> queue;
    bool pair() {
        QTcpServer server;
        server.setProxy(QNetworkProxy::NoProxy);
        client.setProxy(QNetworkProxy::NoProxy);
        if (!server.listen(QHostAddress::LocalHost, 0))
            return false;
        client.connectToHost(QHostAddress::LocalHost, server.serverPort());
        if (!client.waitForConnected(350) ||
            (!server.hasPendingConnections() && !server.waitForNewConnection(350)))
            return false;
        peer = server.nextPendingConnection();
        server.close();
        if (!peer || peer->peerAddress() != QHostAddress::LocalHost || peer->peerPort() != client.localPort())
            return false;
        peer->setParent(&client);
        peer->setObjectName("wiperPeer");
        client.setObjectName("wiperClient");
        QObject::connect(peer, &QTcpSocket::disconnected, owner, [this] { failed(); });
        QObject::connect(&client, &QTcpSocket::disconnected, owner, [this] { failed(); });
        return true;
    }
    // Both endpoints belong to this dialog. No user-supplied addresses, no
    // external listeners. Bound each local exchange so a lost endpoint halts motion.
    static QByteArray transfer(QTcpSocket &sender, QTcpSocket &receiver, const QByteArray &data) {
        if (sender.write(data) != data.size())
            return {};
        sender.flush();
        QElapsedTimer limit;
        limit.start();
        while (receiver.bytesAvailable() < data.size()) {
            int remaining = 120 - int(limit.elapsed());
            if (remaining <= 0 || !receiver.waitForReadyRead(remaining))
                return {};
        }
        return receiver.readAll();
    }
    void failed() {
        online = false;
        cancelPending();
        if (held)
            held->setDown(false);
        held = nullptr;
        rig->halt();
        commands->setEnabled(false);
        log->appendPlainText(text("模拟连接已中断，机构已停止。关闭后重新打开可重试。"));
    }
    void step(Event action) {
        if (!online)
            return;
        const auto data = packet(action.step, action.milliamps);
        const auto read = transfer(client, *peer, data);
        if (read.isEmpty())
            return failed();
        const bool ok = rig->accept(read);
        const auto ack = transfer(*peer, client, CameraWire::encode(0x0D0C, QByteArray(1, ok ? 0 : 1)));
        if (!ok || ack != CameraWire::encode(0x0D0C, QByteArray(1, 0)))
            return failed();
        if (action.step == AdjustEnd && adjusting &&
            std::none_of(queue.cbegin(), queue.cend(), [](Event e) { return e.step == AdjustEnd; })) {
            adjustHint->setText(text("模拟微调 %1 mA").arg(rig->current));
            adjusting = false;
        }
        const QStringList names{"启动",     "停止",       "回零",       "左转",     "右转",       "置零",
                                "自动参数", "自动第二步", "自动第三步", "手动参数", "微调第二步", "微调电流"};
        const auto when = clock.elapsed();
        log->appendPlainText(
            QString("%1 ms   %2   %3   ACK 00")
                .arg(when, 6)
                .arg(text(names.at(action.step)),
                     QString::fromLatin1(read.mid(10, read.size() - 13).toHex(' ').toUpper())));
        emit owner->exchanged(read, ack, when);
    }
    void tick() {
        if (queue.isEmpty())
            return;
        step(queue.dequeue());
        if (!queue.isEmpty())
            timer.start();
    }
    void enqueue(const QList<Event> &events) {
        if (!online)
            return;
        for (const auto &action : events)
            queue.enqueue(action);
        if (!timer.isActive())
            tick();
    }
    void release() {
        if (held) {
            held->setDown(false);
            held = nullptr;
            step(Stop);
        }
    }
    void cancelPending() {
        timer.stop();
        queue.clear();
        if (adjusting) {
            adjusting = false;
            adjustHint->setText(text("输入整数后按回车或移开焦点"));
        }
        automatic = rig->automatic;
        mode->setText(text(automatic ? "自动" : "手动"));
    }
    void suspend() {
        cancelPending();
        if (held)
            release();
        else if (rig->moving())
            step(Stop);
        rig->halt();
    }
    explicit Impl(WiperSimulator *window) : owner(window) {
        owner->setObjectName("wiperSimulator");
        owner->setWindowTitle(text("专用雨刷 · 本机模拟"));
        owner->resize(748, 486);
        auto *layout = new QVBoxLayout(owner);
        layout->setContentsMargins(18, 16, 18, 16);
        auto *title = new QLabel(text("专用雨刷 · 本机模拟"));
        title->setStyleSheet("font-size:20px; font-weight:600;");
        layout->addWidget(title);
        auto *intro =
            new QLabel(text("独立虚拟机构，不连接设备。按住左转或右转，松开停止。停止键会再执行回零。"));
        intro->setWordWrap(true);
        layout->addWidget(intro);
        auto *readout = new QHBoxLayout;
        auto *position = new QLabel;
        auto *state = new QLabel;
        layout->addWidget(rig = new Mechanism(position, state), 2);
        layout->addLayout(readout);
        readout->addWidget(position);
        readout->addStretch();
        readout->addWidget(state);
        layout->addWidget(commands = new QWidget);
        commands->setObjectName("virtualWiperControls");
        auto *controls = new QVBoxLayout(commands);
        controls->setContentsMargins(0, 0, 0, 0);
        auto *buttons = new QHBoxLayout;
        controls->addLayout(buttons);
        auto key = [buttons](const QString &name, const QString &label) {
            auto *button = new QPushButton(text(label));
            button->setObjectName(name);
            button->setAutoDefault(false);
            button->setMinimumHeight(32);
            buttons->addWidget(button);
            return button;
        };
        auto *start = key("ptnStart", "启动");
        auto *stop = key("ptnStop", "停止");
        auto *home = key("ptnZero", "回零");
        mode = key("ptnAutoMan", "手动");
        auto *zero = key("ptnClear", "置零");
        auto *left = key("ptnLeft", "左转");
        auto *right = key("ptnRight", "右转");
        QObject::connect(start, &QPushButton::clicked, owner, [this] { step(Start); });
        QObject::connect(home, &QPushButton::clicked, owner, [this] { step(Home); });
        QObject::connect(zero, &QPushButton::clicked, owner, [this] { step(Zero); });
        QObject::connect(stop, &QPushButton::clicked, owner, [this] {
            if (rig->moving() || held) {
                cancelPending();
                if (held)
                    held->setDown(false);
                held = nullptr;
            }
            enqueue({Stop, Home});
        });
        QObject::connect(mode, &QPushButton::clicked, owner, [this] {
            automatic = !automatic;
            mode->setText(text(automatic ? "自动" : "手动"));
            if (automatic)
                enqueue({AutoSettings, AutoHigh, AutoLow});
            else
                enqueue({ManualSettings, Stop, Home});
        });
        for (auto *button : {left, right}) {
            button->installEventFilter(owner);
            QObject::connect(button, &QPushButton::pressed, owner, [this, button, left] {
                suspend();
                held = button;
                step(button == left ? Left : Right);
            });
            QObject::connect(button, &QPushButton::released, owner, [this, button] {
                if (held == button)
                    release();
            });
        }
        auto *adjust = new QHBoxLayout;
        controls->addLayout(adjust);
        auto *current = new QLineEdit;
        current->setObjectName("lineEdit_adjust");
        current->setMaximumWidth(110);
        current->setPlaceholderText("0 – 2000");
        adjustHint = new QLabel(text("输入整数后按回车或移开焦点"));
        adjustHint->setObjectName("virtualWiperAdjustHint");
        adjust->addWidget(new QLabel(text("微调")));
        adjust->addWidget(current);
        adjust->addWidget(new QLabel("mA"));
        adjust->addSpacing(12);
        adjust->addWidget(adjustHint);
        adjust->addStretch();
        QObject::connect(current, &QLineEdit::editingFinished, owner, [this, current] {
            if (!owner->isVisible() || !online)
                return;
            bool ok = false;
            const int value = current->text().trimmed().toUShort(&ok);
            if (!ok || value > 2000) {
                adjusting = false;
                adjustHint->setText(text("电流须为 0 至 2000 mA 的整数"));
                return;
            }
            adjusting = true;
            adjustHint->setText(QStringLiteral("…"));
            enqueue({Event(Adjust, value), AdjustEnd});
        });
        timer.setSingleShot(true);
        timer.setTimerType(Qt::PreciseTimer);
        timer.setInterval(50);
        QObject::connect(&timer, &QTimer::timeout, owner, [this] { tick(); });
        QObject::connect(qApp, &QGuiApplication::applicationStateChanged, owner,
                         [this](Qt::ApplicationState state) {
                             if (state != Qt::ApplicationActive)
                                 suspend();
                         });
        layout->addWidget(new QLabel(text("模拟收发记录    ·    内层数据    ·    队列间隔 50 ms")));
        layout->addWidget(log = new QPlainTextEdit, 1);
        log->setObjectName("virtualWiperLog");
        log->setReadOnly(true);
        log->setMinimumHeight(84);
        log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        log->setMaximumBlockCount(100);
        clock.start();
        client.setParent(owner);
        online = pair();
        if (!online)
            failed();
    }
    ~Impl() {
        for (auto *child : owner->findChildren<QObject *>())
            QObject::disconnect(child, nullptr, owner, nullptr);
    }
};

WiperSimulator::WiperSimulator(QWidget *parent) : QDialog(parent) {
    d = new Impl(this);
}
WiperSimulator::~WiperSimulator() {
    auto *state = d;
    d = nullptr;
    delete state;
}
bool WiperSimulator::event(QEvent *event) {
    if (d && (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::Hide))
        d->suspend();
    return QDialog::event(event);
}
bool WiperSimulator::eventFilter(QObject *object, QEvent *event) {
    if (d && object == d->held && event->type() == QEvent::FocusOut)
        d->suspend();
    return QDialog::eventFilter(object, event);
}
