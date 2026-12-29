#pragma once

#include <QList>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QThread>
#include <atomic>
#include <chrono>
#include <functional>
#include <utility>

// Only for manual, silent Windows HTTP recordings. Keep draining stdout
// even when the GUI thread is busy opening another channel's playback.
namespace media {
class HttpRecording final : public QThread {
  public:
    using Clock = std::chrono::steady_clock;
    struct Block {
        Clock::time_point received;
        QByteArray bytes;
    };

    HttpRecording(QObject *owner, QString program, QStringList arguments, QByteArray input,
                  QProcessEnvironment environment)
        : QThread(owner), program(std::move(program)), arguments(std::move(arguments)),
          input(std::move(input)), environment(std::move(environment)) {}

    // Called only in the owner's thread. A queued read is only a notification,
    // not the boundary. Never poll the process after the stop request.
    std::function<void()> ready;
    QList<Block> take(Clock::time_point before = Clock::time_point::max()) {
        QMutexLocker guard(&mutex);
        QList<Block> result;
        if (queue.empty() || queue.back().received < before) {
            result.swap(queue);
            buffered = 0;
        } else {
            while (!queue.empty() && queue.front().received < before) {
                buffered -= queue.front().bytes.size();
                result.append(queue.takeFirst());
            }
        }
        return result;
    }

    void cancel() {
        canceled.store(true);
        quit();
    }
    void setInput(const QUrl &url, int timeoutMs) {
        const auto path = url.path().toLower();
        if (url.scheme() == "http" && url.userInfo().isEmpty() && !url.hasQuery() &&
            (path.endsWith(".mjpg") || path.endsWith(".mjpeg"))) {
            direct = url;
            timeout = qBound(500, timeoutMs, 30000);
            forwarding.store(true);
        }
    }
    bool forwardsJpeg() const { return forwarding.load(); }
    bool stopInput() {
        if (closed.exchange(true))
            return false;
        quit();
        return true;
    }

    bool failed = false; // Read only after wait() joins the worker.

  private:
    void drain(QProcess &process) {
        if (failed)
            return;
        bool notify = false;
        {
            // A stop-time snapshot cannot slip between removing bytes from
            // the process and publishing the corresponding block. Timestamp
            // after reading so a concurrent stop errs on the earlier side.
            QMutexLocker guard(&mutex);
            auto chunk = process.readAllStandardOutput();
            if (chunk.isEmpty())
                return;
            const auto received = Clock::now();
            if (queue.size() >= 1024 || chunk.size() > 16 * 1024 * 1024 - buffered) {
                failed = true;
                quit();
                return;
            }
            notify = queue.empty();
            buffered += chunk.size();
            queue.append(Block{received, std::move(chunk)});
        }
        if (notify)
            QMetaObject::invokeMethod(this, [this] {
                if (ready)
                    ready();
            }, Qt::QueuedConnection);
    }

    // For named, public HTTP MJPEG streams the muxer can be fed through
    // stdin. Close the pipe at Stop, without waiting for a later camera frame
    // to release the previous fragment. Only forward complete JPEG parts.
    void receive(QProcess &process) {
        QNetworkAccessManager manager;
        QNetworkRequest request(direct);
        request.setTransferTimeout(timeout);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
        auto *reply = manager.get(request);
        reply->setReadBufferSize(2 * 1024 * 1024);
        QByteArray buffer;
        bool started = false, retry = false;
        {
            QObject scope;
            connect(reply, &QNetworkReply::finished, &scope, [this] { quit(); });
            connect(reply, &QNetworkReply::readyRead, &scope, [&] {
                if (closed.load() || canceled.load() || failed || retry)
                    return;
                if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
                    return;
                buffer.append(reply->readAll());
                if (closed.load())
                    return;
                constexpr int limit = 16 * 1024 * 1024;
                while (!buffer.isEmpty()) {
                    const auto prefix = QByteArrayView(buffer).first(qMin<qsizetype>(buffer.size(), 16388));
                    const auto crlf = prefix.indexOf("\r\n\r\n");
                    const auto lf = prefix.indexOf("\n\n");
                    const bool unixEnd = lf >= 0 && (crlf < 0 || lf < crlf);
                    const auto sep = unixEnd ? lf : crlf;
                    const int gap = unixEnd ? 2 : 4;
                    if (sep < 0 && buffer.size() < 16384)
                        return;
                    int size = 0;
                    if (sep > 0 && sep < 16384) {
                        const auto headers = buffer.left(sep).split('\n');
                        for (const auto &line : headers)
                            if (line.toLower().startsWith("content-length:"))
                                size = line.mid(15).trimmed().toInt();
                    }
                    if (size >= 5 && size <= limit && buffer.size() < sep + gap + size)
                        return;
                    const auto jpeg = size >= 5 && size <= limit
                                          ? QByteArrayView(buffer).sliced(sep + gap, size)
                                          : QByteArrayView{};
                    if (!jpeg.startsWith("\xff\xd8\xff") || !jpeg.endsWith("\xff\xd9")) {
                        // A suffix alone does not guarantee length-delimited
                        // multipart input. Retry the ordinary demuxer only if
                        // no frame has entered the output stream.
                        retry = !started;
                        failed = started;
                        return quit();
                    }
                    if (!started) {
                        const int first = arguments.indexOf("-protocol_whitelist");
                        const int map = arguments.indexOf("-map");
                        const int flags = arguments.indexOf("-movflags");
                        if (first < 0 || map <= first || flags <= map || flags + 1 >= arguments.size()) {
                            failed = true;
                            return quit();
                        }
                        auto args = arguments;
                        args[flags + 1] += "+skip_trailer";
                        args = args.mid(0, first) +
                               QStringList{"-protocol_whitelist", "pipe", "-f", "mpjpeg", "-probesize", "32",
                                           "-i", "pipe:0"} +
                               args.mid(map);
                        started = true;
                        process.start(program, args);
                    }
                    const auto header = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                                        QByteArray::number(size) + "\r\n\r\n";
                    if (process.bytesToWrite() > limit - size || process.write(header) != header.size() ||
                        process.write(jpeg.data(), size) != size || process.write("\r\n", 2) != 2) {
                        failed = true;
                        return quit();
                    }
                    buffer.remove(0, sep + gap + size);
                }
            });
            if (!closed.load() && !canceled.load())
                exec();
        }
        reply->abort();
        if (retry && !closed.load() && !canceled.load())
            forwarding.store(false);
        if (started && !failed && !canceled.load() && process.state() != QProcess::NotRunning) {
            process.closeWriteChannel();
            process.waitForFinished(500);
        }
    }

    void run() override {
        if (canceled.load())
            return;
        QProcess process;
        process.setProcessEnvironment(environment);
        process.setStandardErrorFile(QProcess::nullDevice());
        connect(&process, &QProcess::readyReadStandardOutput, &process, [&] { drain(process); });
        connect(&process, &QProcess::errorOccurred, &process, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart || error == QProcess::ReadError) {
                failed = true;
                quit();
            }
        });
        connect(&process, &QProcess::finished, &process, [this] { quit(); });
        if (forwardsJpeg())
            receive(process);
        if (!forwardsJpeg() && !closed.load() && !canceled.load()) {
            process.start(program, arguments);
            if (process.state() != QProcess::NotRunning && !canceled.load()) {
                if (!input.isEmpty())
                    process.write(input);
                input.clear();
                process.closeWriteChannel();
                if (!canceled.load() && !failed)
                    exec();
            }
        }
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(400);
        }
        drain(process);
    }

    QUrl direct;
    int timeout = 0;
    std::atomic_bool forwarding{false}, closed{false};
    const QString program;
    const QStringList arguments;
    QByteArray input;
    const QProcessEnvironment environment;
    QMutex mutex;
    QList<Block> queue;
    qsizetype buffered = 0;
    std::atomic_bool canceled{false};
};
} // namespace media
