#include "desk/ConsoleStyle.h"
#include "desk/Access.h"
#include <QtNetwork>
#include <QtWidgets>

namespace {
void spin(int ms) {
    QEventLoop l;
    QTimer::singleShot(ms, &l, &QEventLoop::quit);
    l.exec();
}
bool waitUntil(std::function<bool()> ready, int ms = 3000) {
    QElapsedTimer t;
    t.start();
    while (!ready() && t.elapsed() < ms)
        spin(20);
    return ready();
}
#define ASSERT_OK(e)                                                                                         \
    do {                                                                                                     \
        if (!(e)) {                                                                                          \
            qCritical() << "failure at" << __LINE__ << #e;                                                   \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
struct Simulator {
    QUdpSocket server;
    QSet<QString> ids;
    QStringList variants;
    bool silent = false;
    void read() {
        while (server.hasPendingDatagrams()) {
            const auto p = server.receiveDatagram();
            const auto xml = p.data();
            if (!p.senderAddress().isLoopback() || xml.contains("Password") || xml.contains("Username"))
                continue;
            QXmlStreamReader reader(xml);
            QString id, type;
            while (!reader.atEnd()) {
                reader.readNext();
                if (!reader.isStartElement())
                    continue;
                if (reader.name().toString() == "MessageID")
                    id = reader.readElementText();
                else if (reader.name().toString() == "Types")
                    type = reader.readElementText().section(':', -1);
            }
            if (reader.hasError() || id.isEmpty() || ids.contains(id))
                continue;
            ids.insert(id);
            variants.append(type + (xml.contains("ReplyTo") ? "+reply" : ""));
            if (silent)
                continue;
            auto reply = [&](QString responseID, QString addr) {
                const auto packet =
                    QString("<Envelope><Header><RelatesTo>%1</RelatesTo></Header><Body><ProbeMatches>"
                            "<ProbeMatch><XAddrs>%2</XAddrs></ProbeMatch></ProbeMatches></Body></Envelope>")
                        .arg(responseID, addr)
                        .toUtf8();
                server.writeDatagram(packet, p.senderAddress(), p.senderPort());
            };
            QString addr = "http://127.0.0.1:8000/onvif/device_service";
            reply(id + "-stale", addr);
            reply(id, "http://127.0.0.2:8000/other");
            reply(id, addr);
            reply(id, addr);
        }
    }
};
bool exercise(QDialog *dialog, Simulator &s, bool multi, const QString &dir) {
    auto b = [&](QString name) { return dialog->findChild<QPushButton *>("search" + name); };
    auto tap = [&](QString name) {
        auto *w = b(name);
        if (!w || !w->isEnabled() || !w->isVisible())
            return false;
        w->click();
        return true;
    };
    auto *ip = dialog->findChild<QLineEdit *>("searchDeviceIP");
    auto *table = dialog->findChild<QTableWidget *>("searchResults");
    auto *mask = dialog->findChild<QComboBox *>("searchFilter");
    auto *interval = dialog->findChild<QSpinBox *>("searchInterval");
    auto *clear = dialog->findChild<QCheckBox *>("searchClear");
    ASSERT_OK(ip && table && mask && interval && clear);
    ip->setText("bad ip");
    ASSERT_OK(tap("One") && b("One")->isEnabled() && !b("Stop")->isEnabled());
    ip->setText("127.0.0.1");
    if (multi) {
        interval->setValue(120);
        mask->setCurrentText(":8000");
        ASSERT_OK(tap("All") && !b("One")->isEnabled());
        ASSERT_OK(waitUntil([&] { return s.variants.size() == 4 && b("One")->isEnabled(); }));
        ASSERT_OK(s.variants == QStringList({"NetworkVideoTransmitter", "Device", "Device+reply",
                                             "NetworkVideoDisplay+reply"}));
        ASSERT_OK(table->rowCount() == 1);
        clear->click();
        s.silent = true;
        ASSERT_OK(tap("All") && waitUntil([&] { return s.ids.size() == 5; }) && tap("Stop"));
        spin(310);
        ASSERT_OK(s.ids.size() == 5 && table->rowCount() == 1);
        table->clearSelection();
        ASSERT_OK(!b("Pick")->isEnabled());
        ASSERT_OK(tap("SelectAll") && b("Pick")->isEnabled());
        ASSERT_OK(dialog->grab().save(dir + "/discovery.png"));
    } else {
        s.silent = false;
        mask->setCurrentText(":80");
        ASSERT_OK(tap("One") && waitUntil([&] { return b("One")->isEnabled(); }));
        ASSERT_OK(table->rowCount() == 0 && !b("Pick")->isEnabled());
        mask->setCurrentText("none");
        ASSERT_OK(tap("One") && waitUntil([&] { return table->rowCount() == 1; }));
    }
    ASSERT_OK(tap("Pick"));
    return true;
}
} // namespace
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    if (argc != 2 || !tmp.isValid() || !QDir().mkpath(app.arguments()[1]))
        return 1;
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Discovery");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    Simulator s;
    if (!s.server.bind(QHostAddress::LocalHost, 0))
        return 2;
    QObject::connect(&s.server, &QUdpSocket::readyRead, &app, [&] { s.read(); });
    for (bool multi : {true, false}) {
        bool passed = false;
        QTimer::singleShot(40, &app, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                passed = exercise(dialog, s, multi, app.arguments()[1]);
                if (!passed)
                    dialog->reject();
            }
        });
        const auto result = discovery::simulate(nullptr, multi, s.server.localPort());
        if (!passed || result != QList<QUrl>{QUrl("http://127.0.0.1:8000/onvif/device_service")})
            return 3;
    }
    QTimer::singleShot(25, &app, [&] {
        if (auto *d = QApplication::activeModalWidget()) {
            d->findChild<QPushButton *>("searchAll")->click();
            d->findChild<QPushButton *>("searchCancel")->click();
        }
    });
    if (!discovery::simulate(nullptr, false, s.server.localPort()).isEmpty())
        return 4;
    spin(100);
    qInfo() << "Discovery passed: four templates, one address, invalid, filter, deduplication, select, "
               "cancel, stop";
    return 0;
}
