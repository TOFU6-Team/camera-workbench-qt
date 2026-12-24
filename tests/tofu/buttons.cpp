// Standalone, temporary, offscreen 48M front-end exercise. Only connects to a local test server.
#include "tofu/TofuPage.h"
#include "tofu/Stream.h"
#include "device/DeviceWire.h"
#include <QtWidgets>
#include <QTcpServer>
#include <QtEndian>

#define VERIFY(expr) do { if (!(expr)) { qCritical() << "FAIL line" << __LINE__ << #expr; return 1; } } while (0)
namespace {
void wait(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
template<class F> bool until(F done) {
    for (int i = 0; i < 250 && !done(); ++i)
        wait(10);
    return done();
}
QByteArray picture(const QByteArray &jpg, int index) {
    QByteArray h(25, 0);
    h.replace(0, 3, QByteArray::fromHex("eb900d"));
    qToLittleEndian<quint64>(index, h.data() + 3);
    qToLittleEndian<quint32>(jpg.size(), h.data() + 11);
    qToLittleEndian<quint16>(1, h.data() + 15);
    qToLittleEndian<quint16>(jpg.size(), h.data() + 17);
    quint8 sum = 0;
    for (int i = 3; i < 13; ++i)
        sum += quint8(h[i]);
    return h + jpg + char(sum) + QByteArray::fromHex("eb900a");
}
QByteArray read(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}
}

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir dir;
    VERIFY(dir.isValid());
    app.setOrganizationName("Tests");
    app.setApplicationName("TofuFront");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QStandardPaths::setTestModeEnabled(true);
    TofuPage page;
    page.resize(1320, 800);
    page.show();
    wait(30);
    auto click = [&](const QString &text) {
        for (auto *b : page.findChildren<QAbstractButton *>())
            if (b->text() == text && b->isVisible() && b->isEnabled()) {
                qInfo() << "Click" << text;
                b->click();
                return true;
            }
        return false;
    };
    auto menu = [&](const QString &text) {
        for (auto *a : page.findChildren<QAction *>())
            if (a->text() == text && a->isEnabled()) {
                qInfo() << "Menu" << text;
                a->trigger();
                return true;
            }
        return false;
    };
    int dialogs = 0;
    auto confirm = [&](bool yes) {
        QTimer::singleShot(20, &page, [&, yes] {
            if (auto *box = qobject_cast<QMessageBox *>(app.activeModalWidget())) {
                ++dialogs;
                box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            }
        });
    };
    auto file = [&](QString path) {
        QTimer::singleShot(50, &page, [path] {
            auto *d = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            if (d->fileMode() == QFileDialog::Directory)
                d->setDirectory(path);
            else {
                d->setDirectory(QFileInfo(path).absolutePath());
                d->selectFile(path);
            }
            if (auto *edit = d->findChild<QLineEdit *>("fileNameEdit"))
                edit->setText(d->fileMode() == QFileDialog::Directory ? QString() : path);
            QMetaObject::invokeMethod(d, "accept", Qt::DirectConnection);
            if (d->isVisible())
                d->reject();
        });
    };
    auto *tabs = page.findChild<QTabWidget *>("tofuPages");
    auto *view = page.findChild<QGraphicsView *>();
    auto *guide = page.findChild<QTableWidget *>("tofuGuidance");
    auto *times = page.findChild<QTableWidget *>("tofuTimes");
    auto *speed = page.findChild<QSpinBox *>("tofuSpeed");
    VERIFY(tabs && view && guide && times && speed && !tabs->isTabVisible(3));
    VERIFY(menu("合成演示") && until([&]{return page.hasPreview();}));
    auto origin = [&] { QString text; page.previewFrame(&text); return text; };
    VERIFY(click("下一帧") && until([&]{return origin().startsWith("102");}));
    VERIFY(click("上一帧") && until([&]{return origin().startsWith("101");}));
    auto ratio = view->transform().m11();
    VERIFY(click("+") && view->transform().m11() > ratio && click("−") && click("适配"));
    for (const auto *s : {"目标框", "轨迹", "十字线"})
        VERIFY(click(s) && click(s));
    VERIFY(click("开始绘制区域") && click("结束绘制区域") && click("取消绘制"));
    VERIFY(click("隐藏区域") && click("显示区域") && click("隐藏区域"));
    speed->setValue(21);
    const auto png = dir.filePath("overlay.png");
    file(png);
    VERIFY(menu("画面另存为 PNG…") && !QImage(png).isNull());
    auto raw = dir.filePath("raw");
    VERIFY(QDir().mkpath(raw));
    file(raw);
    VERIFY(click("保存本帧"));
    VERIFY(QDir(raw).entryList({"*.jpg"}).size() == 1 && QDir(raw).entryList({"*.txt"}).size() == 1);
    tabs->setCurrentIndex(2);
    auto *filter = tabs->currentWidget()->findChild<QComboBox *>();
    VERIFY(filter && filter->findData(7) > 0);
    filter->setCurrentIndex(filter->findData(7));
    auto cat = dir.filePath("cat.csv"), all = dir.filePath("all.csv");
    file(cat);
    VERIFY(click("导出筛选结果 CSV…"));
    file(all);
    VERIFY(click("导出全部 CSV…"));
    VERIFY(read(cat).contains(",7,") && !read(cat).contains(",23,") && read(all).contains(",23,"));
    file(raw);
    VERIFY(click("打开图像目录…") && until([&]{return origin().endsWith("本地回放");}));
    tabs->setCurrentIndex(1);
    bool details = false;
    QObject::connect(&page, &TofuPage::deviceDetailsRequested, &page, [&]{details = true;});
    VERIFY(click("打开设备参数…") && details);
    tabs->setCurrentIndex(0);
    QTcpServer server;
    VERIFY(server.listen(QHostAddress::LocalHost, 0));
    const QString ip = "127.0.0.1";
    page.setHost(ip);
    page.setPort(server.serverPort());
    VERIFY(click("自动重连") && click("连接") && until([&]{return server.hasPendingConnections();}));
    auto *peer = server.nextPendingConnection();
    const auto reads = tofu::request(5) + tofu::request(12) + tofu::request(14);
    VERIFY(until([&]{return peer->bytesAvailable() >= reads.size();}) && peer->readAll() == reads);
    VERIFY(click("读取参数") && until([&]{return peer->bytesAvailable() >= reads.size();}) && peer->readAll() == reads);
    QImage source(160, 120, QImage::Format_RGB32);
    source.fill(Qt::darkBlue);
    QByteArray jpg;
    QBuffer buffer(&jpg);
    VERIFY(buffer.open(QIODevice::WriteOnly) && source.save(&buffer, "JPEG") && jpg.size() <= 4096);
    auto info = QJsonDocument::fromJson(R"({"ControlType":"AIInfo","Index":73,"ObjectCount":3,"Object":{
      "01":{"Class":7,"Track":1,"Points":{"Left":10,"Top":11,"Right":30,"Bottom":32}},
      "02":{"Class":8,"Track":1,"Points":{"Left":50,"Top":41,"Right":90,"Bottom":69}},
      "03":{"Class":8,"Track":0,"Points":{"Left":60,"Top":11,"Right":90,"Bottom":22}}}})").object();
    auto settings = tofu::request(12, {{"ControlType","48MTofu7Getting"},{"ControlDoubleTofu6",1},{"Tofu6ExpectedSize",48}});
    peer->write(settings + tofu::request(5,info));
    VERIFY(until([&]{return guide->rowCount()==2;}) && !page.hasPreview());
    auto autoDir = dir.filePath("auto");
    VERIFY(QDir().mkpath(autoDir));
    file(autoDir);
    VERIFY(click("自动保存"));
    peer->write(picture(jpg,73) + picture(jpg,74));
    VERIFY(until([&]{return origin().startsWith("74");}) && times->rowCount()==2 && guide->rowCount()==2);
    VERIFY(QDir(autoDir).entryList({"*.jpg"}).size()==2 && QDir(autoDir).entryList({"*.txt"}).size()==1);
    guide->cellDoubleClicked(0,0);
    VERIFY(until([&]{return origin().startsWith("73");}));
    VERIFY(click("跟随最新帧") && until([&]{return origin().startsWith("74");}));
    info["Index"]=74;
    for(int i=0;i<6;i++)
        peer->write(tofu::request(5,info));
    VERIFY(until([&]{return guide->rowCount()==10 && guide->item(0,0)->text()=="14";}));
    VERIFY(guide->item(9,0)->text()=="5" && QDir(autoDir).entryList({"*.txt"}).size()==2);
    auto history=dir.filePath("guide.csv");
    file(history);
    VERIFY(menu("引导记录 CSV…") && read(history).count('\n')==11);
    VERIFY(click("自动保存") && click("启用云台"));
    for (const auto *s : {"▲","▼","◀","▶","■"})
        VERIFY(click(s));
    // TCP may deliver several actions together, or split a frame between reads.
    QByteArray pending;
    int packets = 0;
    VERIFY(until([&]{
        pending += peer->readAll();
        while (pending.size() >= 7) {
            const auto length = qFromBigEndian<quint32>(pending.constData() + 3);
            if (length > 65536 || pending.size() < int(length) + 7)
                return false;
            if (!pending.startsWith(QByteArray::fromHex("ec91")) ||
                !pending.mid(7, length).contains("SerialControl"))
                return false;
            pending.remove(0, 7 + length);
            ++packets;
        }
        return packets == 9 && pending.isEmpty();
    }));
    for (const auto *s : {"水平归零","垂直归零","变倍","雨刷 ＋","雨刷 −","清空区域"}) {
        confirm(false);
        VERIFY(click(s));
    }
    for (const auto *s : {"开启上传","停止上传"}) {
        confirm(false);
        VERIFY(menu(s));
    }
    VERIFY(dialogs==8 && !peer->bytesAvailable());
    VERIFY(click("读取区域") && until([&]{return peer->bytesAvailable();}) && peer->readAll()==tofu::request(14));
    VERIFY(click("开始绘制区域"));
    for (auto point : {QPointF(18,22), QPointF(72,22), QPointF(55,100)}) {
        const QPointF pos = view->mapFromScene(point);
        QMouseEvent press(QEvent::MouseButtonPress, pos, pos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &press);
    }
    VERIFY(click("结束绘制区域"));
    confirm(false);
    VERIFY(click("写入区域") && dialogs==9 && !peer->bytesAvailable() && click("取消绘制"));
    auto *mode=page.findChild<QComboBox *>("tofuMode");
    VERIFY(mode);
    peer->write(tofu::request(5,{{"ControlType","ImageSetting"},{"WorkMode",0}}));
    VERIFY(until([&]{return mode->currentIndex()==0;}));
    confirm(true);
    mode->activated(1);
    VERIFY(until([&]{return peer->bytesAvailable();}) &&
           peer->readAll()==tofu::request(3,{{"ControlType","SetWorkMode"},{"SetWorkMode",1}}));
    VERIFY(mode->currentIndex()==0);
    peer->write(tofu::request(5,{{"ControlType","ImageSetting"},{"WorkMode",1}}));
    VERIFY(until([&]{return mode->currentIndex()==1;}));
    VERIFY(until([&]{return peer->bytesAvailable();}) && peer->readAll()==tofu::request(5));
    auto *params=page.findChild<QTableWidget *>("tofuSettings");
    VERIFY(params && params->item(4,1)->text()=="48");
    params->cellDoubleClicked(4,0);
    VERIFY(tabs->currentIndex()==4 && click("读取当前参数"));
    VERIFY(until([&]{return peer->bytesAvailable() >= reads.size();}) && peer->readAll()==reads);
    page.findChild<QLineEdit *>("tofuNewValue")->setText("49");
    confirm(true);
    VERIFY(click("确认并写入此项"));
    VERIFY(until([&]{return peer->bytesAvailable();}) && peer->readAll().contains("Tofu6ExpectedSize"));
    VERIFY(params->item(4,1)->text()=="48");
    auto updated=settings;
    updated.replace("48}", "49}");
    peer->write(updated);
    VERIFY(until([&]{return params->item(4,1)->text()=="49";}));
    VERIFY(tabs->isTabVisible(3));
    page.setBandSession(ip,true);
    tabs->setCurrentIndex(3);
    auto *from=page.findChild<QTimeEdit *>("tofuIRStart");
    auto *to=page.findChild<QTimeEdit *>("tofuIREnd");
    auto *toggle=page.findChild<QPushButton *>("tofuBandToggle");
    VERIFY(from && to && toggle && toggle->isEnabled());
    from->setTime(QTime(22,0));
    to->setTime(QTime(5,30));
    confirm(true);
    toggle->click();
    VERIFY(toggle->text()=="开启" && !from->isEnabled());
    toggle->click();
    VERIFY(toggle->text()=="关闭" && to->isEnabled());
    confirm(false);
    VERIFY(click("停止并切至可见光"));
    VERIFY(click("断开") && !page.hasPreview() && !guide->rowCount() && !tabs->isTabVisible(3));
    const auto recording = dir.filePath("recording.bin");
    VERIFY(tofu::writeFile(recording, tofu::request(5,info)+picture(jpg,74)));
    file(recording);
    QTimer::singleShot(160, &page, [&]{ file(dir.path()); });
    VERIFY(menu("导入 8089…") && until([&]{return origin().endsWith("本地回放");}));
    VERIFY(!QDir(dir.path()).entryList({"Replay-*"}, QDir::Dirs).isEmpty());
    TofuPage restored;
    VERIFY(restored.findChild<QSpinBox *>("tofuSpeed")->value()==21);
    VERIFY(restored.findChild<QTimeEdit *>("tofuIRStart")->time()==QTime(22,0));
    VERIFY(restored.findChild<QTimeEdit *>("tofuIREnd")->time()==QTime(5,30));
    VERIFY(restored.findChild<QPushButton *>("tofuBandToggle")->text()=="关闭");
    qInfo()<<"PASS 48M controls, snapshots, CSV, history, timing, state and loopback";
}
