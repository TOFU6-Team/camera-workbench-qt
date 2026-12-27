#include "simulation/Isolation.h"
#include "SerialBridge.h"
#include "Store.h"
#include <array>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <sys/stat.h>
#include <poll.h>
#ifdef Q_OS_MACOS
#include <IOKit/serial/ioss.h>
#include <sys/ioctl.h>
#endif
#endif

namespace {
#ifndef Q_OS_WIN
speed_t baudCode(int rate) {
    switch (rate) {
#define SPEED(n)                                                                                             \
    case n:                                                                                                  \
        return B##n;
        SPEED(1200)
        SPEED(2400) SPEED(4800) SPEED(9600) SPEED(19200) SPEED(38400) SPEED(57600) SPEED(115200) SPEED(230400)
#ifdef B460800
            SPEED(460800)
#endif
#ifdef B921600
                SPEED(921600)
#endif
#undef SPEED
                    default : return 0;
    }
}
#endif
struct Port final : SerialBridge::Transport {
#ifdef Q_OS_WIN
    HANDLE fd = INVALID_HANDLE_VALUE;
    bool open() const { return fd != INVALID_HANDLE_VALUE; }
    void close() {
        if (open())
            CloseHandle(fd);
        fd = INVALID_HANDLE_VALUE;
    }
    bool connect(const QString &name, int baud) {
        if (isolation::simulated())
            return false;
        if (!QRegularExpression(R"(^COM[1-9][0-9]{0,3}\z)").match(name).hasMatch())
            return false;
        const auto port = QStringLiteral("\\\\.\\") + name;
        fd = CreateFileW(reinterpret_cast<LPCWSTR>(port.utf16()), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                         OPEN_EXISTING, 0, nullptr);
        if (!open())
            return false;
        DCB dcb{};
        dcb.DCBlength = sizeof(dcb);
        COMMTIMEOUTS timeout{MAXDWORD, 0, 0, 0, 20};
        if (!GetCommState(fd, &dcb)) {
            close();
            return false;
        }
        dcb.BaudRate = baud;
        dcb.ByteSize = 8;
        dcb.Parity = NOPARITY;
        dcb.StopBits = ONESTOPBIT;
        dcb.fBinary = TRUE;
        dcb.fAbortOnError = FALSE;
        dcb.fParity = FALSE;
        dcb.fOutxCtsFlow = FALSE;
        dcb.fOutxDsrFlow = FALSE;
        dcb.fOutX = FALSE;
        dcb.fInX = FALSE;
        dcb.fNull = FALSE;
        if (!SetCommState(fd, &dcb) || !SetCommTimeouts(fd, &timeout)) {
            close();
            return false;
        }
        return true;
    }
    int read(char *p, int length) override {
        DWORD count = 0;
        return ReadFile(fd, p, DWORD(length), &count, nullptr) ? int(count) : -1;
    }
    int write(const QByteArray &b) override {
        DWORD count = 0;
        return WriteFile(fd, b.constData(), DWORD(b.size()), &count, nullptr) ? int(count) : -1;
    }
#else
    int fd = -1;
    termios original{};
    bool configured = false;
    bool open() const { return fd >= 0; }
    void close() {
        if (open()) {
            if (configured)
                ::tcsetattr(fd, TCSANOW, &original);
            ::close(fd);
        }
        fd = -1;
        configured = false;
    }
    bool connect(const QString &name, int baud) {
        if (isolation::simulated())
            return false;
        if (!QRegularExpression(R"(^/dev/(cu\.[\w.+-]+|tty[\w.+-]+|rfcomm[0-9]+|pts/[0-9]+)\z)")
                 .match(name)
                 .hasMatch())
            return false;
        fd = ::open(QFile::encodeName(name).constData(),
                    O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (!open())
            return false;
        if (!isatty(fd) || tcgetattr(fd, &original)) {
            close();
            return false;
        }
        auto options = original;
        cfmakeraw(&options);
        options.c_cflag &= ~(CSTOPB | PARENB | CSIZE);
#ifdef CRTSCTS
        options.c_cflag &= ~CRTSCTS;
#endif
        options.c_cflag |= CS8 | CLOCAL | CREAD;
        options.c_cc[VMIN] = 0;
        options.c_cc[VTIME] = 0;
        auto speed = baudCode(baud);
#ifndef Q_OS_MACOS
        if (!speed) {
            close();
            return false;
        }
#endif
        if (cfsetispeed(&options, speed ? speed : B9600) || cfsetospeed(&options, speed ? speed : B9600) ||
            tcsetattr(fd, TCSANOW, &options)) {
            close();
            return false;
        }
        configured = true;
#ifdef Q_OS_MACOS
        if (!speed) {
            speed_t value = baud;
            if (ioctl(fd, IOSSIOSPEED, &value) < 0) {
                close();
                return false;
            }
        }
#endif
        return true;
    }
    int read(char *p, int length) override {
        pollfd desc{fd, POLLIN, 0};
        if (::poll(&desc, 1, 0) > 0 && (desc.revents & (POLLNVAL | POLLHUP | POLLERR)))
            return -1;
        int n = int(::read(fd, p, size_t(length)));
        return n < 0 && (errno == EAGAIN || errno == EINTR) ? 0 : n;
    }
    int write(const QByteArray &b) override {
        int n = int(::write(fd, b.constData(), size_t(b.size())));
        return n < 0 && (errno == EAGAIN || errno == EINTR) ? 0 : n;
    }
#endif
    ~Port() override { close(); }
};

std::unique_ptr<SerialBridge::Transport> openNative(const QString &name, int rate) {
    auto port = std::make_unique<Port>();
    if (!port->connect(name, rate))
        return {};
    return port;
}
QStringList decodeC(QByteArray &buf) {
    QStringList out;
    while (!buf.isEmpty()) {
        int first = buf.indexOf(char(0x8f));
        if (first < 0) {
            buf.clear();
            break;
        }
        buf.remove(0, first);
        if (buf.size() < 2)
            break;
        auto value = [&](int i) { return int(quint8(buf.at(i))); };
        const int id = value(1);
        const int size = id == 1 ? 11 : id == 2 ? 4 : id == 3 || id == 4 ? 7 : 0;
        if (!size) {
            buf.remove(0, 1);
            continue;
        }
        if (buf.size() < size)
            break;
        if (value(size - 1) != 0xf8) {
            buf.remove(0, 1);
            continue;
        }
        auto triple = [&](int i) { return (value(i) << 16) | (value(i + 1) << 8) | value(i + 2); };
        QStringList fields;
        if (id == 1)
            fields = {QString::number(value(6)), QString::number(triple(7)), QString::number(value(2)),
                      QString::number(triple(3))};
        else if (id == 2)
            fields << QString::number(value(2) - 100);
        else
            for (int i = 2; i <= 5; ++i)
                fields << QString::number(value(i));
        out << QString("C  ·  帧 %1    %2").arg(id).arg(fields.join(", "));
        buf.remove(0, size);
    }
    return out;
}
} // namespace

QString SerialBridge::portName(const QString &input) {
    auto name = input.trimmed();
#ifdef Q_OS_WIN
    if (name.startsWith("COM", Qt::CaseInsensitive))
        name = name.toUpper();
#endif
    return name;
}

struct SerialBridge::Impl {
    std::array<std::unique_ptr<Transport>, 4> handles;
    std::array<QString, 4> names;
    OpenPort openPort;
    std::array<QPushButton *, 4> toggle{};
    std::array<QLabel *, 4> states{};
    std::array<qint64, 4> totals{};
    QList<QComboBox *> ports, rates;
    QCheckBox *relay;
    bool forwarding = false;
    QPlainTextEdit *history;
    QTimer timer;
    QByteArray pending, partial;
    Store &store;
    static QString key(int i) { return QString(QChar('A' + i)); }
    Impl(SerialBridge *view, const QList<QComboBox *> &p, const QList<QComboBox *> &b, Store &db,
         OpenPort opener)
        : openPort(opener ? std::move(opener) : OpenPort(openNative)), ports(p), rates(b), store(db) {
        auto *layout = new QVBoxLayout(view);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *grid = new QGridLayout;
        layout->addLayout(grid);
        for (int i = 0; i < 4; ++i) {
            auto *button = toggle[i] = new QPushButton("打开 " + key(i));
            button->setObjectName("serialToggle" + key(i));
            states[i] = new QLabel("未打开");
            states[i]->setObjectName("serialStatus" + key(i));
            grid->addWidget(button, i / 2, 2 * (i % 2));
            grid->addWidget(states[i], i / 2, 2 * (i % 2) + 1);
            QObject::connect(button, &QPushButton::clicked, view, [this, i] {
                if (handles[i]) {
                    close(i);
                    return;
                }
                const auto port = portName(ports[i]->currentText());
                if (port.isEmpty()) {
                    states[i]->setText("请先选择端口");
                    return;
                }
                for (const auto &name : names)
                    if (name == port) {
                        states[i]->setText("该端口已打开");
                        return;
                    }
                handles[i] = openPort(port, rates[i]->currentText().toInt());
                if (!handles[i]) {
                    states[i]->setText("打开失败，请检查权限或波特率");
                    return;
                }
                names[i] = port;
                if (i != 2)
                    relay->setChecked(false);
                ports[i]->setEnabled(false);
                rates[i]->setEnabled(false);
                totals[i] = 0;
                toggle[i]->setText("关闭 " + key(i));
                states[i]->setText("已打开");
                store.log("系统", "打开通信串口 " + key(i));
                update();
                timer.start(20);
            });
        }
        relay = new QCheckBox("将 A、B 的原始输入转发至 D");
        relay->setObjectName("serialRelay");
        relay->setEnabled(false);
        auto *clear = new QPushButton("清空接收记录");
        clear->setObjectName("serialClear");
        auto *stop = new QPushButton("全部关闭");
        stop->setObjectName("serialCloseAll");
        auto *line = new QHBoxLayout;
        line->addWidget(relay);
        line->addStretch();
        line->addWidget(clear);
        line->addWidget(stop);
        layout->addLayout(line);
        history = new QPlainTextEdit;
        history->setReadOnly(true);
        history->setObjectName("serialData");
        history->setPlaceholderText("C 口按原版的四种帧类型解析。A、B 口显示收到的字节。");
        history->setMaximumBlockCount(180);
        history->setMinimumHeight(94);
        layout->addWidget(history);
        QObject::connect(clear, &QPushButton::clicked, history, &QPlainTextEdit::clear);
        QObject::connect(stop, &QPushButton::clicked, view, &SerialBridge::closePorts);
        QObject::connect(relay, &QCheckBox::toggled, view, [this, view](bool on) {
            pending.clear();
            forwarding = false;
            if (!on) {
                store.log("系统", "关闭串口转发");
                return;
            }
            // Do not forward any bytes during the nested confirmation event loop.
            relay->setEnabled(false);
            const bool confirmed =
                QMessageBox::question(
                    view, "打开串口转发",
                    "将 A、B 当前接收的数据原样写入 D 口。请确认外设、波特率及接线正确。继续？",
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
            if (!confirmed || !handles[3] || (!handles[0] && !handles[1]))
                relay->setChecked(false);
            update();
            forwarding = confirmed && relay->isChecked();
            if (forwarding)
                store.log("系统", "打开串口转发");
        });
        QObject::connect(&timer, &QTimer::timeout, view, [this] { pollPorts(); });
    }
    void update() {
        bool any = false;
        for (auto &h : handles)
            any |= bool(h);
        if (!any)
            timer.stop();
        const bool possible = handles[3] && (handles[0] || handles[1]);
        if (!possible)
            relay->setChecked(false);
        relay->setEnabled(possible);
    }
    void close(int i, bool error = false) {
        if (!handles[i])
            return;
        handles[i].reset();
        names[i].clear();
        ports[i]->setEnabled(true);
        rates[i]->setEnabled(true);
        if (i == 2)
            partial.clear();
        else {
            pending.clear();
            relay->setChecked(false);
        }
        toggle[i]->setText("打开 " + key(i));
        states[i]->setText(error ? "端口断开" : "已关闭");
        store.log("系统", QString(error ? "通信串口 %1 已断开" : "关闭通信串口 %1").arg(key(i)));
        update();
    }
    void pollPorts() {
        QStringList lines;
        for (int i = 0; i < 4; ++i) {
            if (!handles[i])
                continue;
            char bytes[8192];
            int n = handles[i]->read(bytes, sizeof(bytes));
            if (n < 0) {
                close(i, true);
                continue;
            }
            if (!n)
                continue;
            QByteArray data(bytes, n);
            totals[i] += n;
            states[i]->setText(QString("已收到 %1 字节").arg(totals[i]));
            if (i == 2) {
                partial += data;
                lines += decodeC(partial);
            } else if (i < 2) {
                lines << key(i) + "   " + QString::fromLatin1(data.left(48).toHex(' ')) +
                             (n > 48 ? " …" : "");
                if (forwarding) {
                    if (pending.size() + n > 65536) {
                        relay->setChecked(false);
                        lines << "转发积压，已停止转发。";
                    } else
                        pending += data;
                }
            }
        }
        if (!pending.isEmpty() && handles[3] && forwarding) {
            auto n = handles[3]->write(pending);
            if (n < 0)
                close(3, true);
            else
                pending.remove(0, n);
        }
        if (!lines.isEmpty())
            history->appendPlainText(lines.mid(qMax(0, int(lines.size()) - 180)).join('\n'));
    }
};
SerialBridge::SerialBridge(const QList<QComboBox *> &ports, const QList<QComboBox *> &rates, Store &db,
                           QWidget *parent, OpenPort openPort)
    : QWidget(parent), impl(new Impl(this, ports, rates, db, std::move(openPort))) {
}
SerialBridge::~SerialBridge() = default;
void SerialBridge::closePorts() {
    for (int i = 0; i < 4; ++i)
        impl->close(i);
}
