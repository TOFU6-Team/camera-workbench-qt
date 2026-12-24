#include "Workbench.h"
#include "ai/LocalAIPage.h"
#include "Fleet.h"
#include "Journal.h"
#include "device/DevicePage.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"
#include "onvif/OnvifPage.h"
#include <QtWidgets>

namespace {
const QStringList pages = {"视频监看",   "设备控制", "48M 管理", "设备档案", "ONVIF",
                           "目标与告警", "电子地图", "操作日志", "本地推理"};
const QStringList titles = {"实时监看与媒体回放", "模型、版本与设备参数", "48M 图像与目标管理",
                            "摄像机与录像机",     "ONVIF 设备与码流",     "目标统计与告警",
                            "设备位置",           "本机操作日志",         "本地模型与检测结果"};
const QStringList keys = {"video", "device", "tofu", "fleet", "onvif", "events", "map", "logs", "local-ai"};
QPixmap brand(int pixels = 36) {
    QPixmap pix(pixels, pixels);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.scale(pixels / 36., pixels / 36.);
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(QColor("#29c7a8"));
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(0, 0, 36, 36), 10, 10);
    p.setPen(QPen(QColor("#0d2535"), 3));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(18, 18), 9., 9.);
    p.setBrush(QColor("#0d2535"));
    p.drawEllipse(QPointF(18, 18), 2., 2.);
    return pix;
}
} // namespace

Workbench::Workbench(Store &s, int initial, bool test) : store(s), checking(test) {
    setWindowIcon(QIcon(brand()));
    setWindowTitle("Camera Workbench");
    auto *root = new QWidget;
    setCentralWidget(root);
    auto *base = new QHBoxLayout(root);
    base->setSpacing(0);
    base->setContentsMargins(0, 0, 0, 0);
    auto *rail = new QFrame;
    rail->setObjectName("rail");
    rail->setFixedWidth(178);
    auto *nav = new QVBoxLayout(rail);
    nav->setContentsMargins(12, 24, 12, 16);
    nav->setSpacing(12);
    auto *banner = new QHBoxLayout;
    auto *logo = new QLabel;
    logo->setPixmap(brand());
    auto *word = new QLabel("<b>CAMERA</b><br>Workbench");
    word->setStyleSheet("font-size:15px;color:white");
    banner->addWidget(logo);
    banner->addWidget(word, 1);
    nav->addLayout(banner);
    navigation = new QListWidget;
    navigation->setObjectName("nav");
    navigation->setFrameShape(QFrame::NoFrame);
    navigation->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    navigation->setSpacing(3);
    for (int i = 0; i < pages.size(); ++i) {
        auto *item =
            new QListWidgetItem(QString("%1     %2").arg(i + 1, 2, 10, QChar('0')).arg(pages[i]), navigation);
        item->setSizeHint(QSize(140, 39));
        auto *shortcut = new QShortcut(QKeySequence(QString("Ctrl+%1").arg(i + 1)), this);
        connect(shortcut, &QShortcut::activated, this, [this, i] { setPage(i); });
    }
    nav->addWidget(navigation, 1);
    session = new QLabel("未绑定档案");
    session->setObjectName("session");
    session->setTextFormat(Qt::PlainText);
    session->setWordWrap(true);
    nav->addWidget(session);
    auto *ver = new QLabel("v" WORKBENCH_VERSION "    ·    Qt " + QString::fromLatin1(qVersion()));
    ver->setStyleSheet("color:#9dbac8;font-size:11px");
    nav->addWidget(ver);
    base->addWidget(rail);
    auto *content = new QWidget;
    auto *body = new QVBoxLayout(content);
    body->setContentsMargins(15, 10, 15, 8);
    auto *top = new QHBoxLayout;
    caption = new QLabel;
    caption->setObjectName("caption");
    top->addWidget(caption, 1);
    link = new QCheckBox("登录后联接 8089");
    link->setObjectName("joinData");
    link->setToolTip("建立会话并成功登录后连接同一台设备的数据端口。仅查询模型时不启动数据连接。");
    top->addWidget(link);
    auto *stopButton = new QPushButton("全部断开");
    stopButton->setObjectName("stopAll");
    top->addWidget(stopButton);
    connect(stopButton, &QPushButton::clicked, this, [this] {
        stop();
        statusBar()->showMessage("已停止设备控制、48M、视频和本地推理", 4000);
    });
    body->addLayout(top);
    stack = new QStackedWidget;
    device = new DevicePage;
    tofu = new TofuPage;
    video = new VideoPage;
    onvif = new OnvifPage;
    localAI = new LocalAIPage(video, tofu);
    fleet = new Fleet(s);
    atlas = new Atlas(s);
    events = new Journal(s, false);
    logs = new Journal(s, true);
    const QList<QWidget *> widgets = {video, device, tofu, fleet, onvif, events, atlas, logs, localAI};
    for (auto *w : widgets) {
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidget(w);
        stack->addWidget(scroll);
    }
    body->addWidget(stack, 1);
    base->addWidget(content, 1);
    setStyleSheet(R"(
        QFrame#rail, QListWidget#nav {background:#122e40;color:#cbdce5;border:0}
        QListWidget#nav::item {padding-left:9px;border-radius:6px}
        QListWidget#nav::item:hover {background:#1e4053}
        QListWidget#nav::item:selected {color:white;background:#087969;font-weight:600}
        QLabel#caption {font-size:19px;font-weight:650;padding:6px 9px}
        QLabel#session {color:#90ddcc;padding:6px}
        QPushButton[primary="true"] {background:#087c70;color:white;border-radius:5px;padding:7px}
        QTableView,QTreeView {alternate-background-color:#eff5f7}
        QHeaderView::section {background:#e4eef2;color:#243e4c;padding:5px;border:0}
        QToolTip {color:#132e40;background:#ffffff}
    )");
    connect(navigation, &QListWidget::currentRowChanged, this, [this](int i) {
        if (i < 0)
            return;
        stack->setCurrentIndex(i);
        caption->setText(titles[i]);
        setWindowTitle(pages[i] + "  ·  Camera Workbench");
        if (i == 5)
            events->refresh();
        if (i == 7)
            logs->refresh();
    });
    connect(fleet, &Fleet::selected, this, &Workbench::route);
    connect(atlas, &Atlas::selected, this, &Workbench::route);
    auto *control = new QLabel("控制  ·  未连接");
    auto *data = new QLabel("数据  ·  未连接");
    control->setObjectName("controlState");
    data->setObjectName("dataState");
    for (auto *label : {control, data}) {
        label->setTextFormat(Qt::PlainText);
        label->setStyleSheet("color:#245362;padding:2px 7px");
        statusBar()->addPermanentWidget(label);
    }
    auto display = [](QLabel *label, QString channel, const QString &ip, int port, const QString &state) {
        const auto text = QString("%1  %2:%3  ·  %4").arg(channel, ip, QString::number(port), state);
        label->setToolTip(text);
        label->setText(label->fontMetrics().elidedText(text, Qt::ElideRight, 360));
    };
    connect(device, &DevicePage::controlStatus, this, [control, display](auto ip, int port, auto state) {
        display(control, "控制", ip, port, state);
    });
    connect(tofu, &TofuPage::dataStatus, this, [data, display](auto ip, int port, auto state) {
        display(data, "数据", ip, port, state);
    });
    connect(device, &DevicePage::hostChanged, this, [this](const QString &ip) {
        if (ip != current.ip) {
            current = Profile{};
            current.ip = ip;
        }
        if (tofu->currentHost() != ip) {
            tofu->stopAll();
            joined = false;
            tofu->setHost(ip);
            tofu->setPort(current.data);
        }
        onvif->setHost(ip);
        session->setText(ip);
    });
    auto join = [this] {
        const auto ip = authenticatedHost;
        if (ip.isEmpty() || !link->isChecked() || joined)
            return;
        tofu->stopAll();
        tofu->connectDevice(ip, current.ip == ip ? current.data : 8089);
        tofu->setBandSession(ip, true);
        joined = true;
        store.log("设备控制", "持久登录后启动数据通道", ip);
    };
    connect(device, &DevicePage::readyForData, this, [this, join](const QString &ip) {
        authenticatedHost = ip;
        join();
    });
    connect(tofu, &TofuPage::manualDataSession, this, [this] {
        joined = false;
        tofu->setBandSession(authenticatedHost, false);
        link->setChecked(false);
    });
    connect(tofu, &TofuPage::bandRequested, device, &DevicePage::requestBand);
    connect(device, &DevicePage::bandResult, tofu, &TofuPage::bandResult);
    auto unbind = [this] {
        tofu->setBandSession(current.ip, false);
        if (joined) {
            tofu->stopAll();
            joined = false;
        }
    };
    connect(device, &DevicePage::sessionClosed, this, [this, unbind] {
        authenticatedHost.clear();
        unbind();
    });
    connect(link, &QCheckBox::toggled, this, [unbind, join](bool enabled) {
        if (enabled)
            join();
        else
            unbind();
    });
    connect(device, &DevicePage::activity, this,
            [this](const QString &msg) { store.log("设备控制", msg, current.ip); });
    connect(device, &DevicePage::alarm, this, [this](const QString &ip) {
        store.alarm(ip);
        video->alarm(ip);
        statusBar()->showMessage("设备告警  ·  " + ip + "    在目标与告警页查看", 8000);
    });
    connect(video, &VideoPage::activity, this, [this](const QString &msg) { store.log("视频", msg); });
    connect(tofu, &TofuPage::deviceMessage, this, [this](const QJsonObject &msg) {
        if (msg["ControlType"].toString() == "AIInfo")
            store.ingest(tofu->currentHost(), msg);
    });
    connect(onvif, &OnvifPage::streamSelected, this, [this](const QString &url) {
        video->openSource(url);
        setPage(0);
        store.log("ONVIF", "已选择码流地址");
    });
    connect(&store, &Store::errorOccurred, this,
            [this](const QString &error) { statusBar()->showMessage(error, 8000); });
    statusBar()->showMessage("本机工作区    ·    使用 Ctrl / ⌘ + 1 至 9 切换功能");
    setPage(initial);
    if (test)
        resize(1380, 880);
    else {
        auto geo = QSettings().value("desktop/geometry").toByteArray();
        if (geo.isEmpty() || !restoreGeometry(geo)) {
            auto a = QGuiApplication::primaryScreen()->availableGeometry().size();
            resize(qMin(1440, a.width() - 48), qMin(890, a.height() - 75));
        }
        store.log("系统", "启动 " + pages.value(initial));
    }
}
void Workbench::route(const Profile &p, int action) {
    if (action == 2 || action == 3) {
        auto url = (action == 2) ? p.main : p.sub;
        if (url.isEmpty()) {
            statusBar()->showMessage("请在设备档案填写对应流地址", 4500);
            return;
        }
        video->openSource(url);
        setPage(0);
        return;
    }
    if (action == 4) {
        if (p.located && p.id) {
            atlas->locate(p);
            setPage(6);
        } else
            statusBar()->showMessage("请先保存带经纬度的档案", 4500);
        return;
    }
    if (action == 5) {
        onvif->setHost(p.ip);
        setPage(4);
        return;
    }
    if (current.ip != p.ip || current.control != p.control || current.data != p.data) {
        device->stopAll();
        tofu->stopAll();
        joined = false;
    }
    current = p;
    session->setText(p.name + "\n" + p.ip);
    device->setHost(p.ip);
    device->setPort(p.control);
    tofu->setHost(p.ip);
    tofu->setPort(p.data);
    onvif->setHost(p.ip);
    setPage(action == 1 ? 2 : 1);
}
void Workbench::setPage(int i) {
    navigation->setCurrentRow(i);
}
void Workbench::stop() {
    authenticatedHost.clear();
    localAI->stop();
    tofu->setBandSession(current.ip, false);
    tofu->stopAll();
    device->stopAll();
    onvif->stopAll();
    video->stopAll();
    joined = false;
}
void Workbench::closeEvent(QCloseEvent *e) {
    stop();
    if (!checking) {
        QSettings().setValue("desktop/geometry", saveGeometry());
        store.log("系统", "关闭工作区");
    }
    QMainWindow::closeEvent(e);
}
bool Workbench::check(const QString &dir) {
    if (!QDir().mkpath(dir) || !brand(1024).save(QDir(dir).filePath("brand.png")))
        return false;
    Profile p;
    p.name = "模拟设备";
    p.kind = "IPC";
    p.group = "本机模拟";
    p.ip = "127.0.0.1";
    p.lat = 31.4;
    p.lon = 119.2;
    p.located = true;
    if (!store.save(p))
        return false;
    p = store.profiles().first();
    auto other = p;
    other.name = "第二台";
    if (store.importProfiles({other.toJson(), p.toJson()}) || store.profiles().size() != 1)
        return false;
    if (Atlas::unproject(Atlas::project(p.lat, p.lon)).manhattanLength() < 1 ||
        QLineF(Atlas::unproject(Atlas::project(p.lat, p.lon)), QPointF(p.lon, p.lat)).length() > 1e-6)
        return false;
    auto unsafe = p;
    unsafe.main = "rtsp://example.invalid/live?token=hidden";
    if (unsafe.validate().isEmpty())
        return false;
    const auto stats = QJsonDocument::fromJson(R"({"ControlType":"AIInfo","WorkMode":1,"ObjectCount":3,
        "Object":{"01":{"Class":161,"Count":3},"02":{"Class":164,"Count":12},"03":{"Class":161,"Count":4}}})")
                           .object();
    const auto frame = QJsonDocument::fromJson(R"({"ControlType":"AIInfo","Index":123,"ObjectCount":1,
        "Object":{"01":{"Class":7,"Points":{"Left":30,"Top":20,"Right":100,"Bottom":60}}}})")
                           .object();
    if (!store.ingest(p.ip, stats) || !store.ingest(p.ip, frame) ||
        Store::counts(stats, true).value(161) != 4 || Store::counts(frame, false).value(7) != 1 ||
        !Journal::csv(" =1").startsWith("\"'"))
        return false;
    if (!store.ingest(p.ip, stats))
        return false;
    QSqlQuery verify(store.db);
    if (!verify.exec("SELECT SUM(amount) FROM hourly WHERE class_id=161 AND kind='统计'") || !verify.next() ||
        verify.value(0).toInt() != 8)
        return false;
    verify.finish();
    store.alarm(p.ip);
    route(p, 0);
    route(p, 4);
    statusBar()->showMessage("本机合成数据  ·  离屏界面测试");
    show();
    for (int i = 0; i < stack->count(); ++i) {
        setPage(i);
        QApplication::processEvents();
        if (i == 2) {
            QElapsedTimer timeout;
            timeout.start();
            while (!tofu->hasPreview() && timeout.elapsed() < 3000) {
                QEventLoop wait;
                QTimer::singleShot(15, &wait, &QEventLoop::quit);
                wait.exec();
            }
            if (!tofu->hasPreview()) {
                qWarning() << "48M preview missing after device selection";
                return false;
            }
        }
        if (stack->currentIndex() != i || !grab().save(QDir(dir).filePath(keys[i] + ".png")))
            return false;
    }
    events->showAlarm();
    close();
    qInfo() << "PASS 9 pages, SQLite rollback, classification, alarm, map, CSV escaping";
    return true;
}
