#include "DeviceSettings.h"
#include "DevicePage.h"
#include "DeviceWire.h"

#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <csignal>
#include <cstdio>
#ifdef Q_OS_WIN
#include <io.h>
#include <qt_windows.h>
#else
#include <cerrno>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
volatile std::sig_atomic_t interrupted = 0;
void interrupt(int) {
    interrupted = 1;
}

// Opt-in lifetime of a scripted query. Never read the password here or block
// the Qt event loop waiting for a writer. A terminal or plain file is invalid.
enum class PipeState { Open, Closed, Invalid };
PipeState inputPipe() {
#ifdef Q_OS_WIN
    const auto handle = GetStdHandle(STD_INPUT_HANDLE);
    if (!handle || handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_PIPE)
        return PipeState::Invalid;
    DWORD available = 0;
    if (PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr))
        return PipeState::Open;
    const auto error = GetLastError();
    return error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED
               ? PipeState::Closed : PipeState::Invalid;
#else
    struct stat info{};
    if (fstat(STDIN_FILENO, &info) < 0 || !S_ISFIFO(info.st_mode))
        return PipeState::Invalid;
    // Darwin needs read interest to report a hangup on an anonymous pipe.
    pollfd input{STDIN_FILENO, POLLIN, 0};
    if (::poll(&input, 1, 0) < 0)
        return errno == EINTR ? PipeState::Open : PipeState::Invalid;
    if (input.revents & (POLLNVAL | POLLERR))
        return PipeState::Invalid;
    return input.revents & POLLHUP ? PipeState::Closed : PipeState::Open;
#endif
}

bool openInput(QFile &input) {
#ifdef Q_OS_WIN
    // MinGW and Qt can use different C runtimes. Never pass one runtime's
    // FILE* for stdin to the other. Both expose standard input as descriptor 0.
    constexpr int fd = 0;
    return !_isatty(fd) && input.open(fd, QIODevice::ReadOnly);
#else
    return !isatty(fileno(stdin)) && input.open(stdin, QIODevice::ReadOnly);
#endif
}

void printLine(const QByteArray &text, FILE *out = stdout) {
    std::fwrite(text.constData(), 1, size_t(text.size()), out);
    std::fputc('\n', out);
}
} // namespace

int DevicePage::cli(const QStringList &args) {
    using namespace CameraWire;
    QStringList options = args;
    const bool json = options.removeAll("--json") > 0;
    const QString verb = options.isEmpty() ? QString() : options.takeFirst();
    auto output = [json](const QJsonObject &report, const QString &text) {
        printLine(json ? QJsonDocument(report).toJson(QJsonDocument::Compact) : text.toUtf8());
    };
    auto problem = [&](const QString &text) {
        if (json)
            output({{"issue", text}, {"full", false}, {"loggedIn", false}}, text);
        else
            printLine(text.toUtf8(), stderr);
        return 2;
    };
    if (verb == "--self-test-device") {
        if (!test() || !testSettings())
            return 1;
        printLine("PASS 8888 frame encoding, decoding, 256 model values, checksum and Pelco-D stop");
        return 0;
    }
    if (verb == "demo" && options.isEmpty()) {
        const auto m = inspect(example(0x0B1E));
        const auto v = inspect(example(0x0E05));
        output({{"example", true}, {"replies", QJsonArray{m, v}}}, pretty(m) + "\n" + pretty(v));
        return 0;
    }
    QFile input;
    if (verb == "inspect") {
        auto text = options.join(' ');
        if (options.isEmpty()) {
            if (!openInput(input))
                return problem("请提供回包");
            const auto bytes = input.read(262145);
            if (bytes.size() > 262144)
                return problem("输入过长");
            text = QString::fromLatin1(bytes);
        }
        const auto result = inspect(fromHex(text));
        if (result.contains("issue"))
            return problem(result["issue"].toString());
        output(result, pretty(result));
        return 0;
    }
    if (verb != "query" || options.isEmpty())
        return problem("请提供命令和相机 IPv4 地址");
    const auto ip = canonical(options.takeFirst());
    if (ip.isEmpty())
        return problem("请提供单台设备的 IPv4 地址");
    const bool cancelOnEof = options.value(0) == "--cancel-on-eof";
    if (cancelOnEof) {
        options.removeFirst();
        const auto state = inputPipe();
        if (state == PipeState::Invalid)
            return problem("--cancel-on-eof 需要标准输入管道");
        if (state == PipeState::Closed)
            return 130;
    }
    QByteArray login;
    if (!options.isEmpty()) {
        if (options.size() != 3 || options[0] != "--user" || options[2] != "--password-stdin")
            return problem("账号登录需要 --user NAME --password-stdin");
        if (!openInput(input))
            return problem("密码请通过标准输入管道提供");
        QByteArray line = input.readLine(8196);
        if (cancelOnEof && inputPipe() != PipeState::Open) {
            line.fill(0);
            return 130;
        }
        if (line.endsWith('\n'))
            line.chop(1);
        if (line.endsWith('\r'))
            line.chop(1);
        const auto value = QString::fromUtf8(line);
        if (value.toUtf8() != line)
            return problem("密码输入应为 UTF-8 文本");
        login = loginPayload(ip, options[1], value);
        line.fill(0);
        if (login.isEmpty())
            return problem("账号和密码不能为空且应为 Latin-1 可表示字符");
    }

    if (cancelOnEof && inputPipe() != PipeState::Open)
        return 130;
    Session session;
    QEventLoop loop;
    QTimer signalPoll;
    interrupted = 0;
    const auto previous = std::signal(SIGINT, interrupt);
#ifdef SIGBREAK
    const auto previousBreak = std::signal(SIGBREAK, interrupt);
#endif
    connect(&signalPoll, &QTimer::timeout, &loop, [&] {
        if (cancelOnEof && inputPipe() != PipeState::Open)
            interrupted = 1;
        if (interrupted)
            session.cancel();
    });
    bool ended = false;
    connect(&session, &Session::ended, &loop, [&] {
        ended = true;
        loop.quit();
    });
    signalPoll.start(30);
    QJsonObject report{{"ip", ip}, {"loggedIn", false}};
    QStringList lines{ip + "  ·  TCP 8888"};
    connect(&session, &Session::response, &loop, [&](int cmd, const QByteArray &p, const QString &err) {
        if (!err.isEmpty()) {
            if (cmd == 0x0E05)
                report["versionIssue"] = err;
            else if (cmd == 0x0B1E)
                report["modelIssue"] = err;
            else
                report["issue"] = err;
            lines << (cmd ? commandName(cmd) : QString("连接")) + "    " + err;
        } else if (cmd == 0x0A01)
            report["loggedIn"] = true;
        else if (cmd == 0x0E05 || cmd == 0x0B1E) {
            const auto frame = inspect(encode(cmd, p));
            for (const auto &item : {"versions", "algorithmVersion", "combination", "bandText", "modelText"})
                if (frame.contains(item))
                    report[item] = frame[item];
            for (const auto &row : frame["fields"].toArray()) {
                auto field = row.toObject();
                lines << field["name"].toString() + "    " + field["value"].toString();
            }
        }
    });
    session.start(ip, 8888, login, false);
    if (!interrupted && !ended)
        loop.exec();
    std::signal(SIGINT, previous);
#ifdef SIGBREAK
    std::signal(SIGBREAK, previousBreak);
#endif
    if (interrupted)
        return 130;
    const bool versions = report.contains("versions"), models = report.contains("combination");
    if (report.contains("versionIssue") && !models && !report.contains("modelIssue"))
        report["modelIssue"] = "未读取";
    report["full"] = versions && models;
    report["timestamp"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    if (models || versions)
        lines << "选项和版本无法确定网络架构或当前权重。";
    output(report, lines.join('\n'));
    return versions && models ? 0 : versions || models ? 3 : 1;
}
