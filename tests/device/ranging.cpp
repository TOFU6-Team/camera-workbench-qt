#include "tofu/ProtocolPanel.h"
#include "tofu/Stream.h"
#include "desk/ConsoleStyle.h"
#include "device/RangingDialog.h"
#include "device/NetworkSettings.h"
#include "device/RangeReport.h"
#include <QtNetwork>
#include <QtWidgets>

namespace {
#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "FAILED" << __LINE__ << #expr;                                                    \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)
void spin(int ms = 25) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
bool until(std::function<bool()> ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 3000)
        spin(10);
    return ready();
}
#include "image_controls.h"
// Synthetic incoming replies only. The test server accepts connections on loopback.
QByteArray reply(quint8 type, quint8 state, quint16 units) {
    QByteArray frame(8, 0);
    frame[0] = char(0x55);
    frame[1] = char(0xaa);
    frame[2] = char(type);
    frame[3] = char(state);
    qToBigEndian(units, frame.data() + 5);
    quint8 checksum = 0;
    for (int i = 0; i < 7; ++i)
        checksum += quint8(frame[i]);
    frame[7] = char(checksum);
    return frame;
}

bool run(const QString &tmp, const QString &screens) {
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    CHECK(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    NetworkSettings settings;
    settings.show();
    spin();
    auto *offline = settings.findChild<QPushButton *>("rangingOffline");
    auto *readOnly = settings.findChild<QPushButton *>("btnAILaserRangingTest");
    CHECK(offline && offline->isVisible() && offline->isEnabled() && readOnly && !readOnly->isEnabled());
    bool isolated = false;
    QTimer::singleShot(40, &settings, [&] {
        auto *local = settings.findChild<RangingDialog *>();
        if (!local)
            return;
        auto *selector = local->findChild<QComboBox *>("rangingMode");
        auto *receive = local->findChild<QPushButton *>("rangingReceive");
        auto *osd = local->findChild<QLabel *>("rangingReading");
        auto *preview = local->findChild<QPushButton *>("rangingPreview");
        if (preview && preview->isVisible())
            preview->click();
        isolated = selector && !selector->isEnabled() && selector->currentIndex() == 1 && receive &&
                   !receive->isEnabled() && osd && osd->isVisible() && osd->text() == "123.4 m";
        local->reject();
    });
    offline->click();
    settings.hide();
    CHECK(isolated && !server.hasPendingConnections());
    RangingDialog dialog(ip, ip);
    dialog.resize(850, 530);
    dialog.show();
    spin();
    auto *port = dialog.findChild<QSpinBox *>("rangingPort");
    auto *host = dialog.findChild<QLineEdit *>("rangingAddress");
    auto *mode = dialog.findChild<QComboBox *>("rangingMode");
    auto *filter = dialog.findChild<QComboBox *>("rangingFilter");
    auto *osd = dialog.findChild<QCheckBox *>("rangingOsd");
    auto *log = dialog.findChild<QTextEdit *>("rangingLog");
    auto *status = dialog.findChild<QLabel *>("rangingStatus");
    auto *distance = dialog.findChild<QLabel *>("rangingReading");
    auto *table = dialog.findChild<QTableWidget *>("rangingOrders");
    auto button = [&](const QString &id) { return dialog.findChild<QPushButton *>("ranging" + id); };
    auto click = [&](const QString &id) {
        auto *b = button(id);
        if (!b || !b->isVisible() || !b->isEnabled())
            return false;
        b->click();
        return true;
    };
    auto *scroll = dialog.findChild<QScrollArea *>("rangingScroll");
    CHECK(host && port && mode && filter && osd && log && status && distance && table && scroll);
    CHECK(dialog.width() <= 850 && dialog.height() <= 530);
    CHECK(!scroll->horizontalScrollBar()->maximum() && !scroll->verticalScrollBar()->maximum());
    CHECK(table->rowCount() == 10 && table->columnCount() == 3 && port->value() == 26 && host->text() == ip &&
          status->text() == "未连接" && log->toPlainText() == "数据日志" && !distance->isVisible() &&
          !server.hasPendingConnections());
    CHECK(host->isReadOnly() && !click("Import") && !click("Simulate1"));
#ifdef Q_OS_WIN
    CHECK(button("Receive") && !button("Receive")->isVisible() && !mode->isVisible() &&
          !click("Receive") && !server.hasPendingConnections());
    CHECK(dialog.grab().save(screens + "/ranging-default.png"));
    CHECK(click("Tools") && mode->isVisible() && button("Receive")->isVisible() &&
          !server.hasPendingConnections());
    CHECK(click("Tools") && !button("Receive")->isVisible() && click("Tools"));
#endif
    port->setValue(server.serverPort());
    host->setText("not-an-ip");
    CHECK(click("Receive") && status->text().contains("IPv4") && !server.hasPendingConnections());
    host->setText("127.0.0.2");
    CHECK(click("Receive") && status->text().contains("IPv4") && !server.hasPendingConnections());
    host->setText(ip);
    CHECK(click("Receive") && !host->isEnabled() && !port->isEnabled());
    CHECK(until([&] { return server.hasPendingConnections() && status->text() == "已连接到服务器"; }));
    auto *peer = server.nextPendingConnection();
    CHECK(peer && !peer->bytesAvailable() && !click("Simulate2"));
#ifdef Q_OS_WIN
    CHECK(!click("Tools") && button("Receive")->isVisible());
#endif
    auto sendReply = [&](const QByteArray &bytes) {
        return peer->write(bytes) == bytes.size() && peer->flush();
    };
    const auto a = reply(0x88, 1, 1234);
    const auto b = reply(0x89, 1, 74);
    osd->click();
    CHECK(distance->isVisible() && sendReply(QByteArray("noise") + a.left(1)));
    CHECK(until([&] { return log->toPlainText().contains("RX"); }) && distance->text() == "—");
    CHECK(sendReply(a.mid(1)) && until([&] { return distance->text() == "123.4 m"; }));
    CHECK(sendReply(reply(0x89, 0, 100)) && until([&] { return distance->text() == "Err"; }));
    auto corrupt = a;
    corrupt[7] ^= 1;
    CHECK(sendReply(corrupt) && until([&] { return distance->text() == "CR"; }));
    CHECK(sendReply(reply(1, 1, 200)) && until([&] { return distance->text() == "未知响应"; }));
    CHECK(sendReply(a + b) && until([&] { return distance->text() == "7.4 m"; }));
    CHECK(log->toPlainText().contains("55 AA") && log->toPlainText().count("123.4 m") == 2 &&
          dialog.grab().save(screens + "/ranging-receive.png"));
    filter->setCurrentIndex(1);
    CHECK(log->toPlainText().contains("RX") && !log->toPlainText().contains("已连接到服务器"));
    filter->setCurrentIndex(3);
    CHECK(!log->toPlainText().contains("RX") && log->toPlainText().contains("已连接到服务器"));
    filter->setCurrentIndex(0);
    osd->click();
    CHECK(!distance->isVisible() && click("ClearLog") && log->toPlainText() == "数据日志");
    osd->click();
    auto *freshness = dialog.findChild<QTimer *>("rangingFreshness");
    CHECK(distance->text() == "7.4 m" && freshness && freshness->isActive() &&
          freshness->interval() == 10000);
    auto *fragment = dialog.findChild<QTimer *>("rangingFragmentTimeout");
    CHECK(fragment && !fragment->isActive());
    CHECK(sendReply(a.left(3)) && until([&] { return fragment->isActive(); }));
    CHECK(fragment->interval() == 10000);
    freshness->start(15);
    CHECK(until([&] { return distance->text() == "—" && status->text().contains("等待新数据"); }));
    CHECK(sendReply(a.mid(3)) && until([&] { return distance->text() == "123.4 m"; }));
    CHECK(!fragment->isActive() && sendReply(b.left(3)) && until([&] { return fragment->isActive(); }));
    fragment->start(15);
    CHECK(until([&] { return status->text().contains("超时片段"); }));
    CHECK(sendReply(b.mid(3)) && until([&] { return log->toPlainText().contains("RX  01 00 00 4A"); }));
    CHECK(distance->text() == "123.4 m" && !fragment->isActive());
    CHECK(!peer->bytesAvailable() && click("Receive"));
    CHECK(until([&] { return peer->state() == QAbstractSocket::UnconnectedState; }));
    CHECK(!peer->bytesAvailable() && distance->text() == "—" && status->text() == "已停止接收");
#ifdef Q_OS_WIN
    CHECK(click("Tools") && !button("Receive")->isVisible() && !server.hasPendingConnections());
    CHECK(click("Tools") && button("Receive")->isVisible());
    qInfo() << "PASS Windows ranging tools collapsed by default, manual opt-in and visible Stop during reception";
#endif
    CHECK(click("Receive") && until([&] { return server.hasPendingConnections(); }));
    peer = server.nextPendingConnection();
    peer->disconnectFromHost();
    CHECK(until([&] { return status->text().contains("已断开") && host->isEnabled(); }));
    CHECK(click("Receive") && until([&] { return server.hasPendingConnections(); }));
    peer = server.nextPendingConnection();
    mode->setCurrentIndex(1);
    CHECK(until([&] { return peer->state() == QAbstractSocket::UnconnectedState; }));
    CHECK(!peer->bytesAvailable() && !click("Receive") && !host->isEnabled());
    auto edit = [&](int row, int col, const QString &text) {
        auto *item = table->item(row, col);
        table->setCurrentItem(item);
        table->editItem(item);
        spin(10);
        for (auto *line : table->findChildren<QLineEdit *>()) {
            if (!line->isVisible())
                continue;
            line->setText(text);
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(line, &enter);
            spin(10);
            return item->text() == text;
        }
        return false;
    };
    CHECK(click("Simulate1") && status->text().contains("十六进制"));
    CHECK(edit(0, 0, "模拟行") && edit(0, 1, "abz1") && click("Simulate1") &&
          status->text().contains("十六进制"));
    CHECK(edit(0, 1, "a b c") && click("Simulate1") && status->text().contains("十六进制"));
    CHECK(edit(0, 1, "aB 01"));
    for (int i = 0; i < 10; ++i) {
        if (i)
            table->item(i, 1)->setText(QString::number(200 + i, 16));
        CHECK(click("Simulate" + QString::number(i + 1)) && table->currentRow() == i);
    }
    filter->setCurrentIndex(2);
    CHECK(log->toPlainText().contains("AB 01") && log->toPlainText().contains("#10") &&
          !log->toPlainText().contains("RX") && !server.hasPendingConnections());
    filter->setCurrentIndex(0);
    auto file = [&](const QString &id, const QString &path) {
        bool seen = false;
        QTimer visit;
        visit.setSingleShot(true);
        QObject::connect(&visit, &QTimer::timeout, [&] {
            auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!picker)
                return;
            seen = true;
            if (path.isEmpty())
                return picker->reject();
            picker->setDirectory(QFileInfo(path).absolutePath());
            picker->selectFile(path);
            if (auto *editor = picker->findChild<QLineEdit *>("fileNameEdit"))
                editor->setText(QFileInfo(path).fileName());
            QMetaObject::invokeMethod(picker, "accept", Qt::DirectConnection);
            if (picker->isVisible())
                picker->reject();
        });
        visit.start(40);
        return click(id) && seen;
    };
    const auto ini = tmp + "/rows.ini";
    CHECK(file("Save", ini) && QFileInfo::exists(ini));
    table->item(0, 1)->setText("00");
    CHECK(file("Load", ini) && table->item(0, 1)->text() == "aB 01" && table->item(0, 0)->text() == "模拟行");
    auto write = [](const QString &path, const QByteArray &data) {
        QFile out(path);
        return out.open(QIODevice::WriteOnly) && out.write(data) == data.size();
    };
    const auto bad = tmp + "/invalid.ini";
    CHECK(write(bad, "[LaserRanging]\nOrder1=00\nOrder2=zz\n") && file("Load", bad));
    CHECK(table->item(0, 1)->text() == "aB 01" && log->toPlainText().contains("模板格式有误"));
    const auto capture = tmp + "/receive.bin";
    CHECK(write(capture, a.left(5)) && file("Import", capture));
    CHECK(distance->text() == "—" && status->text().contains("没有完整"));
    CHECK(write(capture, a + b) && file("Import", capture));
    CHECK(distance->text() == "7.4 m" && status->text().contains("本机文件"));
    CHECK(file("Import", {}) && distance->text() == "7.4 m" && !server.hasPendingConnections());
    auto *example = dialog.findChild<QComboBox *>("rangingExample");
    auto *input = dialog.findChild<QLineEdit *>("rangingInput");
    CHECK(input && example && example->isVisible() && example->count() == 6 && input->text().isEmpty());
    const QStringList expected{"123.4 m", "Err", "CR", "7.4 m", "LaserRange 123.5", "—"};
    for (int i = 0; i < expected.size(); ++i) {
        example->setCurrentIndex(i);
        CHECK(click("Preview") && distance->text() == expected.at(i));
    }
    input->setText("55 ZZ");
    CHECK(click("Preview") && distance->text() == "—" && status->text().contains("十六进制"));
    input->setText((a + b.left(4)).toHex());
    CHECK(click("Preview") && distance->text() == "123.4 m" && status->text().contains("末尾"));
    input->setText(b.mid(4).toHex());
    CHECK(click("Preview") && distance->text() == "—" && status->text().contains("没有完整"));
    const auto json = tmp + "/zoom.json";
    const QByteArray report = R"({"ControlType":"ZoomInfo","LaserRange":42.77,"private":"never-log-this"})";
    CHECK(write(json, report) && file("Import", json));
    CHECK(distance->text() == "LaserRange 42.8" && status->text().contains("单位未标明"));
    CHECK(!log->toPlainText().contains("never-log-this"));
    const auto journal = tmp + "/inspector.txt";
    auto recv = [](const QByteArray &frame) {
        return "recv# 23:59:01.123------" + frame.toHex(' ').toUpper() + "\r\n";
    };
    const auto firstReading = tofu::request(1, QJsonDocument::fromJson(report).object());
    const auto lastReading = tofu::request(5, {{"ControlType", "ZoomInfo"}, {"LaserRange", 1.05}});
    const auto invalidReading = tofu::request(1, {{"ControlType", "ZoomInfo"}, {"LaserRange", 663}, {"Error", 1}});
    const auto sentOnly = "send# 23:59:09.321------" + firstReading.toHex(' ') + "\n";
    CHECK(write(journal, QByteArray("\xef\xbb\xbf") + recv(firstReading) + recv(invalidReading) +
                         recv(lastReading) + recv(tofu::request(17)) + sentOnly) && file("Import", journal));
    CHECK(status->text().contains("有效 2 条，无效 1 条") && distance->text() == "LaserRange 1.1");
    CHECK(log->toPlainText().contains("recv# 23:59:01.123  ZoomInfo  LaserRange 42.8") &&
          !log->toPlainText().contains("never-log-this") && !log->toPlainText().contains("LaserRange 663"));
    CHECK(write(journal, recv(firstReading) + recv(lastReading.chopped(1))) && file("Import", journal));
    CHECK(status->text().contains("无效 1 条") && distance->text() == "—");
    CHECK(write(journal, sentOnly) && file("Import", journal) && distance->text() == "—" &&
          status->text().contains("有效 0 条") && !server.hasPendingConnections());
    for (const auto &invalid :
         {R"({"ControlType":"ZoomInfo","LaserRange":5,"Error":1})", R"({"LaserRange":12})", R"({"ControlType":"Other","LaserRange":12})",
          R"({"ControlType":"ZoomInfo","foo":{"LaserRange":1}})",
          R"({"ControlType":"ZoomInfo","LaserRange":-2})", R"({"ControlType":"ZoomInfo","LaserRange":"0"})",
          R"({"ControlType":"ZoomInfo","LaserRange":true})", "{"}) {
        input->setText(invalid);
        CHECK(click("Preview") && distance->text() == "—" &&
              (status->text().contains("ZoomInfo") || status->text().contains("LaserRange")));
    }
    CHECK(RangeReport::laserRange({{"LaserRange", 0}}) == "0.0");
    CHECK(RangeReport::laserRange({{"LaserRange", qInf()}}).isEmpty());
    CHECK(write(json, QByteArray(65537, ' ')) && file("Import", json) && status->text().contains("65536"));
    CHECK(click("ClearLog") && click("Simulate1"));
    example->setCurrentIndex(4);
    CHECK(click("Preview") && distance->text() == "LaserRange 123.5");
    filter->setCurrentIndex(1);
    QFile out(tmp + "/reports.txt");
    const auto snapshot = log->toPlainText() + "\n";
    CHECK(file("ExportLog", out.fileName()) && out.open(QIODevice::ReadOnly));
    CHECK(snapshot.contains("LaserRange 123.5") && !snapshot.contains("模拟行") &&
          out.readAll() == snapshot.toUtf8());
    CHECK(file("ExportLog", {}) && !server.hasPendingConnections());
    filter->setCurrentIndex(0);
    CHECK(log->toPlainText().contains("已导出当前筛选日志"));
    example->setCurrentIndex(3);
    CHECK(click("Preview") && distance->text() == "7.4 m");
    CHECK(!scroll->horizontalScrollBar()->maximum() && !scroll->verticalScrollBar()->maximum());
    CHECK(dialog.grab().save(screens + "/ranging-offline.png"));
    CHECK(click("ClearLog"));
    filter->setCurrentIndex(2);
    for (int i = 0; i < 2002; ++i) {
        const auto text = QString("item-%1;").arg(i);
        table->item(0, 0)->setText(text);
        CHECK(click("Simulate1"));
    }
    CHECK(log->document()->blockCount() == 2000 && log->toPlainText().startsWith("数据日志") &&
          !log->toPlainText().contains("item-2;") && log->toPlainText().contains("item-3;") &&
          log->toPlainText().contains("item-2001;"));
    table->item(0, 0)->setText("模拟行");
    CHECK(click("ClearLog") && click("Simulate1"));
    dialog.resize(570, 335);
    spin();
    CHECK(dialog.width() <= 570 && dialog.height() <= 335);
    for (auto *b : dialog.findChildren<QPushButton *>()) {
        if (b->objectName().startsWith("rangingSimulate")) {
            const int row = b->objectName().mid(QString("rangingSimulate").size()).toInt() - 1;
            table->scrollToItem(table->item(row, 1));
        }
        scroll->ensureWidgetVisible(b, 4, 4);
        spin(5);
        auto *area = scroll->viewport();
        CHECK(area->rect().contains(QRect(b->mapTo(area, QPoint(0, 0)), b->size())));
        const auto center = b->mapTo(&dialog, b->rect().center());
        auto *hit = dialog.childAt(center);
        CHECK(hit == b || b->isAncestorOf(hit));
    }
    CHECK(dialog.grab().save(screens + "/ranging-small.png"));
    dialog.resize(850, 530);
    spin();
    mode->setCurrentIndex(0);
    CHECK(distance->text() == "—" && !server.hasPendingConnections() && click("Receive"));
    CHECK(until([&] { return server.hasPendingConnections(); }));
    peer = server.nextPendingConnection();
    dialog.reject();
    CHECK(until([&] { return peer->state() == QAbstractSocket::UnconnectedState; }) &&
          !peer->bytesAvailable());
    RangingDialog restored(ip, ip);
    auto *saved = restored.findChild<QTableWidget *>("rangingOrders");
#ifdef Q_OS_WIN
    restored.show();
    spin();
    CHECK(!restored.findChild<QPushButton *>("rangingReceive")->isVisible() && restored.close());
#endif
    CHECK(saved && saved->item(0, 0)->text() == "模拟行" && saved->item(0, 1)->text() == "aB 01");
    CHECK(!server.hasPendingConnections());
    return true;
}
} // namespace

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir dir;
    if (argc != 2 || !dir.isValid() || !QDir().mkpath(app.arguments()[1]))
        return 2;
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Ranging");
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    if (!imageControls(app.arguments()[1]) || !run(dir.path(), app.arguments()[1]))
        return 1;
    qInfo() << "PASS ranging read-only loopback, split and combined inputs, status and OSD, log controls, "
               "offline entry, examples, ZoomInfo, partial-frame timeout, filtered export, templates, ten "
               "local rows, import, stop and close with zero outgoing device bytes";
    return 0;
}
