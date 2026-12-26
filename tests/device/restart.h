#pragma once
#include "desk/ConsoleStyle.h"
#include "desk/Language.h"
#include "desk/Workbench.h"
#include <QSaveFile>
#include <QThread>

namespace restart_test {
// A fresh instance of the test program is launched by the real restart button.
// Keep both its settings and its empty work database inside the parent's sandbox.
inline int reopened() {
    const auto name = qEnvironmentVariable("TOFU6_TEST_RESTART");
    const auto folder = qEnvironmentVariable("TOFU6_TEST_RESTART_DIR");
    if (name.isEmpty() || folder.isEmpty() || !QDir(folder).exists()) {
        qWarning() << "Child probe failed" << __LINE__;
        return 1;
    }
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder);
    if (QSettings().value("probe").toString() != name) {
        qWarning() << "Child probe failed" << __LINE__;
        return 1;
    }
    ui::installLanguage();
    console::theme();
    Store child(QDir(folder).filePath("restart.sqlite"));
    if (!child.error.isEmpty()) {
        qWarning() << "Child probe failed" << __LINE__;
        return 1;
    }
    Workbench window(child, 0, false);
    window.show();
    qApp->processEvents();
    auto *button = window.findChild<QAbstractButton *>("goto系统设置");
    if (!button || !button->isVisible() || button->text() != "Setup") {
        qWarning() << "Child probe failed" << __LINE__;
        return 1;
    }
    window.close();
    // Publish the complete result atomically. A short-lived child can close
    // a Windows named pipe before its parent has finished reading the PID.
    QSaveFile result(QDir(folder).filePath("restart-result.txt"));
    const auto record = name.toUtf8() + '\n' + QByteArray::number(QCoreApplication::applicationPid());
    if (!result.open(QIODevice::WriteOnly) || result.write(record) != record.size() || !result.commit()) {
        qWarning() << "Child probe failed" << result.errorString();
        return 1;
    }
    return 0;
}

inline bool verify(const QString &path) {
    const auto key = "tofu6-" + QUuid::createUuid().toString(QUuid::Id128).left(20);
    QFile result(QDir(path).filePath("restart-result.txt"));
    if (result.exists())
        return false;
    Store store(QDir(path).filePath("restart.sqlite"));
    if (!store.error.isEmpty()) {
        qWarning() << "Restart failed" << __LINE__;
        return false;
    }
    Workbench window(store, 10, false);
    window.show();
    qApp->processEvents();
    auto *button = window.findChild<QPushButton *>("appRestart");
    auto *language = window.findChild<QComboBox *>("desktop/language");
    if (!button || !button->isVisible() || !button->isEnabled() || !language) {
        qWarning() << "Restart failed" << __LINE__;
        return false;
    }
    language->setCurrentIndex(1);
    QSettings().setValue("probe", key);
    qputenv("TOFU6_TEST_RESTART", key.toUtf8());
    qputenv("TOFU6_TEST_RESTART_DIR", path.toUtf8());
    bool confirmed = false;
    QTimer::singleShot(50, &window, [&] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            return;
        confirmed = box->text().contains("重新打开指挥系统") && box->button(QMessageBox::Yes);
        if (confirmed)
            box->button(QMessageBox::Yes)->click();
        else
            box->reject();
    });
    button->click();
    qunsetenv("TOFU6_TEST_RESTART_DIR");
    qunsetenv("TOFU6_TEST_RESTART");
    if (!confirmed || window.isVisible()) {
        qWarning() << "Restart dialog rejected or old window still visible";
        return false;
    }
    QElapsedTimer deadline;
    deadline.start();
    while (!result.exists() && deadline.elapsed() < 15000)
        QThread::msleep(20);
    if (!result.open(QIODevice::ReadOnly) || result.readLine().trimmed() != key.toUtf8()) {
        qWarning() << "Restart child did not confirm the current probe" << result.errorString();
        return false;
    }
    const auto pid = result.readAll().trimmed().toLongLong();
    if (pid <= 0 || pid == QCoreApplication::applicationPid()) {
        qWarning() << "Restart failed" << __LINE__;
        return false;
    }
    QSettings().clear();
    qInfo() << "PASS restart accepted, old window closed, new process opened with English navigation" << pid;
    return true;
}
} // namespace restart_test
