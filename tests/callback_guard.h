#pragma once
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLockFile>
#include <QTimer>

// RUN_SERIAL applies only within a single CTest invocation. The protocol
// specifies port 5555, so separate build trees must also serialize this
// section. Keep the simulated peers' event loops responsive while waiting.
class CallbackGuard {
    QLockFile lock{QDir::temp().filePath("tofu6-test-loopback-5555.lock")};

  public:
    bool acquire() {
        QElapsedTimer timer;
        timer.start();
        while (!lock.tryLock()) {
            if (lock.error() != QLockFile::LockFailedError || timer.elapsed() >= 15000)
                return false;
            QEventLoop loop;
            QTimer::singleShot(50, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return true;
    }
    void release() { lock.unlock(); }
};
