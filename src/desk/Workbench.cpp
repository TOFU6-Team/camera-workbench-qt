#include "simulation/Isolation.h"
#include "simulation/SimDevice.h"
#include "MonitorKeys.h"
#include "SqlWorkspace.h"
#include "Operators.h"
#include "Language.h"
#include "Workbench.h"
#include "ConsoleStyle.h"
#include "DeviceTestPanel.h"
#include "ai/LocalAIPage.h"
#include "Fleet.h"
#include "ImageMap.h"
#include "SerialBridge.h"
#include "CaptureInput.h"
#include "Nvr.h"
#include "video/MediaReview.h"
#include "Journal.h"
#include "device/DevicePage.h"
#ifdef Q_OS_WIN
#include "device/MonitorConfiguration.h"
#endif
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"
#include "video/VideoDrop.h"
#include "onvif/OnvifPage.h"
#include "device/DeviceWire.h"

namespace {
#ifdef Q_OS_WIN
constexpr bool compactMast = true;
#else
constexpr bool compactMast = false;
#endif

// Rows are rebuilt on every profile change. Keep only stable keys, never
// pointers into the previous tree. Search results expand temporarily.
class ProfileTree final : public QTreeWidget {
  public:
    struct Selection {
        int id = 0, stream = -1;
        QString group;
        bool root = false;
    };
    Selection remember(bool filtering) {
        Selection current;
        if (auto *row = currentItem()) {
            current.id = row->data(0, Qt::UserRole).toInt();
            current.stream = media::treeStream(row);
            current.root = !row->parent();
            if (!current.id && !current.root)
                current.group = row->text(0);
        }
        if (!filtered) {
            beforeSearch = current;
            foldedGroups.clear();
            foldedDevices.clear();
            for (QTreeWidgetItemIterator it(this); *it; ++it) {
                auto *item = *it;
                if (!item->parent())
                    rootFolded = !item->isExpanded();
                else if (!item->isExpanded() && item->childCount()) {
                    if (item->type() == media::CameraRow)
                        foldedDevices.insert(item->data(0, Qt::UserRole).toInt());
                    else
                        foldedGroups.insert(item->text(0));
                }
            }
        } else if (!filtering && (!currentItem() || !currentItem()->isSelected()))
            current = beforeSearch;
        filtered = filtering;
        return current;
    }
    QSet<QString> foldedGroups;
    QSet<int> foldedDevices;
    bool rootFolded = false;

  private:
    bool filtered = false;
    Selection beforeSearch;
};

// Keep navigation and the clock visible when there is no room for the title.
class HeaderText final : public QLabel {
  public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }
    void paintEvent(QPaintEvent *event) override {
        if (width() >= sizeHint().width())
            QLabel::paintEvent(event);
    }
};

const QStringList pages = {"视频监控",   "设备参数",   "48M 管理",       "摄像机管理", "ONVIF",
                           "目标与告警", "电子地图",   "日志查询",       "本地识别",   "视频回放",
                           "基本设置",   "录像机管理", "广域光电搜索器", "用户管理",   "其他设置"};
const QStringList keys = {"video",    "device", "tofu",  "fleet", "onvif",  "events", "map",  "logs",
                          "local-ai", "review", "basic", "nvr",   "search", "users",  "other"};
QToolButton *tab(const QString &text, console::Symbol icon, bool top = true) {
    auto *button = new QToolButton;
    button->setObjectName("goto" + text);
    button->setProperty(top ? "menuTop" : "menuSide", true);
    button->setCheckable(true);
    button->setAutoExclusive(true);
    button->setText(text);
    button->setIcon(console::symbol(icon));
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    if (top && compactMast) {
        button->setIconSize({16, 16});
        button->setStyleSheet("QToolButton{font-size:11px;padding:0 1px}");
        button->setFixedSize(64, 38);
    } else {
        button->setIconSize({30, 30});
        button->setFixedSize(top ? 79 : 116, 65);
    }
    button->setCursor(Qt::PointingHandCursor);
    return button;
}
QLabel *heading(QString caption) {
    auto *l = new QLabel(caption);
    l->setAlignment(Qt::AlignCenter);
    l->setProperty("section", true);
    return l;
}
QTableWidget *timeline() {
    auto *table = new QTableWidget(0, 2);
    table->setHorizontalHeaderLabels({"时间", "消息"});
#ifdef Q_OS_WIN
    // Stretch the actual section. stretchLastSection keeps Qt's initial 100 px
    // width and can put the message header outside a narrow viewport.
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->setColumnWidth(0, 54);
    table->setStyleSheet("QTableWidget{font-size:11px;border:none}"
                         "QHeaderView::section{font-size:11px;padding:1px 0}");
#else
    table->horizontalHeader()->setStretchLastSection(true);
    table->setColumnWidth(0, 69);
    table->setStyleSheet("QTableWidget{font-size:12px;border:none}");
#endif
    table->verticalHeader()->setDefaultSectionSize(25);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setWordWrap(false);
    table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    return table;
}
} // namespace

Workbench::Workbench(Store &s, int initial, bool test) : store(s), checking(test) {
    setWindowIcon(QIcon(console::brand(128)));
    setWindowTitle("TOFU6指挥系统");
    auto *root = new QWidget;
    root->setObjectName("shell");
    setCentralWidget(root);
    auto *base = new QVBoxLayout(root);
    base->setContentsMargins(0, 0, 0, 0);
    base->setSpacing(1);
    mast = new QWidget;
    mast->setObjectName("mast");
    mast->setFixedHeight(compactMast ? 41 : 76);
    auto *header = new QHBoxLayout(mast);
    header->setContentsMargins(compactMast ? QMargins(6, 0, 3, 0) : QMargins(15, 4, 3, 5));
    header->setSpacing(6);
    auto *logo = new QLabel;
    logo->setObjectName("headerLogo");
    logo->setFixedSize(48, compactMast ? 36 : 48);
    logo->setAlignment(Qt::AlignCenter);
    logo->setPixmap(console::brand(logo->height()));
    header->addWidget(logo);
    header->addSpacing(7);
    auto *name = new QVBoxLayout;
    name->setSpacing(compactMast ? 1 : 2);
    const int inset = compactMast ? 1 : 4;
    name->setContentsMargins(0, inset, 0, inset);
    auto *title = new HeaderText("TOFU6指挥系统");
    title->setStyleSheet(QString("font-size:%1px;font-weight:550;color:white").arg(compactMast ? 15 : 24));
    auto *second = new HeaderText("TOFU6 Video Management Platform");
    second->setStyleSheet(QString("font-size:%1px;color:#d0d7df").arg(compactMast ? 11 : 12));
    name->addWidget(title);
    name->addWidget(second);
    subtitle = second;
    header->addLayout(name, 1);
    primaryBar = new QWidget;
    primaryBar->setObjectName("primaryNavigation");
    auto *primaryLayout = new QBoxLayout(QBoxLayout::LeftToRight, primaryBar);
    primaryLayout->setContentsMargins(0, 0, 0, 0);
    primaryLayout->setSpacing(compactMast ? 3 : 6);
    header->addWidget(primaryBar);
    auto nav = [&](int n, const QString &text, console::Symbol glyph) {
        auto *b = tab(text, glyph);
        headings[n] = b;
        primaryLayout->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this, n] { setPage(n == 3 ? lastOptions : n); });
    };
    nav(0, "视频监控", console::Live);
    nav(9, "视频回放", console::Replay);
    nav(6, "电子地图", console::Map);
    nav(7, "日志查询", console::Log);
    nav(3, "系统设置", console::Settings);
    extraClock = console::clockPanel();
    header->addWidget(extraClock);
    base->addWidget(mast);
    auto *body = new QHBoxLayout;
    body->setSpacing(1);
    base->addLayout(body, 1);
    auto *center = new QBoxLayout(QBoxLayout::LeftToRight);
    center->setSpacing(1);
    body->addLayout(center, 1);
    side = new QFrame;
    side->setObjectName("side");
    side->setFixedWidth(132);
    auto *navArea = new QScrollArea(side);
    auto *sideFrame = new QVBoxLayout(side);
    sideFrame->setContentsMargins(0, 0, 0, 0);
    sideFrame->addWidget(navArea);
    navArea->setFrameShape(QFrame::NoFrame);
    navArea->setWidgetResizable(true);
    navArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *navContent = new QWidget;
    navArea->setWidget(navContent);
    auto *subnav = new QBoxLayout(QBoxLayout::TopToBottom, navContent);
    subnav->setSpacing(3);
    subnav->setContentsMargins(3, 4, 3, 4);
    auto section = [&](int i, console::Symbol glyph) {
        auto *b = tab(pages[i], glyph, false);
        b->setFixedSize(116, 40);
        b->setIconSize({20, 20});
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        if (i == 12) {
            b->setIconSize({14, 14});
            b->setStyleSheet("font-size:12px;padding:1px;");
        }
        b->setEnabled(Operators::allowed(store.permissions, i));
        sections[i] = b;
        subnav->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this, i] { setPage(i); });
    };
    section(10, console::Settings);
    section(11, console::Replay);
    section(3, console::Camera);
    section(12, console::Scan);
    section(13, console::Tree);
    section(14, console::Network);
    section(1, console::Settings);
    section(4, console::Network);
    section(2, console::Rig);
    section(5, console::Event);
    section(8, console::Target);
    subnav->addStretch();
    auto *back = new QPushButton("返回监控");
    back->setObjectName("returnHome");
    subnav->addWidget(back);
    connect(back, &QPushButton::clicked, this, [this] { setPage(0); });
    center->addWidget(side);
    for (auto i = headings.begin(); i != headings.end(); ++i)
        i.value()->setEnabled(Operators::allowed(store.permissions, i.key()));
    if (!(store.permissions & 1)) {
        back->setText("返回首页");
        disconnect(back, nullptr, this, nullptr);
        connect(back, &QPushButton::clicked, this,
                [this] { setPage(Operators::landing(store.permissions)); });
    }
    stack = new QStackedWidget;
    center->addWidget(stack, 1);
    video = new VideoPage;
    device = new DevicePage;
    device->setMaintenanceAdmin(store.permissions == 127);
    tofu = new TofuPage;
    tofu->setTransmissionPermission([this] { return store.permissions == 127 && page == 2; });
    localAI = new LocalAIPage(video, tofu);
    onvif = new OnvifPage;
    fleet = new Fleet(s);
    fleet->profileInUse = [this](int id) {
        if (current.id == id || active.device.id == id || (restart && restart->plan.device.id == id))
            return true;
        for (auto it = linkedChannels.cbegin(); it != linkedChannels.cend(); ++it)
            if (it->device.id == id && !video->channelIdle(it.key()))
                return true;
        return false;
    };
    auto *imageMap = new ImageMap(s);
    atlas = new Atlas(s, true, imageMap);
    connect(imageMap, &ImageMap::selected, this, &Workbench::route);
    monitor = new QWidget;
    monitor->setObjectName("shell");
    auto *layout = new QHBoxLayout(monitor);
    layout->setSpacing(1);
    layout->setContentsMargins(0, 0, 0, 0);
    devices = buildDevices();
    controls = device->createMonitorPanel(monitor);
    controls->setProperty("archiveChannel", video->selectedChannel());
    connect(video, &VideoPage::selectedSourceChanged, controls, [this](int channel, const QString &) {
        controls->setProperty("archiveChannel", channel);
        auto *image = controls->findChild<QLabel *>("monitorMosaic");
        if (image && image->property("archiveChannel").isValid() &&
            image->property("archiveChannel").toInt() != channel) {
            image->setProperty("archiveChannel", {});
            image->setToolTip({});
            image->setText(ui::text("尚未加载拼接图"));
        }
    });
    device->setMonitorFrameProvider([this](const QString &ip) -> QImage {
        return video->selectedHost() == ip ? video->previewFrame(video->selectedChannel()) : QImage();
    });
#ifdef Q_OS_WIN
    // Give added desktop width to the channel grid. The panel can still
    // grow for wider translated labels or a different system font below.
    controls->setMinimumWidth(ui::english() ? 146 : 138);
#else
    controls->setMinimumWidth(ui::english() ? 347 : 259);
    controls->setMaximumWidth(ui::english() ? 386 : 325);
#endif
    if (auto *panel = qobject_cast<QScrollArea *>(controls)) {
        panel->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        // Native font metrics vary considerably. Fit the widest control row,
        // reserving room for vertical scrolling without hiding the fallback bar.
        auto fitControls = [panel, minimum = panel->minimumWidth()] {
            if (!panel->isVisible() || !panel->widget())
                return;
            const int content = qMax(panel->widget()->minimumSizeHint().width(),
                                     panel->widget()->minimumWidth());
            const int scroll = !compactMast || panel->verticalScrollBar()->maximum()
                                   ? panel->verticalScrollBar()->sizeHint().width()
                                   : 0;
            const int width = qBound(minimum, content + 2 * panel->frameWidth() + scroll, 520);
            if (width > panel->minimumWidth() || (compactMast && width < panel->minimumWidth())) {
                panel->setMaximumWidth(qMax(panel->maximumWidth(), width));
                panel->setMinimumWidth(width);
            }
        };
        connect(panel->horizontalScrollBar(), &QScrollBar::rangeChanged, panel, fitControls,
                Qt::QueuedConnection);
#ifdef Q_OS_WIN
        connect(panel->verticalScrollBar(), &QScrollBar::rangeChanged, panel, fitControls, Qt::QueuedConnection);
#endif
    }
#ifdef Q_OS_WIN
    // A nonzero stretch uses each panel's minimum size hint, so extra
    // controls (including a live 48M thumbnail) can claim the space they need.
    tree->setMinimumWidth(ui::english() ? 114 : 107);
    layout->addWidget(devices, 1);
    layout->addWidget(video, 100);
    layout->addWidget(controls, 1);
#else
    devices->setMinimumWidth(233);
    devices->setMaximumWidth(330);
    layout->addWidget(devices, 19);
    layout->addWidget(video, 60);
    layout->addWidget(controls, 21);
#endif
    // Scroll monitor and playback content instead of growing the window on small screens.
    // Keep navigation indices stable. A direct 48M launch need not query history,
    // enumerate serial devices or construct the operator editor before first use.
    for (QWidget *w : QList<QWidget *>{monitor, device, tofu, fleet, onvif, nullptr, atlas, nullptr, localAI,
                                      buildPreferences(), nullptr, nullptr}) {
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        if (w)
            scroll->setWidget(w);
        stack->addWidget(scroll);
    }
    if (initial != 2)
        for (int index : {5, 7, 13, 14})
            ensureAuxiliaryPage(index);
    for (int i = 0; i < 10; ++i) {
        auto *shortCut =
            new QShortcut(QKeySequence::fromString(QSettings()
                                                       .value("desktop/key" + QString::number(i),
                                                              QString("Ctrl+%1").arg((i + 1) % 10))
                                                       .toString(),
                                                   QKeySequence::PortableText),
                          this);
        navigation << shortCut;
        shortCut->setEnabled(Operators::allowed(store.permissions, i));
        connect(shortCut, &QShortcut::activated, this, [this, i] { setPage(i); });
    }
    monitorKeys = new MonitorKeys(
        monitor, controls,
        [this] { return page == 0 && !immersive && Operators::allowed(store.permissions, 0); },
        [this] { return selectedControlReady(); });
    monitorKeys->reload(navigation);
#ifdef Q_OS_WIN
    tofu->setMotionKeys(monitorKeys);
#endif
    auto *navStyle = findChild<QComboBox *>("desktop/navStyle");
    auto place = [=](int index) {
        const bool primaryLeft = index < 2, secondaryTop = (index & 1) != 0;
        primaryLayout->setDirection(primaryLeft ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        primaryLayout->setAlignment(primaryLeft ? Qt::AlignTop : Qt::AlignVCenter);
        if (primaryLeft && primaryBar->parentWidget() != root) {
            header->removeWidget(primaryBar);
            body->insertWidget(0, primaryBar);
        } else if (!primaryLeft && primaryBar->parentWidget() != mast) {
            body->removeWidget(primaryBar);
            header->insertWidget(header->indexOf(extraClock), primaryBar);
        }
        primaryBar->setVisible(!immersive && !(returnFrom48 && page == 2));
        center->setDirection(secondaryTop ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        subnav->setDirection(secondaryTop ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        navArea->setHorizontalScrollBarPolicy(secondaryTop ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        navArea->setVerticalScrollBarPolicy(secondaryTop ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
        side->setMinimumSize(secondaryTop ? QSize(0, 68) : QSize(132, 0));
        side->setMaximumSize(secondaryTop ? QSize(QWIDGETSIZE_MAX, 68) : QSize(132, QWIDGETSIZE_MAX));
        QTimer::singleShot(0, this, [this, navArea] {
            if (side->isVisible() && sections.contains(page))
                navArea->ensureWidgetVisible(sections[page], 3, 3);
        });
    };
    connect(navStyle, &QComboBox::currentIndexChanged, this, place);
    place(navStyle->currentIndex());
    auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(esc, &QShortcut::activated, this, [this] {
        if (immersive)
            setImmersive(false);
        else if (page != 0)
            setPage(0);
    });
    connect(video, &VideoPage::fullscreenRequested, this, &Workbench::setImmersive);
    connect(video->findChild<QToolButton *>("playbackNvr"), &QToolButton::clicked, this, [this] {
        if (page != 9 || !Operators::allowed(store.permissions, 9))
            return;
        auto *review = video->findChild<media::Review *>();
        review->stop();
        {
            Nvr dialog(store.profiles(), this);
            dialog.exec();
        }
        review->refresh();
    });
    connect(video, &VideoPage::pollSwitching, device, &DevicePage::stopMotion);
    connect(video, &VideoPage::showStatistics, this, [this] {
        setPage(5);
        if (page == 5)
            events->showStatistics();
    });
    connect(video, &VideoPage::selectedSourceChanged, this, [this](int ch, const QString &ip) {
        displayTarget();
        if (localAI->runningChannel() &&
            (localAI->runningChannel() != ch || video->previewFrame(ch).isNull()))
            localAI->stop();
        if (video->channelIdle(ch))
            linkedChannels.remove(ch);
        if (page == 0 && ch != pairedChannel && !ip.isEmpty() && linkedChannels.contains(ch)) {
            auto plan = linkedChannels.value(ch);
            if (plan.device.ip == ip && (plan.control || plan.data))
                bindServices(plan);
        }
    });
    connect(device, &DevicePage::acquisitionRequested, this, [this](const QString &ip) {
        const int channel = video->selectedChannel();
        const auto generation = video->selectedGeneration();
        const auto user = store.operatorName;
        const auto current = [this, channel, generation, user, ip] {
            return store.permissions == 127 && store.operatorName == user && page == 0 &&
                   video->selectedChannel() == channel && video->selectedHost() == ip &&
                   video->selectedGeneration() == generation && !video->previewFrame(channel).isNull();
        };
        if (page != 0 || video->selectedHost() != ip ||
            !video->toggleAcquisition(device->captureSetup(channel, current)))
            report(ui::text("请先打开该设备的视频，等待画面显示后再采集。"));
    });
    connect(device, &DevicePage::modeConfirmed, this, [this](const QString &ip) {
        if (video->selectedHost() == ip)
            video->stopAcquisition();
    });
    connect(device, &DevicePage::parametersRequested, this, [this](bool settings) {
#ifdef Q_OS_WIN
        if (settings && page == 0 && !immersive && Operators::allowed(store.permissions, 1)) {
            showMonitorSettings();
            return;
        }
#else
        Q_UNUSED(settings)
#endif
        setPage(1);
    });
    connect(tofu, &TofuPage::deviceDetailsRequested, this, [this] { setPage(1); });
    connect(device, &DevicePage::transmissionRequested, this,
            [this](int target, const QString &hex, const QString &ip) {
                if (!ip.isEmpty() && tofu->connectedPort() && tofu->currentHost() != ip) {
                    report(ui::text("数据通道与当前设备不一致"));
                    return;
                }
                setPage(2);
                if (page == 2)
                    tofu->showTransmission(target, hex);
            });
    connect(device, &DevicePage::regionsRequested, this, [this] {
        setPage(2);
        tofu->showShieldControls();
    });
    connect(device, &DevicePage::controlReading, tofu, &TofuPage::controlReading);
    connect(tofu, &TofuPage::maintenanceRequested, device, &DevicePage::requestMaintenance);
    connect(device, &DevicePage::maintenanceResult, tofu, &TofuPage::maintenanceResult);
    connect(tofu, &TofuPage::positionSession, atlas, &Atlas::setPositionSession);
    connect(atlas, &Atlas::positionRequested, tofu, &TofuPage::requestPosition);
    connect(tofu, &TofuPage::positionResult, atlas, &Atlas::positionResult);
    connect(fleet, &Fleet::selected, this, &Workbench::route);
    connect(atlas, &Atlas::selected, this, &Workbench::route);
    connect(&s, &Store::devicesChanged, this, &Workbench::renderProfiles);
    connect(&s, &Store::devicesChanged, this, [this] {
        if (restart && restart->plan.device.id) {
            const auto devices = store.profiles();
            if (std::none_of(devices.cbegin(), devices.cend(), [this](const Profile &record) {
                    return record.enabled && record.id == restart->plan.device.id &&
                           record.toJson() == restart->plan.device.toJson();
                }))
                abortRestart();
        }
        for (const auto &profile : store.profiles()) {
            const auto changed = [&](const Profile &old) {
                return old.id == profile.id &&
                       (!profile.enabled || old.ip != profile.ip || old.control != profile.control ||
                        old.data != profile.data || old.kind != profile.kind ||
                        old.ipcType != profile.ipcType || old.scanDirection != profile.scanDirection ||
                        old.main != profile.main || old.sub != profile.sub);
            };
            if (!profile.enabled && Access::hasStartup(store, profile.id))
                Access::forgetStartup(store);
            for (auto it = linkedChannels.begin(); it != linkedChannels.end();)
                if (changed(it->device))
                    it = linkedChannels.erase(it);
                else
                    ++it;
            if (changed(current) || changed(active.device)) {
                cancelAccess();
                authenticatedHost.clear();
                unbind();
                device->stopAll();
                tofu->stopAll();
                current = {};
                session->setText(ui::text("未连接设备"));
                displayTarget();
                report(ui::text(profile.enabled
                                    ? "接入参数已变更。原控制与数据会话已断开，请核对后重新接入。"
                                    : "档案停用，已断开控制及数据会话。正在播放的视频可在通道内单独停止。"));
            }
        }
    });
    connect(&s, &Store::deviceRemoved, this, [this](const Profile &p) {
        Access::forgetProfile(store, p);
        for (auto it = linkedChannels.begin(); it != linkedChannels.end();) {
            if (it.value().device.id == p.id)
                it = linkedChannels.erase(it);
            else
                ++it;
        }
        if (current.id == p.id) {
            cancelAccess();
            authenticatedHost.clear();
            unbind();
            device->stopAll();
            tofu->stopAll();
            current = {};
            session->setText(ui::text("未连接设备"));
            report(ui::text("档案已移除，已停止相关控制与图像会话"));
        }
    });
    connect(&s, &Store::errorOccurred, this, [this](const QString &msg) { report(msg); });
    session = new QLabel("未连接设备");
    session->setObjectName("currentSession");
    session->setTextFormat(Qt::PlainText);
    session->setMaximumWidth(200);
    session->setStyleSheet("padding-left:6px;color:#a7d8fa");
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(session);
#ifdef Q_OS_WIN
    // Only a direct 48M launch uses the compact frame. Preserve the normal
    // navigation when the operator selects 48M from the monitoring workspace.
    if (initial == 2 && Operators::allowed(store.permissions, 2) && Operators::landing(store.permissions) >= 0) {
        returnFrom48 = new QPushButton(ui::text("返回首页"));
        returnFrom48->setObjectName("tofuReturnHome");
        returnFrom48->setStyleSheet("font-size:12px;padding:2px 7px");
        statusBar()->addPermanentWidget(returnFrom48);
        connect(returnFrom48, &QPushButton::clicked, this,
                [this] { setPage(Operators::landing(store.permissions)); });
    }
#endif
    if (store.remote()) {
        auto *workspace = new QLabel(ui::text(!store.serverSchema()              ? "文件工作库"
                                              : store.db.driverName() == "QODBC" ? "ODBC"
                                                                                 : "服务器库"));
        workspace->setObjectName("activeServer");
        workspace->setToolTip(::workspace::displayName(store).toHtmlEscaped());
        statusBar()->addWidget(workspace);
    }
    link = new QCheckBox("登录后联接 8089");
    link->setObjectName("joinData");
    link->setToolTip("手动建立控制会话后联接同一设备的数据口。快速查询不会触发。");
    auto *control = new QLabel("控制  ·  未连接");
    auto *data = new QLabel("数据  ·  未连接");
    control->setObjectName("controlState");
    data->setObjectName("dataState");
    for (auto *l : {control, data}) {
        l->setTextFormat(Qt::PlainText);
        l->setStyleSheet("font-size:12px;padding:2px 6px;color:#d4dfe9");
        statusBar()->addPermanentWidget(l);
    }
    statusBar()->addPermanentWidget(link);
    auto *halt = new QPushButton("全部断开");
    halt->setObjectName("stopAll");
    halt->setStyleSheet("font-size:12px;padding:2px 9px");
    statusBar()->addPermanentWidget(halt);
    connect(halt, &QPushButton::clicked, this, [this] {
        for (const auto &id : QStringList{"plcEnabled", "qrEnabled"})
            if (auto *flag = findChild<QCheckBox *>(id))
                flag->setChecked(false);
        if (auto *ports = findChild<SerialBridge *>())
            ports->closePorts();
        stop();
        report(ui::text("已停止取流、设备连接、重连与本地识别"));
    });
    auto display = [this](QLabel *label, QString channel, const QString &ip, int port, const QString &state) {
        // Keep the original status signal for the connection state machine.
        const auto caption = ui::text(channel);
        const auto status = ui::text(state);
        const auto text = QString("%1  %2:%3  ·  %4").arg(caption, ip, QString::number(port), status);
        label->setToolTip(text);
        label->setText(label->fontMetrics().elidedText(text, Qt::ElideRight, 310));
        report(QString("%1 %2:%3  %4").arg(caption, ip, QString::number(port), status));
    };
    connect(device, &DevicePage::controlStatus, this,
            [this, control, display](auto ip, int port, auto state) {
                display(control, "控制", ip, port, state);
                if (page == 2 && !joined && active.control && active.data && active.device.ip == ip &&
                    active.device.control == port && current.ip == ip && current.control == port &&
                    current.data == active.device.data)
                    tofu->pairedConnectionResult(ip, port, current.data, state);
            });
    connect(tofu, &TofuPage::dataStatus, this,
            [data, display](auto ip, int port, auto state) { display(data, "数据", ip, port, state); });
    bindDeviceActions();
    connect(device, &DevicePage::hostChanged, this, [this](const QString &ip) {
        monitorSession = viaMonitor;
        if (restart)
            abortRestart();
        if (ip != current.ip) {
            linkedChannels.clear();
            cancelAccess();
            current = Profile{};
            current.ip = ip;
        }
        if (tofu->currentHost() != ip) {
            tofu->stopAll();
            joined = false;
            tofu->setHost(ip);
            tofu->setControlPort(current.control);
            tofu->setPort(current.data);
        }
        onvif->setHost(ip);
        session->setText(ip);
        displayTarget();
    });
    connect(device, &DevicePage::readyForData, this, [this](const QString &ip) {
        authenticatedHost = ip;
        if (link->isChecked())
            openData(ip, true);
    });
    connect(tofu, &TofuPage::pairedConnectionRequested, this, &Workbench::requestTofuPair);
    connect(tofu, &TofuPage::manualDataSession, this, [this] {
        abortRestart();
        joined = false;
        active.data = false;
        tofu->setBandSession(authenticatedHost, false);
        link->setChecked(false);
    });
    connect(tofu, &TofuPage::bandRequested, device, &DevicePage::requestBand);
    connect(device, &DevicePage::bandResult, tofu, &TofuPage::bandResult);
    connect(device, &DevicePage::sessionClosed, this, [this] {
#ifdef Q_OS_WIN
        closeMonitorSettings();
#endif
        authenticatedHost.clear();
        unbind();
    });
    connect(link, &QCheckBox::toggled, this, [this](bool enabled) {
        abortRestart();
        if (active.control && active.device.ip == current.ip)
            active.data = enabled;
        if (linkedChannels.contains(pairedChannel))
            linkedChannels[pairedChannel].data = enabled;
        if (!enabled)
            unbind();
        else if (!authenticatedHost.isEmpty())
            openData(authenticatedHost, true);
    });
    retry.setSingleShot(true);
    connect(&retry, &QTimer::timeout, this, &Workbench::dial);
    connect(device, &DevicePage::monitorReady, this, [this](const QString &ip, bool auth) {
        if (!active.control || ip != active.device.ip)
            return;
        attempts = 0;
        if (restoreRetry) {
            active.retry = *restoreRetry;
            restoreRetry.reset();
            if (active.video && !video->channelIdle(pairedChannel))
                linkedChannels.insert(pairedChannel, active);
        }
        if (active.data && !joined)
            openData(ip, auth);
        displayTarget();
    });
    connect(device, &DevicePage::monitorEnded, this, [this](const QString &ip, bool again) {
        if (ip != active.device.ip || !active.control)
            return;
        unbind();
        if (again && active.retry && attempts < 4) {
            const int wait = 2 << attempts++;
            retry.start(wait * 1000);
            report(ui::text("%1 秒后重连控制通道").arg(wait));
        } else {
            if (again && active.retry)
                report(ui::text("控制重连已达上限，请检查设备"));
            linkedChannels.remove(pairedChannel);
            cancelAccess();
        }
    });
    connect(device, &DevicePage::activity, this, [this](const QString &msg) {
        store.log("设备控制", msg, current.ip, eventChannel(current.ip));
        report(msg);
    });
    bindAlarmSources();
    auto *tablePolicy = findChild<QComboBox *>("desktop/tablePolicy");
    connect(tablePolicy, &QComboBox::currentIndexChanged, fleet, &Fleet::setTablePolicy);
    fleet->setTablePolicy(tablePolicy->currentIndex());
    connect(video->findChild<media::Review *>(), &media::Review::userAction, this,
            [this](const QString &detail, int channel) { store.log("用户操作", detail, {}, channel); });
    connect(video, &VideoPage::activity, this, [this](const QString &msg, int channel) {
        store.log("视频", msg, {}, channel);
        report(msg);
    });
    connect(video, &VideoPage::tipRequested, this, [this](const QString &message, bool centered) {
        if (centered)
            console::information(this, "提示", message);
        else
            console::showTip(this, message);
    });
    connect(tofu, &TofuPage::deviceMessage, this, [this](const QJsonObject &msg) {
        if (msg["ControlType"].toString() == "AIInfo") {
            const auto ip = tofu->currentHost();
            const int port = tofu->connectedPort();
            store.ingest(ip, msg, nullptr, port ? eventChannel(ip, port) : 0);
        }
    });
    onvif->eventDevice = [this](const QUrl &endpoint) -> QString {
        if (!Operators::allowed(store.permissions, 4))
            return {};
        for (const auto &p : store.profiles()) {
            if (p.kind != "IPC" || !p.enabled || !Profile::validOnvif(p.ip, p.onvifEndpoint))
                continue;
            QUrl saved(p.onvifEndpoint, QUrl::StrictMode);
            saved.setPort(saved.port(saved.scheme() == "https" ? 443 : 80));
            if (saved == endpoint)
                return p.name;
        }
        return {};
    };
    connect(onvif, &OnvifPage::eventReceived, this,
            [this](const QString &name, const QString &ip, const QString &state, bool active) {
                const auto text = name + (ui::english() ? " " : "") + state;
                report(text, active);
                store.log("告警", text, ip);
                console::showTip(this, text);
            });
    connect(onvif, &OnvifPage::streamSelected, this, [this](const QString &url) {
        setPage(0);
        const auto ip = QUrl(url).host();
        if (video->playStream(url, {}, {}, true))
            store.log("ONVIF", "已提交预览请求", ip);
        else
            report(ui::text("ONVIF 预览未能启动，请检查当前通道与码流设置"));
    });
    connect(localAI, &LocalAIPage::streamAnalysis, this, [this](int ch, const QString &msg) {
        QSignalBlocker guard(analyze);
        analyze->setChecked(ch != 0);
        analyze->setText(ui::text(ch ? "停止识别" : "本地识别"));
        report(msg);
    });
    if (!Operators::allowed(store.permissions, initial) || (initial == 13 && sections[13]->isHidden()))
        initial = Operators::landing(store.permissions);
    setPage(initial);
    renderProfiles();
    if (test)
        resize(1440, 860);
    else {
        auto geo = QSettings().value("desktop/geometry").toByteArray();
        if (geo.isEmpty() || !restoreGeometry(geo)) {
            auto size = QGuiApplication::primaryScreen()->availableGeometry().size();
            resize(qMin(1600, size.width() - 38), qMin(1020, size.height() - 68));
        }
        store.log("系统", "启动 " + pages.value(initial));
        if (!isolation::simulated() && initial == 0 && store.permissions == 127 && Access::hasStartup(store)) {
            Access a;
            if (Access::restore(store, a))
                connectPlan(a);
            else
                report(ui::text("启动设备或凭据已变化，请重新接入"));
        }
    }
}

QWidget *Workbench::buildDevices() {
    auto *area = new QFrame;
    area->setObjectName("side");
    auto *body = new QVBoxLayout(area);
#ifdef Q_OS_WIN
    body->setContentsMargins(1, 0, 1, 3);
    body->setSpacing(2);
    area->setStyleSheet("QPushButton,QLabel[section=\"true\"]{padding:2px 1px;font-size:11px}"
                        "QPushButton#alarmFollowLatest,QPushButton#alarmOpenEvent{padding:2px 0}"
                        "QToolButton{padding:2px} QTreeWidget,QLineEdit{font-size:11px}");
#else
    body->setContentsMargins(4, 0, 4, 3);
    body->setSpacing(4);
#endif
    auto *bar = new QHBoxLayout;
    bar->addWidget(heading("设备列表"), 1);
    auto *newEntry = new QToolButton;
    newEntry->setIcon(console::symbol(console::Add));
    newEntry->setToolTip("添加设备");
    newEntry->setObjectName("newDevice");
    bar->addWidget(newEntry);
    connect(newEntry, &QToolButton::clicked, this, [this] {
        Access a;
        if (Access::edit(this, store, a, checking))
            connectPlan(a);
    });
    auto *tools = new QToolButton;
    tools->setObjectName("deviceMenu");
    tools->setIcon(console::symbol(console::Settings));
    tools->setToolTip("设备管理与启动选项");
    tools->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(tools);
    menu->addAction("摄像机管理", this, [this] {
        fleet->setKindFilter("IPC");
        setPage(3);
    });
    menu->addAction("录像机管理", this, [this] { setPage(11); });
    menu->addAction("广域光电搜索器", this, [this] { setPage(12); });
    menu->addAction("ONVIF 取流", this, [this] { setPage(4); });
    menu->addAction("本地识别设置", this, [this] { setPage(8); });
    menu->addAction("停止当前通道", video, &VideoPage::stopCurrent);
    auto *clear = menu->addAction("取消启动自动接入", this, [this] {
        if (store.permissions != 127)
            return;
        if (!checking && !Access::forgetStartup(store))
            return report(ui::text("已取消自动接入。系统凭据库删除失败，请手动检查。"));
        report(ui::text("已取消下次启动自动接入"));
    });
    connect(menu, &QMenu::aboutToShow, this,
            [this, clear] { clear->setEnabled(store.permissions == 127 && Access::hasStartup(store)); });
    if (!(store.permissions & 16)) {
        for (auto *action : menu->actions())
            if (action->text() != "停止当前通道")
                action->setVisible(false);
    }
    const QStringList actions = {"deviceManageIpc", "deviceManageNvr", "deviceManageGss",    "deviceOnvif",
                                 "deviceAI",        "deviceStop",      "deviceForgetStartup"};
    for (int i = 0; i < actions.size(); ++i)
        menu->actions().at(i)->setObjectName(actions.at(i));
    tools->setMenu(menu);
    bar->addWidget(tools);
    body->addLayout(bar);
    search = new QLineEdit;
    search->setPlaceholderText("搜索设备或输入 IP");
#ifdef Q_OS_WIN
    search->setToolTip(ui::text("搜索设备或输入 IP"));
    if (ui::english())
        search->setPlaceholderText("Device or IP");
#endif
    search->setClearButtonEnabled(true);
    search->setObjectName("deviceSearch");
    body->addWidget(search);
    tree = new ProfileTree;
    tree->setHeaderHidden(true);
    tree->setDragEnabled(true);
    tree->setDragDropMode(QAbstractItemView::DragOnly);
    tree->setDefaultDropAction(Qt::CopyAction);
    tree->setIndentation(14);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    tree->setObjectName("deviceTree");
#ifdef Q_OS_WIN
    // Double-clicking a camera opens its preferred stream without collapsing it.
    tree->setIndentation(10);
    tree->setExpandsOnDoubleClick(false);
    tree->header()->setStretchLastSection(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
#else
    tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
#endif
    tree->setTextElideMode(Qt::ElideRight);
    tree->setMinimumHeight(85);
#ifdef Q_OS_WIN
    body->addWidget(tree, 2);
#else
    body->addWidget(tree, 5);
#endif
    connect(search, &QLineEdit::textChanged, this, &Workbench::renderProfiles);
    auto selected = [this](QTreeWidgetItem *item) {
        int id = item ? item->data(0, Qt::UserRole).toInt() : 0;
        if (id)
            for (auto &p : store.profiles())
                if (id == p.id)
                    return p;
        return Profile{};
    };
    connect(tree, &QTreeWidget::itemDoubleClicked, this, [this, selected](QTreeWidgetItem *item) {
        auto p = selected(item);
        if (p.id && p.enabled) {
            const int explicitStream = media::treeStream(item);
            if (explicitStream >= 0)
                return enroll(p, false, explicitStream, true);
            const int preferred = QSettings().value("desktop/stream", 0).toInt();
            enroll(p, false, preferred == 2 ? 1 : preferred == 1 ? 0 : -1, true);
        }
#ifdef Q_OS_WIN
        else if (item && !item->data(0, Qt::UserRole).isValid())
            item->setExpanded(!item->isExpanded());
#endif
    });
    connect(tree, &QTreeWidget::customContextMenuRequested, this, [this, selected](const QPoint &pt) {
        auto *row = tree->itemAt(pt);
        const auto p = selected(row);
        if (!p.id || !p.enabled)
            return;
        const int stream = media::treeStream(row);
        QMenu options(this);
        // The menu runs a nested event loop. A refresh can replace the row or
        // another database session can edit the device while it is open.
        auto add = [&](const QString &title, const QString &id, auto invoke) {
            auto *action = options.addAction(title, this, [this, p, invoke] {
                for (const auto &live : store.profiles())
                    if (live.id == p.id && live.enabled && live.toJson() == p.toJson())
                        return invoke(live);
                report(ui::text("设备档案已改变，请重新选择。"));
            });
            action->setObjectName(id);
        };
        add("主码流", "treeMain", [this](const Profile &item) { enroll(item, false, 0); });
        add("子码流", "treeSub", [this](const Profile &item) { enroll(item, false, 1); });
        options.addSeparator();
        add("接入设置", "treeAccess", [this, stream](const Profile &item) { enroll(item, true, stream); });
        add("设备参数", "treeConfig", [this](const Profile &item) { route(item, 0); });
        add("48M 管理", "treeTofu", [this](const Profile &item) { route(item, 1); });
        add("ONVIF 取流", "treeOnvif", [this](const Profile &item) { route(item, 5); });
        options.exec(tree->viewport()->mapToGlobal(pt));
    });
    auto *buttons = new QGridLayout;
    buttons->setSpacing(body->spacing());
    auto action = [buttons](int row, int col, console::Symbol icon, QString title, QString id) {
        auto *b = new QPushButton(title);
        // Reserve both columns for complete captions at the narrower Windows width.
        if (!compactMast)
            b->setIcon(console::symbol(icon));
        b->setObjectName(id);
        buttons->addWidget(b, row, col);
        return b;
    };
    auto *add = action(0, 0, console::Bolt, "自动接入", "quickAccess");
    add->setProperty("primary", true);
    auto *discover = action(0, 1, console::Scan, "搜索设备", "discover");
    auto *large = action(1, 0, console::Rig, "48M 管理", "openTofu");
    analyze = action(1, 1, console::Target, "本地识别", "analyzeLive");
    analyze->setCheckable(true);
    body->addLayout(buttons);
    auto *preview = new QToolButton;
    preview->setObjectName("dataPreview");
    preview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    preview->setFixedHeight(78);
    preview->setIconSize(QSize(112, 66));
    preview->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    preview->setText("48M 图像");
    preview->setToolTip("查看设备数据口最近一张图像与标注");
    preview->hide();
    body->addWidget(preview);
    connect(preview, &QToolButton::clicked, this, [this] { setPage(2); });
    connect(tofu, &TofuPage::imageReady, this, [this, preview] {
        const auto frame = tofu->previewFrame();
        if (frame.isNull())
            return;
        preview->setIcon(QPixmap::fromImage(
            frame.scaled(preview->iconSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        preview->setText(ui::text("48M 图像") + "\n" + QTime::currentTime().toString("HH:mm:ss"));
        preview->show();
    });
    connect(tofu, &TofuPage::previewReset, preview, [preview] {
        preview->hide();
        preview->setIcon({});
    });
    connect(add, &QPushButton::clicked, this, [this, selected] {
        auto p = selected(tree->currentItem());
        const QString host = CameraWire::canonical(search->text());
        if (!host.isEmpty() && p.ip != host)
            p = {};
        enroll(p, true, p.id ? media::treeStream(tree->currentItem()) : -1);
    });
    connect(search, &QLineEdit::returnPressed, add, &QPushButton::click);
    connect(discover, &QPushButton::clicked, this, &Workbench::lookup);
    connect(large, &QPushButton::clicked, this, [this] { setPage(2); });
    connect(analyze, &QPushButton::clicked, this, [this](bool on) {
        if (!on) {
            localAI->stop();
            return;
        }
        const auto channel = video->selectedChannel();
        if (video->previewFrame(channel).isNull()) {
            analyze->setChecked(false);
            report(ui::text("请先在当前通道打开视频"));
            return;
        }
        if (!localAI->analyzeChannel(channel)) {
            analyze->setChecked(false);
            if (Operators::allowed(store.permissions, 8))
                setPage(8);
            else
                report(ui::text("未能启动本地识别，请管理员核对通道模型和运行环境。"));
        }
    });
    auto *caption = heading("窗口信息");
#ifdef Q_OS_WIN
    auto *messageHeader = new QHBoxLayout;
    messageHeader->addWidget(caption, 1);
    body->addLayout(messageHeader);
#else
    body->addWidget(caption);
#endif
    auto *info = new QStackedWidget;
    messages = timeline();
    alerts = timeline();
    for (auto *t : {messages, alerts}) {
        t->setRowCount(32);
        info->addWidget(t);
    }
    messages->setObjectName("monitorMessages");
    alerts->setObjectName("monitorAlarms");
    body->addWidget(info, 6);
    auto *bottom = new QHBoxLayout;
    auto *group = new QButtonGroup(area);
#ifdef Q_OS_WIN
    if (Operators::allowed(store.permissions, 1)) {
        auto *test = new QPushButton(ui::text("设备测试"));
        test->setObjectName("showDeviceTest");
        bottom->setSpacing(2);
        messageHeader->addWidget(test);
        connect(test, &QPushButton::clicked, this, [this] {
            if (page != 0 || !Operators::allowed(store.permissions, 1))
                return;
            auto *dialog = findChild<QDialog *>("deviceTestWindow");
            if (!dialog) {
                dialog = new QDialog(this);
                dialog->setObjectName("deviceTestWindow");
                dialog->setWindowTitle(ui::text("设备测试"));
                auto *layout = new QVBoxLayout(dialog);
                auto *scroll = new QScrollArea;
                scroll->setWidgetResizable(true);
                scroll->setFrameShape(QFrame::NoFrame);
                testPanel = new DeviceTestPanel(store);
                scroll->setWidget(testPanel);
                if (isolation::simulated() && practiceServer) {
                    testPanel->enablePractice(*practiceServer, practiceProfileId, [this] {
                        return practiceServer && page == 0 && Operators::allowed(store.permissions, 1) &&
                               active.control && active.data && joined && authenticatedHost == "127.0.0.1" &&
                               current.id == practiceProfileId && active.device.id == practiceProfileId &&
                               current.ip == authenticatedHost && current.control == practiceServer->devicePort() &&
                               current.data == practiceServer->tofuPort() && tofu->connectedPort() == current.data;
                    });
                }
                layout->addWidget(scroll);
                dialog->resize(QSize(900, 660).boundedTo(screen()->availableGeometry().size() - QSize(36, 70)));
            }
            dialog->show();
            dialog->raise();
            dialog->activateWindow();
        });
    }
#endif
    for (int i : {1, 0}) {
        auto *b = new QPushButton(i ? "图文警情" : "窗口信息");
        b->setObjectName(i ? "showAlerts" : "showMessages");
        b->setCheckable(true);
        b->setChecked(!i);
        group->addButton(b, i);
        bottom->addWidget(b);
        connect(b, &QPushButton::clicked, this, [info, i, caption, b] {
            info->setCurrentIndex(i);
            caption->setText(b->text());
        });
    }
    body->addLayout(bottom);
    return area;
}

void Workbench::openAlarmRow(int row) {
    if (!alerts->item(row, 0))
        return;
    const auto id = alerts->item(row, 0)->data(Qt::UserRole).toLongLong();
    if (!id) {
        report(ui::text("该警情未成功保存"));
        return;
    }
    setPage(5);
    if (page == 5)
        events->showAlarm(id);
}

void Workbench::renderProfiles() {
    auto *view = static_cast<ProfileTree *>(tree);
    const auto term = search->text().trimmed();
    const bool filtering = !term.isEmpty();
    const auto selected = view->remember(filtering);
    tree->clear();
    auto *root = new QTreeWidgetItem(tree, {"Network Video"});
#ifndef Q_OS_WIN
    root->setIcon(0, console::symbol(console::Tree));
#endif
    root->setFlags(root->flags() & ~Qt::ItemIsDragEnabled);
    if (selected.root)
        tree->setCurrentItem(root);
    QMap<QString, QTreeWidgetItem *> groups;
    for (auto &p : store.profiles()) {
        if (!p.enabled || !(p.name + " " + p.ip + " " + p.group).contains(term, Qt::CaseInsensitive))
            continue;
        auto *parent = root;
        if (!p.group.isEmpty()) {
            if (!groups.contains(p.group)) {
                groups[p.group] = new QTreeWidgetItem(root, {p.group});
                groups[p.group]->setIcon(0, console::symbol(console::Network));
                groups[p.group]->setFlags(groups[p.group]->flags() & ~Qt::ItemIsDragEnabled);
                if (selected.group == p.group)
                    tree->setCurrentItem(groups[p.group]);
            }
            parent = groups[p.group];
        }
        auto *entry = new QTreeWidgetItem(parent, {p.name == p.ip ? p.ip : p.name + "   " + p.ip},
                                         media::CameraRow);
        entry->setData(0, Qt::UserRole, p.id);
        entry->setToolTip(0, p.ip + ui::text("   双击接入，拖到画面选择通道，右键选择码流"));
        entry->setIcon(0, console::symbol(console::Camera));
        if (p.id == selected.id)
            tree->setCurrentItem(entry);
#ifdef Q_OS_WIN
        if (p.kind == "IPC") {
            for (int stream : {0, 1}) {
                const auto label = ui::english() ? (stream ? "Sub Stream" : "Main Stream")
                                                 : (stream ? "子码流" : "主码流");
                auto *row = new QTreeWidgetItem(entry, {QString::fromUtf8(label)},
                                                stream ? media::SubStreamRow : media::MainStreamRow);
                row->setIcon(0, console::symbol(console::Replay));
                row->setData(0, Qt::UserRole, p.id);
                row->setToolTip(0, entry->toolTip(0));
                if (p.id == selected.id && stream == selected.stream)
                    tree->setCurrentItem(row);
            }
            entry->setExpanded(filtering || !view->foldedDevices.contains(p.id));
        }
#endif
    }
    for (auto it = groups.cbegin(); it != groups.cend(); ++it)
        it.value()->setExpanded(filtering || !view->foldedGroups.contains(it.key()));
    root->setExpanded(filtering || !view->rootFolded);
}
void Workbench::report(const QString &text, bool alarm) {
    auto *view = alarm ? alerts : messages;
    view->insertRow(0);
    auto *time = new QTableWidgetItem(QTime::currentTime().toString("HH:mm:ss"));
    time->setTextAlignment(Qt::AlignCenter);
    view->setItem(0, 0, time);
    auto *message = new QTableWidgetItem(text.simplified());
    message->setToolTip(text.toHtmlEscaped());
    if (alarm)
        message->setForeground(QColor("#ffc58c"));
    view->setItem(0, 1, message);
    const int limit = alarm ? alarmLimit : messageLimit;
    while (view->rowCount() > limit)
        view->removeRow(limit);
    view->scrollToTop();
}
void Workbench::lookup() {
    auto addr = discovery::choose(this);
    if (addr.isEmpty())
        return;
    search->setText(addr.host());
    QMessageBox choice(QMessageBox::Question, "设备接入", addr.host(), QMessageBox::Cancel, this);
    auto *quick = choice.addButton("自动接入", QMessageBox::AcceptRole);
    auto *soap = choice.addButton("ONVIF 取流", QMessageBox::ActionRole);
    choice.exec();
    if (choice.clickedButton() == quick)
        enroll();
    if (choice.clickedButton() == soap) {
        onvif->setEndpoint(addr);
        setPage(4);
    }
}
void Workbench::enroll(Profile p, bool edit, int stream, bool fromTree) {
    if (!p.id && p.ip.isEmpty()) {
        const QString keyword = search->text().trimmed();
        p.ip = CameraWire::canonical(keyword);
        QList<Profile> matches;
        if (!keyword.isEmpty())
            for (const auto &item : store.profiles()) {
                if (!item.enabled)
                    continue;
                if (!p.ip.isEmpty() ? item.ip == p.ip
                                    : (item.name + " " + item.group + " " + item.ip)
                                          .contains(keyword, Qt::CaseInsensitive))
                    matches.append(item);
            }
        if (matches.size() == 1)
            p = matches.first();
        else if (matches.size() > 1 || (!keyword.isEmpty() && p.ip.isEmpty())) {
            const QString hint = matches.isEmpty() ? "未找到匹配档案，请输入设备 IPv4 地址或点击 ＋ 新增设备"
                                                   : "匹配到多个档案，请在设备列表中选择一项后接入";
            report(ui::text(hint));
            if (tipMs >= 0)
                statusBar()->showMessage(ui::text(hint), tipMs);
            search->setFocus();
            return;
        }
    }
    if (!p.enabled) {
        report(ui::text("该档案已停用，请先在系统设置中启用"));
        return;
    }
    auto a = Access::from(store, p);
    if (stream >= 0)
        a.sub = stream;
    // A row preselects the stream in the editor without turning on auto-preview.
    if (stream >= 0 && !edit) {
        a.video = true;
        if (a.device.kind == "NVR") {
            a.control = false;
            a.data = false;
        }
    }
    if (!edit && a.needsLogin()) {
        Access stored;
        if (active.device.id == p.id && active.device.ip == p.ip && active.device.control == p.control &&
            active.device.data == p.data && active.device.kind == p.kind && active.device.main == p.main &&
            active.device.sub == p.sub && !active.user.isEmpty()) {
            a.user = active.user;
            a.secret = active.secret;
        } else if (!checking && a.startup && Access::restore(store, stored) && stored.device.id == p.id) {
            a.user = stored.user;
            a.secret = stored.secret;
        } else
            edit = true;
    }
    if ((edit || !p.id) && !Access::edit(this, store, a, checking))
        return;
    if (fromTree && a.video) {
        const int policy = QSettings().value("desktop/openPolicy", 0).toInt();
        if (!a.device.validate().isEmpty() || QUrl(a.url()).host() != a.device.ip)
            return connectPlan(a);
        if (policy == 1 || (policy != 2 && !video->channelIdle(video->selectedChannel()))) {
            int idx = 1;
            while (idx <= VideoPage::ChannelCount && !video->channelIdle(idx))
                ++idx;
            if (idx > VideoPage::ChannelCount) {
                const auto message = ui::text("没有空闲通道，请先停止一路视频");
                console::information(this, "提示", message);
                return report(message);
            }
            video->selectChannel(idx);
        } else if (policy == 2 && !video->channelIdle(video->selectedChannel())) {
            if (!video->replaceable() || !device->canDragVideo() || restart)
                return report(ui::text("当前正在录像或执行操作，请结束后再替换"));
            const int channel = video->selectedChannel();
            const auto generation = video->selectedGeneration();
            if (QMessageBox::warning(
                    this, "切换当前通道",
                    ui::text("停止通道 %1 的预览，改为接入 %2？").arg(channel).arg(a.device.ip),
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes ||
                video->selectedChannel() != channel || video->selectedGeneration() != generation ||
                !video->replaceable() || !device->canDragVideo() || restart)
                return;
            const auto records = store.profiles();
            if (std::none_of(records.begin(), records.end(), [&](const auto &record) {
                    return record.enabled && record.id == p.id && record.toJson() == p.toJson();
                }))
                return report(ui::text("设备档案已变化，未切换通道"));
            // playStream validates the source and waits for the previous decoder before launching.
            // A separate asynchronous stop here would require a second double-click.
        }
    }
    connectPlan(a);
}

void Workbench::connectPlan(const Access &a) {
    if (!a.device.validate().isEmpty()) {
        report(ui::text(a.device.validate()));
        return;
    }
    if (a.video && QUrl(a.url()).host() != a.device.ip) {
        report(ui::text("该档案的码流来自其他主机，请在视频源设置中单独打开"));
        setPage(0);
        video->openSource(a.url());
        return;
    }
    setPage(0);
    if (a.video) {
        const bool use = a.shared && QUrl(a.url()).scheme().startsWith("rtsp");
        if (!video->playStream(a.url(), use ? a.user : QString(), use ? a.secret : QString(), a.retry)) {
            report(ui::text("视频通道正在使用或地址无效，请检查视频设置"));
            if ((!a.control && !a.data) || !video->channelIdle(video->selectedChannel()))
                return;
        }
    }
    if (a.video && (a.control || a.data) && !video->channelIdle(video->selectedChannel()))
        linkedChannels[video->selectedChannel()] = a;
    else
        linkedChannels.remove(video->selectedChannel());
    bindServices(a);
    if (a.data && !a.video && !a.control)
        setPage(2);
}
void Workbench::bindServices(const Access &a) {
    abortRestart();
    cancelAccess();
    authenticatedHost.clear();
    unbind();
    device->stopAll();
    tofu->stopAll();
    onvif->stopAll();
    current = a.device;
    device->setHost(current.ip);
    device->setPort(current.control);
    tofu->setHost(current.ip);
    tofu->setControlPort(current.control);
    tofu->setPort(current.data);
    tofu->setAutoReconnect(a.retry);
    onvif->setProfileEndpoint(current.ip, current.onvifEndpoint);
    active = a;
    pairedChannel = video->selectedChannel();
    session->setText(current.ip);
    {
        QSignalBlocker guard(link);
        link->setChecked(a.data && a.control);
    }
    report(ui::text("通道 %1  接入 %2").arg(pairedChannel).arg(current.ip));
    displayTarget();
    if (a.control)
        dial();
    else {
        active.secret.clear();
        active.user.clear();
        if (a.data)
            openData(current.ip, false);
    }
}
void Workbench::dial() {
    if (active.device.ip.isEmpty() || !active.control)
        return;
    const QScopedValueRollback<bool> dialGuard(viaMonitor, true);
    if (!device->connectFromMonitor(active.device.ip, active.device.control, active.user, active.secret))
        report(ui::text("控制连接未启动，请检查设备与登录设置"));
}
void Workbench::openData(const QString &ip, bool authorized) {
    if (ip.isEmpty() || joined)
        return;
    tofu->stopAll();
    tofu->connectDevice(ip, current.ip == ip ? current.data : 8089);
    tofu->setBandSession(ip, authorized);
    joined = authorized || (active.control && active.device.ip == ip);
}
void Workbench::unbind() {
    if (testPanel)
        testPanel->stopPractice();
    tofu->setBandSession(current.ip, false);
    if (joined) {
        joined = false;
        tofu->stopAll();
    }
}
void Workbench::cancelAccess() {
#ifdef Q_OS_WIN
    closeMonitorSettings();
#endif
    restoreRetry.reset();
    retry.stop();
    attempts = 0;
    active = Access{};
    pairedChannel = 0;
}
// Use the session that received the packet. Selection can move independently,
// and two saved profiles can share an address.
int Workbench::eventChannel(const QString &ip, int dataPort) const {
    if (pairedChannel < 1 || pairedChannel > VideoPage::ChannelCount || ip.isEmpty() || current.ip != ip ||
        active.device.ip != ip)
        return 0;
    if (dataPort)
        return active.data && current.data == dataPort && active.device.data == dataPort &&
                       tofu->currentHost() == ip && tofu->connectedPort() == dataPort &&
                       (!active.control || joined)
                   ? pairedChannel
                   : 0;
    return active.control && monitorSession && current.control == active.device.control ? pairedChannel : 0;
}

bool Workbench::selectedControlReady() const {
    return Operators::allowed(store.permissions, 1) && monitorSession && active.control &&
           !authenticatedHost.isEmpty() && authenticatedHost == active.device.ip &&
           authenticatedHost == current.ip && current.control == active.device.control &&
           video->selectedChannel() == pairedChannel &&
           (video->selectedHost() == authenticatedHost || (!active.video && video->channelIdle(pairedChannel)));
}

#ifdef Q_OS_WIN
void Workbench::closeMonitorSettings() {
    if (monitorSettings)
        monitorSettings->reject();
}

void Workbench::showMonitorSettings() {
    if (monitorSettings) {
        if (monitorSettings->isMinimized())
            monitorSettings->showNormal();
        monitorSettings->raise();
        monitorSettings->activateWindow();
        return;
    }
    if (testPanel)
        testPanel->stopPractice();
    device->stopMotion();
    const int channel = video->selectedChannel();
    const auto generation = video->selectedGeneration();
    const auto user = store.operatorName;
    const int permissions = store.permissions;
    const bool live = selectedControlReady();
    auto *dialog = new QDialog(this, Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint |
                                       Qt::WindowMaximizeButtonHint);
    monitorSettings = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("monitorSettingsWindow");
    dialog->setWindowTitle((ui::english() ? QString("System Configuration · Channel %1")
                                         : QString("参数设置 · 通道 %1")).arg(channel));
    auto *layout = new QVBoxLayout(dialog);
    auto *home = qobject_cast<QScrollArea *>(stack->widget(1));
    QScrollArea *scroll = nullptr;
    if (live) {
        // A single controller owns the login, pending reads and heartbeat. Return
        // the same widget synchronously before navigation or session teardown.
        scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        device->setMonitorSettingsMode(true);
        scroll->setWidget(home->takeWidget());
        auto *pages = new QTabWidget;
        pages->setObjectName("monitorSettingsViews");
        auto *overview = new MonitorConfiguration(device, [this, dialog, pages](int code) {
            if (monitorSettings == dialog && selectedControlReady() && device->selectMonitorParameter(code))
                pages->setCurrentIndex(1);
        });
        pages->addTab(overview, ui::english() ? "Configuration" : "参数总览");
        pages->addTab(scroll, ui::english() ? "Details" : "详细设置");
        layout->addWidget(pages);
    } else {
        // A preview alone must never expose another channel's values or controls.
        auto *note = new QLabel(ui::english()
            ? "Parameter list only. Sign in to the control session for this channel to read or edit settings."
            : "当前仅显示参数目录。登录本通道的控制会话后可读取和修改参数。");
        note->setWordWrap(true);
        layout->addWidget(note);
        layout->addWidget(new MonitorConfiguration(nullptr, [](int) {}));
    }
    connect(dialog, &QDialog::finished, this, [this, home, scroll, dialog, live] {
        if (dialog != monitorSettings)
            return;
        monitorSettings.clear();
        dialog->setObjectName({});
        if (live) {
            home->setWidget(scroll->takeWidget());
            device->setMonitorSettingsMode(false);
        }
    });
    auto validate = [this, dialog, channel, generation, user, permissions, live] {
        if (dialog == monitorSettings &&
            (video->selectedChannel() != channel || video->selectedGeneration() != generation ||
             user != store.operatorName || permissions != store.permissions || live != selectedControlReady()))
            closeMonitorSettings();
    };
    connect(video, &VideoPage::selectedSourceChanged, dialog, validate);
    connect(device, &DevicePage::monitorReady, dialog, validate);
    auto *guard = new QTimer(dialog);
    connect(guard, &QTimer::timeout, dialog, validate);
    guard->start(150);
    dialog->resize((live ? QSize(1190, 740) : QSize(1050, 510))
                       .boundedTo(screen()->availableGeometry().size() - QSize(36, 70)));
    dialog->show();
}
#endif

void Workbench::displayTarget() {
    auto ip = video->selectedHost();
    if (ip.isEmpty() && pairedChannel == video->selectedChannel() && active.control && !active.video &&
        video->channelIdle(pairedChannel))
        ip = active.device.ip;
    device->setMonitorTarget(page == 0 ? ip : QString{});
    const auto ch = video->selectedChannel();
    const auto plan = linkedChannels.constFind(ch);
    if (page == 0 && !ip.isEmpty() && ch == pairedChannel && plan != linkedChannels.cend() && plan->control &&
        plan->video && plan->device.ip == ip && plan->device.kind != "NVR" && plan->device.id > 0 &&
        plan->device.toJson() == active.device.toJson() && plan->device.id == active.device.id &&
        video->selectedHost() == ip)
        device->setMonitorDeviceType(ip, plan->device.kind == "IPC" ? plan->device.ipcType : QString(), ch,
                                     plan->device.scanDirection);
    else
        device->setMonitorDeviceType({}, {}, -1);
}
void Workbench::route(const Profile &p, int action) {
    constexpr int destinations[]{1, 2, 0, 0, 6, 4};
    if (action < 0 || action >= 6 || !Operators::allowed(store.permissions, destinations[action])) {
        report(ui::text("当前操作员无此页面权限"));
        statusBar()->showMessage(ui::text("当前操作员无此页面权限"), tipMs < 0 ? 3000 : tipMs);
        return;
    }
    abortRestart();
    if (action == 2 || action == 3) {
        enroll(p, false, action - 2);
        return;
    }
    if (action == 4) {
        if (p.located && p.id) {
            atlas->locate(p);
            setPage(6);
        } else if (tipMs >= 0)
            statusBar()->showMessage("请先保存带经纬度的档案", tipMs);
        return;
    }
    if (action == 5) {
        onvif->setProfileEndpoint(p.ip, p.onvifEndpoint);
        setPage(4);
        return;
    }
    if (current.ip != p.ip || current.control != p.control || current.data != p.data) {
        linkedChannels.clear();
        cancelAccess();
        authenticatedHost.clear();
        unbind();
        device->stopAll();
        tofu->stopAll();
    }
    current = p;
    device->setHost(p.ip);
    device->setPort(p.control);
    tofu->setHost(p.ip);
    tofu->setControlPort(p.control);
    tofu->setPort(p.data);
    onvif->setProfileEndpoint(p.ip, p.onvifEndpoint);
    session->setText(p.ip);
    setPage(action == 1 ? 2 : 1);
}
void Workbench::ensureAuxiliaryPage(int index) {
    if (index != 5 && index != 7 && index != 13 && index != 14)
        return;
    auto *area = qobject_cast<QScrollArea *>(stack->widget(index >= 13 ? index - 3 : index));
    if (!area || area->widget())
        return;
    if (index == 5) {
        events = new Journal(store, false, nullptr, false);
        events->bindHistory(tofu, [this](const QString &ip, int port) {
            if (!joined || !active.control || !monitorSession || authenticatedHost != ip ||
                active.device.control != current.control)
                return 0;
            return eventChannel(ip, port);
        });
        area->setWidget(events);
    } else if (index == 7) {
        logs = new Journal(store, true, nullptr, false);
        area->setWidget(logs);
    } else if (index == 13) {
        area->setWidget(new Operators(store));
    } else {
        area->setWidget(buildSerial());
    }
}

void Workbench::setPage(int i) {
    if (i < 0 || i >= pages.size())
        return;
    if (!Operators::allowed(store.permissions, i) || (i == 13 && sections[13]->isHidden())) {
        report(ui::text("当前操作员无此页面权限"));
        statusBar()->showMessage(ui::text("当前操作员无此页面权限"), tipMs < 0 ? 3000 : tipMs);
        return;
    }
    if (immersive && i != page)
        setImmersive(false);
#ifdef Q_OS_WIN
    if (i != 0)
        closeMonitorSettings();
#endif
    if (i != 0 && testPanel)
        testPanel->stopPractice();
    ensureAuxiliaryPage(i);
    page = i;
    if (returnFrom48) {
        mast->setVisible(i != 2 && !immersive);
        primaryBar->setVisible(i != 2 && !immersive);
        returnFrom48->setVisible(i == 2);
    }
    if (i == 6)
        atlas->loadLocalOnce();
    if (i == 11 || i == 12 || i == 3)
        fleet->setKindFilter(i == 11 ? "NVR" : i == 12 ? "GSS" : "IPC");
    if (i == 3 || i >= 10)
        lastOptions = i;
    if (sections.contains(i) && i != 2) {
        auto *button = sections[i];
        if (auto *scroll = side->findChild<QScrollArea *>())
            scroll->ensureWidgetVisible(button, 0, 2);
    }
    stack->setCurrentIndex(i == 9               ? 0
                           : i == 10            ? 9
                           : i == 11 || i == 12 ? 3
                           : i == 13            ? 10
                           : i == 14            ? 11
                                                : i);
    side->setVisible(sections.contains(i) && i != 2);
    headings.value(i, headings[3])->setChecked(true);
    if (sections.contains(i))
        sections[i]->setChecked(true);
    // Never lay out the wider playback panel alongside both monitor sidebars.
    // That transient minimum width can push the disconnect button off screen.
    if (i == 0)
        video->setPlayback(false);
    devices->setVisible(i == 0 && !immersive);
    controls->setVisible(i == 0 && !immersive);
    link->setVisible(i == 1 || i == 2);
    if (i == 9)
        video->setPlayback(true);
    if (i == 5)
        events->refresh();
    if (i == 7)
        logs->refresh();
    displayTarget();
}
void Workbench::setImmersive(bool on) {
    if (on == immersive)
        return;
#ifdef Q_OS_WIN
    closeMonitorSettings();
#endif
    if (on)
        previousFull = isFullScreen();
    immersive = on;
    video->setFullScreenMode(on);
    mast->setVisible(!on);
    primaryBar->setVisible(!on);
    devices->setVisible(!on && page == 0);
    controls->setVisible(!on && page == 0);
    statusBar()->setVisible(!on);
    if (!previousFull)
        setWindowState(windowState().setFlag(Qt::WindowFullScreen, on));
}
void Workbench::stop() {
    if (testPanel)
        testPanel->stopPractice();
    abortRestart();
    if (auto *inputs = findChild<CaptureInput *>())
        inputs->stop();
    linkedChannels.clear();
    cancelAccess();
    authenticatedHost.clear();
    localAI->stop();
    tofu->setBandSession(current.ip, false);
    joined = false;
    device->stopAll();
    tofu->stopAll();
    onvif->stopAll();
    video->stopAll();
    session->setText(ui::text("未连接设备"));
    displayTarget();
}
Workbench::~Workbench() {
    // Direct destruction can bypass closeEvent. Session shutdown emits synchronous
    // callbacks that must finish before linkedChannels and active are destroyed.
    stop();
    for (auto *child : findChildren<QObject *>())
        QObject::disconnect(child, nullptr, this, nullptr);
}
void Workbench::closeEvent(QCloseEvent *e) {
    if (!checking && !restarting && store.verifyOnExit && !Operators::confirmExit(store, this)) {
        e->ignore();
        return;
    }
    if (auto *ports = findChild<SerialBridge *>())
        ports->closePorts();
    stop();
    if (!checking) {
        QSettings().setValue("desktop/geometry", saveGeometry());
        store.log("系统", "关闭指挥系统");
    }
    QMainWindow::closeEvent(e);
}

bool Workbench::check(const QString &dir) {
    if (!QDir().mkpath(dir) || !console::brand(1024).save(QDir(dir).filePath("brand.png")))
        return false;
    show();
    setPage(0);
    QApplication::processEvents();
    if (!grab().save(QDir(dir).filePath("home.png")))
        return false;
    QTimer::singleShot(30, this, [dir] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
            dialog->grab().save(QDir(dir).filePath("access.png"));
            dialog->reject();
        }
    });
    findChild<QPushButton *>("quickAccess")->click();
    if (!QFileInfo::exists(QDir(dir).filePath("access.png")))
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
    {
        QSignalBlocker suppressExpectedError(&store);
        if (store.importProfiles({other.toJson(), p.toJson()}) || store.profiles().size() != 1)
            return false;
    }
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
    for (int i = 0; i < pages.size(); ++i) {
        setPage(i);
        QApplication::processEvents();
        if (i == 2) {
            auto *demo = tofu->findChild<QAction *>("tofuDemo");
            if (!demo)
                return false;
            demo->trigger();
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
        if (page != i || !grab().save(QDir(dir).filePath(keys[i] + ".png")))
            return false;
    }
    setPage(9);
    QApplication::processEvents();
    if (!grab().save(QDir(dir).filePath("review.png")))
        return false;
    events->showAlarm();
    close();
    qInfo() << "PASS 15 pages, SQLite rollback, classification, alarm, map, CSV escaping";
    return true;
}
