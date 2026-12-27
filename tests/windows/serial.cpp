// Exercise the real relay, timers and serial UI. No COM handle or driver is opened.
#include "desk/SerialBridge.h"
#include "desk/Store.h"
#include <array>
#include <cstring>

namespace {
struct Wire {
    QByteArray input, output;
    bool connected = true, busy = false, opened = false;
};

struct Loopback final : SerialBridge::Transport {
    Wire &wire;
    explicit Loopback(Wire &w) : wire(w) { wire.opened = true; }
    ~Loopback() override { wire.opened = false; }
    int read(char *data, int length) override {
        if (!wire.connected)
            return -1;
        const auto n = qMin(length, int(wire.input.size()));
        if (n)
            std::memcpy(data, wire.input.constData(), size_t(n));
        wire.input.remove(0, n);
        return n;
    }
    int write(const QByteArray &data) override {
        if (wire.busy)
            return 0;
        // Model a partial write. The next timer tick must send the remaining bytes exactly once.
        auto part = data.left(2);
        wire.output += part;
        return int(part.size());
    }
};

bool until(const std::function<bool()> &ready) {
    for (int i = 0; i < 100 && !ready(); ++i) {
        QEventLoop loop;
        QTimer::singleShot(20, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return ready();
}

#define CHECK(x) do { if (!(x)) { qCritical() << "serial test failed" << __LINE__ << #x; return 1; } } while (false)
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("WindowsSerial");
    QTemporaryDir dir;
    CHECK(dir.isValid());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, dir.path());
    Store store(dir.filePath("serial.sqlite"));
    CHECK(store.error.isEmpty());
    std::array<Wire, 4> wires;
    QWidget holder;
    QList<QComboBox *> ports, rates;
    for (int i = 0; i < 4; ++i) {
        auto *port = new QComboBox(&holder), *rate = new QComboBox(&holder);
        port->setEditable(true);
        port->setEditText(QString(" com%1 ").arg(101 + i));
        rate->addItem(i == 2 ? "115200" : "9600");
        ports << port;
        rates << rate;
    }
    auto open = [&](const QString &name, int rate) -> std::unique_ptr<SerialBridge::Transport> {
        for (int i = 0; i < 4; ++i)
            if (name == QString("COM%1").arg(101 + i) && rate == (i == 2 ? 115200 : 9600))
                return std::make_unique<Loopback>(wires[i]);
        return {};
    };
    SerialBridge view(ports, rates, store, nullptr, open);
    view.show();
    app.processEvents();
    auto click = [&](const QString &key) {
        auto *b = view.findChild<QAbstractButton *>("serial" + key);
        if (!b || !b->isEnabled() || !b->isVisible())
            return false;
        b->click();
        return true;
    };
    auto state = [&](const QString &key) { return view.findChild<QLabel *>("serialStatus" + key)->text(); };
    auto *relay = view.findChild<QCheckBox *>("serialRelay");
    auto *history = view.findChild<QPlainTextEdit *>("serialData");
    CHECK(relay && history && !relay->isEnabled());
    CHECK(click("ToggleA") && wires[0].opened);
    ports[1]->setEditText("COM101");
    CHECK(click("ToggleB") && state("B").contains("已打开") && !wires[1].opened && ports[1]->isEnabled());
    ports[1]->setEditText("COM102");
    CHECK(click("ToggleB") && click("ToggleC") && click("ToggleD"));
    CHECK(wires[1].opened && wires[2].opened && wires[3].opened && !relay->isChecked());
    wires[0].input = QByteArray::fromHex("010203");
    CHECK(until([&] { return history->toPlainText().contains("01 02 03"); }));
    CHECK(wires[3].output.isEmpty());
    auto confirm = [&](QMessageBox::StandardButton answer) {
        QTimer::singleShot(50, &view, [answer] {
            if (auto *m = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                m->button(answer)->click();
        });
        return click("Relay");
    };
    CHECK(confirm(QMessageBox::No) && !relay->isChecked());
    CHECK(confirm(QMessageBox::Yes) && relay->isChecked());
    wires[0].input = QByteArray::fromHex("00110df8");
    wires[1].input = QByteArray::fromHex("def1");
    CHECK(until([&] { return wires[3].output.toHex() == "00110df8def1"; }));
    wires[2].input = QByteArray::fromHex("00408f998f01010000");
    CHECK(until([&] { return wires[2].input.isEmpty(); }));
    CHECK(!history->toPlainText().contains("帧 1"));
    wires[2].input = QByteArray::fromHex("0402000102f88f0263f88f0301020304f88f0405060708f8");
    CHECK(until([&] { return history->toPlainText().contains("5, 6, 7, 8"); }));
    auto log = history->toPlainText();
    CHECK(log.contains("2, 258, 1, 4") && log.contains("-1") && log.contains("1, 2, 3, 4"));
    CHECK(click("Clear") && history->toPlainText().isEmpty());
    wires[3].busy = true;
    wires[0].input = QByteArray(65537, 'X');
    CHECK(until([&] { return !relay->isChecked(); }));
    CHECK(history->toPlainText().contains("积压"));
    wires[3].busy = false;
    CHECK(click("ToggleD") && !relay->isEnabled() && !wires[3].opened);
    CHECK(click("ToggleD") && !relay->isChecked() && confirm(QMessageBox::Yes));
    wires[0].connected = false;
    CHECK(until([&] { return state("A").contains("断开"); }));
    CHECK(!relay->isChecked() && !wires[0].opened && wires[3].output.toHex() == "00110df8def1");
    CHECK(click("CloseAll"));
    for (auto &wire : wires)
        CHECK(!wire.opened);
    qInfo() << "PASS Windows virtual serial A-D, duplicate names, cancel, partial writes, split C frames,"
               " queue limit, disconnect and close";
    return 0;
}
