// Use actual pseudo-terminal pairs. No serial device or USB connection is accessed.
#include "desk/Workbench.h"
#include "desk/ConsoleStyle.h"
#include <array>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>

namespace {
void spin(int ms) {
    QEventLoop l;
    QTimer::singleShot(ms, &l, &QEventLoop::quit);
    l.exec();
}
bool until(std::function<bool()> f) {
    for (int i = 0; i < 90; ++i) {
        if (f())
            return true;
        spin(20);
    }
    return f();
}
#define CHECK(e)                                                                                             \
    do {                                                                                                     \
        if (!(e)) {                                                                                          \
            qCritical() << "serial error" << __LINE__ << #e;                                                 \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
struct Pair {
    int fd = -1;
    QString name;
    bool create() {
        fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd < 0 || grantpt(fd) || unlockpt(fd))
            return false;
        name = QString::fromLocal8Bit(ptsname(fd));
        return !name.isEmpty();
    }
    bool writeHex(const QByteArray &hex) {
        auto bytes = QByteArray::fromHex(hex);
        return ::write(fd, bytes.data(), bytes.size()) == bytes.size();
    }
    QByteArray readHex() {
        char data[100];
        auto n = ::read(fd, data, sizeof(data));
        return n > 0 ? QByteArray(data, n).toHex() : QByteArray();
    }
    void release() {
        if (fd >= 0)
            ::close(fd);
        fd = -1;
    }
    ~Pair() { release(); }
};
} // namespace
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    CHECK(argc == 2 && tmp.isValid() && QDir().mkpath(app.arguments()[1]));
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Serial");
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    std::array<Pair, 4> pairs;
    Store s(tmp.filePath("devices.sqlite"));
    Workbench w(s, 14, true);
    w.resize(1110, 700);
    w.show();
    spin(80);
    auto click = [&](QString id) {
        auto *b = w.findChild<QAbstractButton *>("serial" + id);
        if (!b || !b->isEnabled() || !b->isVisible())
            return false;
        b->click();
        spin(25);
        return true;
    };
    auto set = [&](QString port, QString name) {
        w.findChild<QComboBox *>("serialPort" + port)->setEditText(name);
    };
    auto status = [&](QString port) { return w.findChild<QLabel *>("serialStatus" + port)->text(); };
    auto answer = [&](QMessageBox::StandardButton yes) {
        QTimer::singleShot(30, &w, [yes] {
            if (auto *m = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                m->button(yes)->click();
        });
    };
    set("A", "/tmp/invalid");
    CHECK(click("ToggleA") && status("A").contains("失败"));
    for (int i = 0; i < 4; ++i) {
        CHECK(pairs[i].create());
        set(QString(QChar('A' + i)), pairs[i].name);
    }
    CHECK(click("Save") && QSettings().value("serial/portA").toString() == pairs[0].name);
    for (const QString &k : QStringList{"A", "B", "C", "D"}) {
        CHECK(click("Toggle" + k) && status(k) == "已打开");
    }
    auto *history = w.findChild<QPlainTextEdit *>("serialData");
    auto *relay = w.findChild<QCheckBox *>("serialRelay");
    CHECK(!relay->isChecked() && pairs[0].writeHex("010203"));
    CHECK(until([&] { return history->toPlainText().contains("01 02 03"); }));
    CHECK(pairs[3].readHex().isEmpty());
    answer(QMessageBox::No);
    CHECK(click("Relay") && !relay->isChecked());
    answer(QMessageBox::Yes);
    CHECK(click("Relay") && relay->isChecked());
    CHECK(pairs[0].writeHex("00110df8") && until([&] { return pairs[3].readHex() == "00110df8"; }));
    CHECK(pairs[1].writeHex("def1") && until([&] { return pairs[3].readHex() == "def1"; }));
    CHECK(pairs[2].writeHex("00408f998f01010000"));
    spin(70);
    CHECK(!history->toPlainText().contains("帧 1"));
    CHECK(pairs[2].writeHex("0402000102f88f0263f88f0301020304f88f0405060708f8"));
    CHECK(until([&] { return history->toPlainText().contains("5, 6, 7, 8"); }));
    const auto text = history->toPlainText();
    CHECK(text.contains("2, 258, 1, 4") && text.contains("-1") && text.contains("1, 2, 3, 4"));
    CHECK(w.grab().save(app.arguments()[1] + "/serial.png"));
    CHECK(click("Clear") && history->toPlainText().isEmpty());
    CHECK(click("ToggleD") && !relay->isChecked() && !relay->isEnabled());
    CHECK(click("ToggleD") && !relay->isChecked());
    pairs[0].release();
    CHECK(until([&] { return status("A").contains("断开"); }));
    CHECK(click("ToggleC") && click("ToggleB") && click("CloseAll") && status("D") == "已关闭");
    CHECK(click("ToggleB") && status("B") == "已打开");
    w.close();
    CHECK(status("B") == "已关闭");
    qInfo() << "PASS 4 serial PTYs: open, no implicit relay, cancel, raw A/B to D, split C frames 1-4, "
               "clear, unplug and stop";
    return 0;
}
