#include "simulation/Isolation.h"
#include "lab/FrameLab.h"
#include "MonitorKeys.h"
#include "desk/Language.h"
#include "ConsoleStyle.h"
#include "Workbench.h"
#include "Fleet.h"
#include "SerialBridge.h"
#include "DeskPolicy.h"
#include "ClientDefaults.h"
#include "CaptureInput.h"
#include "ai/LocalAIPage.h"
#include "video/VideoPage.h"
#include "video/MediaReview.h"
#include "Operators.h"
#include "ScanPreference.h"
#include "Journal.h"
#include "TargetDashboard.h"
#include <QKeySequenceEdit>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
namespace {
#ifdef Q_OS_WIN
// The handoff QUIAbout window uses a movable title strip and one close key.
// Show only information belonging to this build, without external links.
class AboutWindow final : public QDialog {
  public:
    explicit AboutWindow(QWidget *owner) : QDialog(owner, Qt::Dialog | Qt::FramelessWindowHint) {
        const bool en = ui::english();
        setObjectName("QUIAbout");
        setWindowTitle(en ? "About TOFU6" : "关于 TOFU6");
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_QuitOnClose, false);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(10, 0, 4, 14);
        auto *bar = new QHBoxLayout;
        bar->addWidget(new QLabel(windowTitle()), 1);
        auto *closeButton = new QToolButton;
        closeButton->setObjectName("btnMenu_Close");
        closeButton->setText(QString(QChar(0x00d7)));
        closeButton->setAccessibleName(ui::text("关闭"));
        closeButton->setToolTip(closeButton->accessibleName());
        closeButton->setFixedSize(32, 32);
        closeButton->setStyleSheet("QToolButton{font-size:20px;padding:0;border:0;background:transparent}"
                                   "QToolButton:hover{background:#be3941;color:white}");
        connect(closeButton, &QToolButton::clicked, this, &QDialog::reject);
        bar->addWidget(closeButton);
        layout->addLayout(bar);
        auto *body = new QHBoxLayout;
        body->setContentsMargins(20, 0, 30, 0);
        body->setSpacing(28);
        auto *logo = new QLabel;
        logo->setPixmap(console::brand(88));
        body->addWidget(logo);
        auto *info = new QVBoxLayout;
        info->addStretch();
        auto *name = new QLabel("TOFU6");
        name->setStyleSheet("font-size:26px;font-weight:bold");
        info->addWidget(name);
        auto *version = new QLabel(QString("%1   ·   Windows %2   ·   Qt %3")
                                       .arg(WORKBENCH_VERSION, QSysInfo::buildCpuArchitecture(), qVersion()));
        version->setObjectName("aboutVersion");
        version->setTextInteractionFlags(Qt::TextSelectableByMouse);
        info->addWidget(version);
        info->addSpacing(10);
        auto *description = new QLabel(en ? "Video monitoring, device configuration and 48M camera management"
                                          : "视频监控、设备配置与 48M 相机管理");
        description->setWordWrap(true);
        info->addWidget(description);
        info->addStretch();
        body->addLayout(info, 1);
        layout->addLayout(body, 1);
        setFixedSize(QSize(720, 300).boundedTo(owner->screen()->availableGeometry().size()));
    }

  protected:
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && event->position().y() < 32 && windowHandle() &&
            windowHandle()->startSystemMove())
            return;
        QDialog::mousePressEvent(event);
    }
};
#endif

class MonitorKeyEdit final : public QKeySequenceEdit {
  public:
    using QKeySequenceEdit::QKeySequenceEdit;

  protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (event->modifiers() == Qt::NoModifier &&
            (event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete)) {
            clear();
            event->accept();
            return;
        }
        QKeySequenceEdit::keyPressEvent(event);
    }
};

class ListCapacity final : public QObject {
    std::function<void()> update;

  public:
    ListCapacity(QTableWidget *table, QComboBox *owner, std::function<void()> callback)
        : QObject(owner), update(std::move(callback)) {
        table->installEventFilter(this);
    }
    bool eventFilter(QObject *, QEvent *ev) override {
        if (ev->type() == QEvent::Resize || ev->type() == QEvent::Show)
            update();
        return false;
    }
};

class FollowEnabled final : public QObject {
  public:
    FollowEnabled(QWidget *source, QWidget *mirror) : QObject(mirror), mirror(mirror) {
        mirror->setEnabled(source->isEnabled());
        source->installEventFilter(this);
    }

  private:
    bool eventFilter(QObject *source, QEvent *event) override {
        if (event->type() == QEvent::EnabledChange)
            mirror->setEnabled(static_cast<QWidget *>(source)->isEnabled());
        return false;
    }
    QWidget *mirror;
};
QPushButton *cmd(QString caption, QString key) {
    auto *button = new QPushButton(caption);
    button->setObjectName(key);
    return button;
}
QHBoxLayout *bar(std::initializer_list<QWidget *> children) {
    auto *layout = new QHBoxLayout;
    for (auto *w : children)
        layout->addWidget(w);
    return layout;
}
QStringList serialList() {
    QStringList result;
#ifdef Q_OS_WIN
    wchar_t buffer[1024];
    for (int i = 1; i <= 256; ++i) {
        auto p = QString("COM%1").arg(i);
        if (QueryDosDeviceW(reinterpret_cast<LPCWSTR>(p.utf16()), buffer, 1024))
            result << p;
    }
#else
    QDir directory("/dev");
    for (const auto &name : directory.entryList({"cu.*", "ttyUSB*", "ttyACM*", "ttyS*", "ttyAMA*", "rfcomm*"},
                                                QDir::System | QDir::Files, QDir::Name))
        result << directory.absoluteFilePath(name);
#endif
    return result;
}
} // namespace
void Workbench::editShortcuts() {
    QDialog dialog(this);
    dialog.setWindowTitle("快捷键设置");
    dialog.setObjectName("shortcutEditor");
    dialog.setMinimumWidth(570);
    auto *v = new QVBoxLayout(&dialog);
    auto *pages = new QTabWidget;
    pages->setObjectName("shortcutPages");
    auto *monitorPage = new QWidget;
    auto *navigationPage = new QWidget;
    pages->addTab(monitorPage, ui::text("监控快捷键"));
    pages->addTab(navigationPage, ui::text("页面导航"));
    v->addWidget(pages);
    auto *form = new QFormLayout(navigationPage);
    QList<QKeySequenceEdit *> edits;
    QStringList names{"视频监控",   "设备参数", "48M 管理", "摄像机管理", "ONVIF",
                      "目标与告警", "电子地图", "日志查询", "本地识别",   "视频回放"};
    for (int i = 0; i < navigation.size(); ++i) {
        auto *e = new QKeySequenceEdit(navigation[i]->key());
        e->setObjectName("pageShortcut" + QString::number(i));
        form->addRow(names[i], e);
        edits << e;
    }
    form->addRow(new QLabel("使用带修饰键的组合，或 F1 至 F12。留空取消该快捷键。"));
    auto *grid = new QGridLayout(monitorPage);
    const auto &bindings = MonitorKeys::bindings();
    const int count = navigation.size();
    const int rows = (bindings.size() + 1) / 2;
    for (int i = 0; i < bindings.size(); ++i) {
        const auto &binding = bindings.at(i);
        auto *edit = new MonitorKeyEdit(monitorKeys->key(i));
        edit->setObjectName("monitorKey_" + binding.id);
        edit->setMaximumWidth(110);
        const int column = i < rows ? 0 : 2;
        grid->addWidget(new QLabel(ui::text(binding.label)), i % rows, column);
        grid->addWidget(edit, i % rows, column + 1);
        edits << edit;
    }
    auto *arm = new QCheckBox(ui::text("本次运行允许按住方向、变倍和聚焦键控制设备"));
    arm->setObjectName("monitorKeysArmed");
    arm->setChecked(monitorKeys->armed);
    grid->addWidget(arm, rows, 0, 1, 4);
    auto *help = new QLabel(
        ui::text("监控页使用单个字母或 F1 至 "
                 "F12，按退格键清空。仅可操作当前可见且可用的控件。松开按键或切换窗口即停止运动。"));
    help->setWordWrap(true);
    help->setMinimumHeight(help->fontMetrics().lineSpacing() * 3 + 4);
    grid->addWidget(help, rows + 1, 0, 1, 4);
    auto *note = new QLabel;
    note->setObjectName("shortcutWarning");
    note->setWordWrap(true);
    v->addWidget(note);
    auto *save = cmd("保存", "keysSave"), *reset = cmd("恢复默认", "keysDefault"),
         *cancel = cmd("取消", "keysCancel");
    v->addLayout(bar({save, reset, cancel}));
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(reset, &QPushButton::clicked, &dialog, [&] {
        for (int i = 0; i < count; ++i)
            edits[i]->setKeySequence(QKeySequence(QString("Ctrl+%1").arg((i + 1) % 10)));
        for (int i = 0; i < bindings.size(); ++i)
            edits[count + i]->setKeySequence(QKeySequence(bindings.at(i).key));
        arm->setChecked(false);
        note->clear();
    });
    connect(save, &QPushButton::clicked, &dialog, [&] {
        QSet<QString> used;
        for (int i = 0; i < edits.size(); ++i) {
            const bool monitorKey = i >= count;
            auto *edit = edits.at(i);
            const auto seq = edit->keySequence();
            if (seq.isEmpty())
                continue;
            auto text = seq.toString(QKeySequence::PortableText);
            auto combo = seq[0];
            if (seq.count() != 1 || used.contains(text) || combo.key() == Qt::Key_Escape ||
                (monitorKey && !MonitorKeys::valid(seq)) ||
                (!monitorKey && combo.keyboardModifiers() == Qt::NoModifier &&
                 (combo.key() < Qt::Key_F1 || combo.key() > Qt::Key_F12)) ||
                seq.matches(QKeySequence::Quit) == QKeySequence::ExactMatch || seq == QKeySequence::Copy ||
                seq == QKeySequence::Paste || seq == QKeySequence::Cut) {
                pages->setCurrentWidget(monitorKey ? monitorPage : navigationPage);
                edit->setFocus();
                note->setText(ui::text("快捷键重复、被系统占用或格式无效。"));
                return;
            }
            used.insert(text);
        }
        for (int i = 0; i < count; ++i) {
            auto seq = edits[i]->keySequence();
            navigation[i]->setKey(seq);
            QSettings().setValue("desktop/key" + QString::number(i),
                                 seq.toString(QKeySequence::PortableText));
        }
        for (int i = 0; i < bindings.size(); ++i)
            QSettings().setValue("desktop/monitorKey/" + bindings.at(i).id,
                                 edits.at(count + i)->keySequence().toString(QKeySequence::PortableText));
        monitorKeys->armed = arm->isChecked();
        monitorKeys->reload(navigation);
        store.log("系统", "更新监控和页面快捷键");
        dialog.accept();
    });
    dialog.exec();
}
QWidget *Workbench::buildSerial() {
    auto *w = new QWidget;
    w->setObjectName("serialSettings");
    auto *v = new QVBoxLayout(w);
    auto *box = new QGroupBox("串口配置");
    auto *grid = new QGridLayout(box);
    v->addWidget(box);
    QList<QComboBox *> ports, rates;
    QSettings cfg;
    for (int i = 0; i < 4; ++i) {
        auto suffix = QString(QChar('A' + i));
        auto *port = new QComboBox, *baud = new QComboBox;
        ports << port;
        rates << baud;
        port->setEditable(true);
        port->setObjectName("serialPort" + suffix);
        baud->setObjectName("serialRate" + suffix);
        baud->addItems({"1200", "2400", "4800", "9600", "19200", "38400", "57600", "115200", "230400",
                        "460800", "921600"});
        port->setEditText(cfg.value("serial/port" + suffix).toString());
        baud->setCurrentText(cfg.value("serial/rate" + suffix, i == 2 ? "115200" : "9600").toString());
        grid->addWidget(new QLabel(ui::text("通信串口 %1").arg(suffix)), i, 0);
        grid->addWidget(port, i, 1);
        grid->addWidget(new QLabel(ui::text("波特率 %1").arg(suffix)), i, 2);
        grid->addWidget(baud, i, 3);
    }
    grid->setColumnStretch(1, 3);
    grid->setColumnStretch(3, 1);
    auto *scan = cmd("刷新本机串口", "serialRefresh"), *save = cmd("保存配置", "serialSave"),
         *undo = cmd("撤销", "serialUndo");
    v->addLayout(bar({scan, save, undo}));
    auto *hint = new QLabel;
    hint->setWordWrap(true);
    v->addWidget(hint);
    auto *info = new QLabel(
        "保存配置后仍需手动打开端口。A、B 接收，C 解析外设帧，D 为转发输出。切换页面时端口保持打开。");
    info->setWordWrap(true);
    v->addWidget(info);
    v->addWidget(new SerialBridge(ports, rates, store, w), 1);
    auto refresh = [=] {
        auto list = serialList();
        int absent = 0;
        for (auto *e : ports) {
            if (!e->isEnabled())
                continue;
            auto selected = SerialBridge::portName(e->currentText());
            e->clear();
            e->addItem("");
            e->addItems(list);
            e->setEditText(selected);
            if (!selected.isEmpty() && !list.contains(selected))
                ++absent;
        }
        hint->setText(ui::text("识别到 %1 个串口，配置中有 %2 个当前不可见。").arg(list.size()).arg(absent));
    };
    connect(scan, &QPushButton::clicked, w, refresh);
    connect(undo, &QPushButton::clicked, w, [=] {
        for (int i = 0; i < 4; ++i) {
            if (!ports[i]->isEnabled())
                continue;
            auto key = QString(QChar('A' + i));
            ports[i]->setEditText(QSettings().value("serial/port" + key).toString());
            rates[i]->setCurrentText(
                QSettings().value("serial/rate" + key, i == 2 ? "115200" : "9600").toString());
        }
        refresh();
    });
    connect(save, &QPushButton::clicked, w, [=] {
        QSet<QString> used;
        for (auto *p : ports) {
            const auto path = SerialBridge::portName(p->currentText());
            if (path.isEmpty())
                continue;
#ifdef Q_OS_WIN
            static const QRegularExpression valid(R"(^COM[1-9][0-9]{0,3}\z)");
#else
            static const QRegularExpression valid(R"(^(COM[1-9][0-9]{0,3}|/dev/(?:[\w.+-]+|pts/[0-9]+))$)");
#endif
            if (used.contains(path) || !valid.match(path).hasMatch()) {
                hint->setText("请检查端口格式，四路不能重复。");
                p->setFocus();
                return;
            }
            used.insert(path);
        }
        QSettings settings;
        for (int i = 0; i < 4; ++i) {
            auto key = QString(QChar('A' + i));
            settings.setValue("serial/port" + key, SerialBridge::portName(ports[i]->currentText()));
            settings.setValue("serial/rate" + key, rates[i]->currentText());
        }
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            hint->setText("配置写入失败");
            return;
        }
        store.log("系统", "保存串口配置");
        refresh();
        hint->setText("已保存。" + hint->text());
    });
    refresh();
    return w;
}
QWidget *Workbench::buildPreferences() {
    auto *w = new QWidget;
    w->setObjectName("basicSettings");
    auto *root = new QHBoxLayout(w);
    auto *left = new QVBoxLayout, *right = new QVBoxLayout;
    root->addLayout(left, 1);
    root->addLayout(right, 1);
    auto panel = [](QVBoxLayout *target, QString label) {
        auto *box = new QGroupBox(label);
        auto *f = new QFormLayout(box);
        f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        f->setVerticalSpacing(4);
        f->setContentsMargins(7, 6, 7, 6);
        target->addWidget(box);
        return f;
    };
    root->setContentsMargins(7, 4, 7, 4);
    left->setSpacing(5);
    right->setSpacing(5);
    auto *common = panel(left, "常规设置");
    QSettings cfg;
    auto *caption =
        new QLineEdit(cfg.value("desktop/subtitle", "TOFU6 Video Management Platform").toString());
    caption->setMaxLength(48);
    caption->setObjectName("desktopSubtitle");
    common->addRow("副标题", caption);
    subtitle->setTextFormat(Qt::PlainText);
    auto label = [=] {
        subtitle->setText(subtitle->fontMetrics().elidedText(caption->text(), Qt::ElideRight, 260));
        subtitle->setToolTip(caption->text().toHtmlEscaped());
    };
    label();
    connect(caption, &QLineEdit::editingFinished, w, [=] {
        label();
        QSettings().setValue("desktop/subtitle", caption->text());
    });
    auto toggle = [w](QFormLayout *f, QString label, QString key, bool initial, auto action) {
        auto *box = new QCheckBox(label);
        box->setObjectName(key);
        box->setChecked(QSettings().value(key, initial).toBool());
        f->addRow(box);
        action(box->isChecked());
        connect(box, &QCheckBox::toggled, w, [key, action](bool on) {
            QSettings().setValue(key, on);
            action(on);
        });
        return box;
    };
    auto *clockFlag = toggle(common, "右上角时间和系统信息", "desktop/showClock", true,
                             [this](bool on) { extraClock->setVisible(on); });
    auto *fullFlag = toggle(common, "启动后全屏", "desktop/full", false, [](bool) {});
    auto merge = [=](QFormLayout *layout, QCheckBox *a, QCheckBox *b) {
        auto first = layout->takeRow(a), second = layout->takeRow(b);
        delete first.fieldItem;
        delete second.fieldItem;
        layout->addRow(bar({a, b}));
    };
    merge(common, clockFlag, fullFlag);
    if (!isolation::simulated())
        desk::loginPreference(common, checking, QFileInfo(store.accounts().databaseName()).absolutePath());
    auto *idle = desk::idleChoices("desktop/idle", 86400);
    idle->setObjectName("idleFull");
    common->addRow("监控空闲全屏", idle);
    new desk::IdleMonitor(this, idle, [this] {
        if (page == 0 && !immersive)
            setImmersive(true);
    });
    monitorPreferences(panel(right, "界面与接入"));
    auto listCapacity = [&](bool alarm) {
        auto *edit = new QComboBox;
        const QString key = alarm ? "desktop/alarms" : "desktop/messages";
        const int initial = alarm ? 10 : 0;
        const int saved = cfg.value(key, initial).toInt();
        edit->setObjectName(key);
        QList<int> values{0, 1, 3, 5, 10, 15, 20, 25, 30, 50};
        if (saved > 0 && saved <= 2000 && !values.contains(saved))
            values.append(saved);
        for (int n : values)
            edit->addItem(n ? ui::text("%1 行").arg(n) : tr("0 行（自动）"), n);
        edit->setCurrentIndex(edit->findData(values.contains(saved) ? saved : initial));
        auto *table = alarm ? alerts : messages;
        auto update = [this, alarm, edit, table] {
            int n = edit->currentData().toInt();
            if (!n) {
                if (!table->isVisible())
                    return;
                n = qMax(1, alarm ? (table->height() - 9) / 130
                                  : (table->height() - 29) /
                                        qMax(1, table->verticalHeader()->defaultSectionSize()));
            }
            (alarm ? alarmLimit : messageLimit) = n;
            if (table->rowCount() > n)
                table->setRowCount(n);
        };
        new ListCapacity(table, edit, update);
        connect(edit, &QComboBox::currentIndexChanged, w, [edit, key, update] {
            QSettings().setValue(key, edit->currentData());
            update();
        });
        update();
        return edit;
    };
    common->addRow("窗口信息", listCapacity(false));
    common->addRow("图文警情", listCapacity(true));
    common->addRow(desk::scanPreference(store, controls));
    auto *dashboard = toggle(common, "目标统计仪表盘（本机）", "desktop/dashboard",
                             desk::TargetDashboard::enabled(), [](bool) {});
    dashboard->setObjectName("ckEnableDashboard");
    dashboard->setToolTip("从视频回放进入目标统计，查看本机统计图表。关闭后仍可查询明细。");
    connect(dashboard, &QCheckBox::toggled, this, [this] {
        if (events && events->isVisible())
            events->refresh();
    });
    auto *keys = cmd("快捷键设置", "shortcutSettings"), *restart = cmd("软件重启", "appRestart");
    auto *db = cmd("数据库设置", "databaseSettings");
    restart->setEnabled(!isolation::simulated());
    db->setEnabled(store.permissions == 127 && !isolation::simulated());
    connect(db, &QPushButton::clicked, this, &Workbench::databaseSettings);
    common->addRow(bar({keys, db, restart}));
    auto *labButton = cmd(ui::english() ? "Frame extension lab" : "图像扩展调试", "openFrameLab");
    common->addRow(labButton);
    connect(labButton, &QPushButton::clicked, this, [this] {
        lab::FrameLab dialog(this);
        dialog.exec();
    });
    connect(keys, &QPushButton::clicked, this, &Workbench::editShortcuts);
    connect(restart, &QPushButton::clicked, w, [this] {
        if (QMessageBox::question(this, "软件重启",
                                  "结束当前连接和录像并重新打开指挥系统？请先保存正在编辑的内容。",
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes ||
            checking)
            return;
        stop();
        QSettings().sync();
        if (QProcess::startDetached(QCoreApplication::applicationFilePath(), QStringList{})) {
            restarting = true;
            close();
        } else
            QMessageBox::warning(this, "启动失败", "请手动重新打开程序。");
    });
    auto *photos = toggle(common, "图片回放", "desktop/showImages", true,
                          [this](bool on) { video->findChild<media::Review *>()->setImagesEnabled(on); });
    auto *nvr = toggle(common, "录像机回放", "desktop/showNvr", clientDefaults::showNvr,
                       [this](bool on) { video->findChild<QToolButton *>("playbackNvr")->setVisible(on); });
    merge(common, photos, nvr);
    auto *maps = toggle(common, "图片地图", "desktop/showImageMap", false,
                        [this](bool on) { atlas->enableImageView(on); });
    auto *users = toggle(common, "用户管理", "desktop/showUsers", true, [this](bool on) {
        sections[13]->setVisible(on);
        if (!on && lastOptions == 13)
            lastOptions = 10;
    });
    users->setEnabled(store.permissions == 127);
    merge(common, maps, users);
    auto *vid = panel(left, "视频参数");
    auto *split = video->findChild<QComboBox *>("videoSplit");
    auto *choice = new QComboBox;
    choice->setObjectName("basicSplit");
    choice->setModel(split->model());
    choice->setCurrentIndex(split->currentIndex());
    connect(choice, &QComboBox::currentIndexChanged, split, &QComboBox::setCurrentIndex);
    connect(split, &QComboBox::currentIndexChanged, choice, &QComboBox::setCurrentIndex);
    vid->addRow("监控分屏", choice);
    auto *hardware = video->findChild<QComboBox *>("videoHardware");
    auto *decoder = new QComboBox;
    decoder->setObjectName("desktop/videoHardware");
    decoder->setToolTip(hardware->toolTip());
    decoder->setModel(hardware->model());
    decoder->setCurrentIndex(hardware->currentIndex());
    connect(decoder, &QComboBox::currentIndexChanged, hardware, &QComboBox::setCurrentIndex);
    connect(hardware, &QComboBox::currentIndexChanged, decoder, &QComboBox::setCurrentIndex);
    vid->addRow("硬件加速", decoder);
    auto *grid = new QGridLayout;
    QList<QCheckBox *> layouts;
    for (int n : VideoPage::layoutsAvailable) {
        auto *box = new QCheckBox(QString("%1 分屏").arg(n));
        box->setObjectName("desktop/layout" + QString::number(n));
        box->setChecked(split->findData(n) >= 0);
        const int pos = layouts.size();
        grid->addWidget(box, pos / 5, pos % 5);
        layouts.append(box);
    }
    auto limitLayouts = [layouts, split] {
        for (auto *box : layouts)
            box->setEnabled(!box->isChecked() || split->count() > 1);
    };
    limitLayouts();
    for (auto *box : layouts) {
        const int n = VideoPage::layoutsAvailable[layouts.indexOf(box)];
        connect(box, &QCheckBox::toggled, w, [this, n, split, choice, limitLayouts](bool enabled) {
            QSignalBlocker block(choice);
            video->setLayoutEnabled(n, enabled);
            choice->setCurrentIndex(split->currentIndex());
            limitLayouts();
        });
    }
    vid->addRow("分屏按钮", grid);
    const auto mirrorCheck = [this](QString key, QString title) {
        auto *source = video->findChild<QCheckBox *>(key);
        auto *other = new QCheckBox(title);
        other->setObjectName("desktop/" + key);
        other->setChecked(source->isChecked());
        other->setToolTip(source->toolTip());
        new FollowEnabled(source, other);
        connect(other, &QCheckBox::clicked, source, [source, other](bool on) {
            if (source->isChecked() != on)
                source->click();
            other->setChecked(source->isChecked());
        });
        connect(source, &QCheckBox::toggled, other, &QCheckBox::setChecked);
        return other;
    };
    auto *autoSave = mirrorCheck("videoAutoRecord", "自动录像");
    auto *defaultAudio = mirrorCheck("videoAudioDefault", "新视频源接收音频");
    vid->addRow(bar({autoSave, defaultAudio}));
    auto *segment = video->findChild<QComboBox *>("videoSegment");
    auto *interval = new QComboBox;
    interval->setObjectName("desktop/videoSegment");
    interval->setModel(segment->model());
    interval->setCurrentIndex(segment->currentIndex());
    connect(interval, &QComboBox::currentIndexChanged, segment, &QComboBox::setCurrentIndex);
    connect(segment, &QComboBox::currentIndexChanged, interval, &QComboBox::setCurrentIndex);
    vid->addRow("存储周期", interval);
    auto *patrol = video->findChild<QSpinBox *>("videoPatrolSeconds");
    auto *patrolTime = new QSpinBox;
    patrolTime->setObjectName("desktop/videoPatrolSeconds");
    patrolTime->setRange(patrol->minimum(), patrol->maximum());
    patrolTime->setSuffix(" 秒");
    patrolTime->setValue(patrol->value());
    connect(patrolTime, &QSpinBox::valueChanged, patrol, &QSpinBox::setValue);
    connect(patrol, &QSpinBox::valueChanged, patrolTime, &QSpinBox::setValue);
    vid->addRow("轮巡间隔", patrolTime);
    for (const auto &key : QStringList{"videoAlarmPhoto", "videoAlarmMovie"}) {
        auto *target = video->findChild<QCheckBox *>(key);
        if (!target)
            continue;
        auto *b = toggle(vid, target->text(), "desktop/" + key, false,
                         [target](bool on) { target->setChecked(on); });
        connect(target, &QCheckBox::toggled, b, &QCheckBox::setChecked);
    }
    auto *grab = w->findChild<QCheckBox *>("desktop/videoAlarmPhoto"),
         *record = w->findChild<QCheckBox *>("desktop/videoAlarmMovie");
    if (grab && record)
        merge(vid, grab, record);
    auto *duration = video->findChild<QSpinBox *>("videoAlarmSeconds");
    if (duration) {
        auto *time = new QSpinBox;
        time->setObjectName("alarmDuration");
        time->setRange(5, 300);
        time->setSuffix(" 秒");
        vid->addRow("告警保存时间", time);
        time->setValue(cfg.value("desktop/alarmSeconds", clientDefaults::alarmSeconds).toInt());
        duration->setValue(time->value());
        connect(duration, &QSpinBox::valueChanged, time, &QSpinBox::setValue);
        connect(time, &QSpinBox::valueChanged, w, [duration](int value) {
            duration->setValue(value);
            QSettings().setValue("desktop/alarmSeconds", value);
        });
    }
    for (const auto &key : QStringList{"desktop/alarmPhotoGap", "desktop/alarmMovieGap"}) {
        auto *gap = new QSpinBox;
        const bool image = key.endsWith("PhotoGap");
        gap->setObjectName(key);
        gap->setRange(0, 3600);
        gap->setSpecialValueText(image ? ui::text("预览 200 毫秒 · 上传不限") : ui::text("不限制"));
        if (image)
            gap->setToolTip(
                ui::text("设为 0 时，视频预览抓图至少间隔 200 毫秒，设备上传的有效告警图逐张保存。"
                         "设为正数时，两种来源都按所选秒数保存。此设置不影响警情列表的显示间隔。"));
        gap->setSuffix(" 秒");
        gap->setValue(cfg.value(key, image ? clientDefaults::photoGap : 3).toInt());
        vid->addRow(image ? "告警抓图间隔" : "告警短录间隔", gap);
        connect(gap, &QSpinBox::valueChanged, w, [key](int n) { QSettings().setValue(key, n); });
    }
    auto syncRecording = [autoSave, interval, record, w] {
        bool manual = !autoSave->isChecked();
        interval->setEnabled(manual);
        if (record)
            record->setEnabled(manual);
        for (const auto &id : QStringList{"alarmDuration", "desktop/alarmMovieGap"})
            if (auto *spin = w->findChild<QSpinBox *>(id))
                spin->setEnabled(manual);
    };
    connect(autoSave, &QCheckBox::toggled, w, syncRecording);
    syncRecording();
    auto *paths = panel(left, "保存文件路径");
    QStringList folders{"正常图片", "正常视频", "告警图片", "告警视频"},
        ids{"photo", "video", "alarmPhoto", "alarmVideo"};
    for (int i = 0; i < 4; ++i) {
        auto key = "media/" + ids[i];
        auto *field = new QLineEdit(cfg.value(key).toString());
        field->setObjectName(key);
        field->setReadOnly(true);
        field->setPlaceholderText("使用视频默认目录");
        auto *pick = cmd("…", ids[i] + "Browse"), *clear = cmd("重置", ids[i] + "Reset");
        pick->setToolTip("选择" + folders[i] + "目录");
        paths->addRow(folders[i], bar({field, pick, clear}));
        connect(pick, &QPushButton::clicked, w, [=] {
            auto path =
                QFileDialog::getExistingDirectory(this, "选择" + folders[i] + "保存目录", field->text());
            if (path.isEmpty())
                return;
            QTemporaryFile probe(QDir(path).filePath(".tofu-check-XXXXXX"));
            if (!probe.open()) {
                QMessageBox::warning(this, "保存目录", "目录不可写。");
                return;
            }
            QSettings().setValue(key, path);
            field->setText(path);
            field->setToolTip(path.toHtmlEscaped());
        });
        connect(clear, &QPushButton::clicked, w, [=] {
            QSettings().remove(key);
            field->clear();
            field->setToolTip({});
        });
    }
    right->addWidget(
        new CaptureInput(store, [this](int ch) { return video->previewFrame(ch); }, checking, w));
    auto *retention = panel(right, "告警文件管理");
    if (!isolation::simulated())
        desk::retentionPreference(retention, store, checking);
    else
        retention->addRow(new QLabel("演练期间停用文件清理，默认抓图随临时库移除。"));
    auto *names = panel(right, "统计类型显示名称");
    auto *labels = new QGridLayout;
    const QStringList hints{"Person", "Car", "Ship", "UAV"};
    for (int i = 0; i < 4; ++i) {
        const auto key = QString("stats/label%1").arg(i + 161);
        auto *text = new QLineEdit(cfg.value(key).toString());
        text->setObjectName(key);
        text->setMaxLength(18);
        text->setPlaceholderText(hints.at(i));
        labels->addWidget(new QLabel(QString::number(i + 161)), i / 2, (i % 2) * 2);
        labels->addWidget(text, i / 2, (i % 2) * 2 + 1);
        connect(text, &QLineEdit::editingFinished, w,
                [text, key] { QSettings().setValue(key, text->text().trimmed()); });
    }
    names->addRow(labels);
    names->addRow(new QLabel("明细默认显示编号，仪表盘沿用原版名称。"));
    auto *map = panel(right, "地图配置");
    auto *core = new QComboBox;
    core->setObjectName("cboxMapCore");
    core->addItem("天地图", 4);
    core->addItem("谷歌地图", 6);
    core->addItem("ArcGis", 8);
    core->setCurrentIndex(core->findData(atlas->mapCore()));
    map->addRow("地图内核", core);
    connect(core, &QComboBox::currentIndexChanged, atlas,
            [this, core] { atlas->setMapCore(core->currentData().toInt()); });
    connect(atlas, &Atlas::mapCoreChanged, core, [core](int id) {
        const QSignalBlocker guard(core);
        core->setCurrentIndex(core->findData(id));
    });
    auto *lon = new QDoubleSpinBox, *lat = new QDoubleSpinBox;
    auto *zoom = new QComboBox;
    for (auto *f : {lon, lat}) {
        const double edge = f == lon ? 180 : 85.051128;
        f->setDecimals(6);
        f->setRange(-edge, edge);
        f->setButtonSymbols(QAbstractSpinBox::NoButtons);
    }
    lon->setObjectName("homeLongitude");
    lat->setObjectName("homeLatitude");
    zoom->setObjectName("cboxMapZoom");
    for (int level = 6; level <= 20; ++level)
        zoom->addItem(ui::text("缩放级别 %1").arg(level), level);
    zoom->setMaxVisibleItems(15);
    auto showLevel = [zoom](int level) {
        // A world overview may be below the original menu range. Preserve the actual view until edited.
        zoom->setProperty("capturedLevel", qBound(2, level, 20));
        zoom->setPlaceholderText(ui::text("缩放级别 %1").arg(qBound(2, level, 20)));
        zoom->setCurrentIndex(zoom->findData(level));
    };
    auto read = [=] {
        lon->setValue(atlas->findChild<QDoubleSpinBox *>("mapLongitude")->value());
        lat->setValue(atlas->findChild<QDoubleSpinBox *>("mapLatitude")->value());
        showLevel(atlas->findChild<QSpinBox *>("mapZoom")->value());
    };
    read();
    if (cfg.contains("map/homeZoom") && cfg.contains("map/homeLongitude") &&
        cfg.contains("map/homeLatitude")) {
        showLevel(cfg.value("map/homeZoom").toInt());
        lon->setValue(cfg.value("map/homeLongitude").toDouble());
        lat->setValue(cfg.value("map/homeLatitude").toDouble());
    }
    map->addRow("中心经度", lon);
    map->addRow("中心纬度", lat);
    map->addRow("地图级别", zoom);
    auto *here = cmd("读取当前地图", "homeRead"), *save = cmd("保存中心", "homeSave"),
         *reset = cmd("恢复默认", "homeReset");
    map->addRow(bar({here, save, reset}));
    auto *feedback = new QLabel;
    feedback->setWordWrap(true);
    if (!cfg.contains("map/homeZoom"))
        feedback->setText("未指定中心，按图源默认值打开。可读取当前地图后保存。");
    map->addRow(feedback);
    connect(here, &QPushButton::clicked, w, [=] {
        atlas->loadLocalOnce();
        read();
        feedback->setText("已读取。点保存中心后生效。");
    });
    connect(save, &QPushButton::clicked, w, [=] {
        const int level =
            zoom->currentIndex() < 0 ? zoom->property("capturedLevel").toInt() : zoom->currentData().toInt();
        atlas->setHome(lon->value(), lat->value(), level);
        feedback->setText("已保存地图中心和缩放级别。");
    });
    connect(reset, &QPushButton::clicked, w, [=] {
        atlas->resetHome();
        read();
        feedback->setText("已恢复地图默认中心。");
    });
    auto *ai = panel(right, "本地识别");
    auto *assigned = new QCheckBox("监控页优先使用通道模型");
    assigned->setObjectName("useChannelModel");
    assigned->setChecked(cfg.value("localModel/useChannel", true).toBool());
    ai->addRow(assigned);
    connect(assigned, &QCheckBox::toggled, w,
            [](bool on) { QSettings().setValue("localModel/useChannel", on); });
    for (int i : {1, 2}) {
        QString key = "localModel/channel" + QString::number(i);
        auto *path = new QLineEdit(cfg.value(key).toString());
        path->setReadOnly(true);
        path->setPlaceholderText("选择 .engine、.onnx 或 .pt");
        path->setObjectName(key);
        path->setToolTip(path->text().toHtmlEscaped());
        auto *pick = cmd("…", key + "Pick"), *use = cmd("打开", key + "Open"),
             *clear = cmd("清除", key + "Clear");
        ai->addRow(QString("通道 %1").arg(i), bar({path, pick, use, clear}));
        use->setEnabled(!path->text().isEmpty());
        connect(pick, &QPushButton::clicked, w, [=] {
            const auto file = QFileDialog::getOpenFileName(
                this, "选择本地模型", {},
                "模型文件 (*.engine *.onnx *.pt);;TensorRT (*.engine);;ONNX (*.onnx);;PyTorch (*.pt)");
            if (file.isEmpty())
                return;
            path->setText(file);
            path->setToolTip(file.toHtmlEscaped());
            if (file != QSettings().value(key).toString())
                QSettings().remove(key + "/profile");
            QSettings().setValue(key, file);
            use->setEnabled(true);
        });
        connect(clear, &QPushButton::clicked, w, [=] {
            QSettings().remove(key);
            path->clear();
            path->setToolTip({});
            use->setEnabled(false);
        });
        connect(use, &QPushButton::clicked, w, [=] {
            if (!QFileInfo(path->text()).isFile()) {
                console::information(this, "本地识别", "模型文件已移动或不可读。");
                return;
            }
            localAI->stop();
            localAI->prepareChannel(i);
            setPage(8);
        });
    }
    auto *tip = new QLabel(
        "首次使用通道模型时请确认参数并加载。未指定模型时使用三类模型。TensorRT 需要 NVIDIA CUDA。");
    tip->setWordWrap(true);
    ai->addRow(tip);
    auto *runtime = panel(right, "软件信息");
    runtime->addRow("当前版本", new QLabel(QString("TOFU6  %1    Qt %2").arg(WORKBENCH_VERSION, qVersion())));
    auto *location = cmd("打开本机数据目录", "openDatabaseFolder");
#ifdef Q_OS_WIN
    auto *about = cmd(ui::english() ? "About TOFU6" : "关于 TOFU6", "showAboutInfo");
    runtime->addRow(bar({about, location}));
    connect(about, &QPushButton::clicked, w, [this] {
        auto *info = findChild<QDialog *>("QUIAbout");
        if (!info) {
            info = new AboutWindow(this);
            connect(info, &QDialog::finished, info, [info] { info->setObjectName({}); });
        }
        info->show();
        info->raise();
        info->activateWindow();
    });
#else
    runtime->addRow(location);
#endif
    connect(location, &QPushButton::clicked, w, [this] {
        QDesktopServices::openUrl(
            QUrl::fromLocalFile(QFileInfo(store.accounts().databaseName()).absolutePath()));
    });
    left->addStretch();
    right->addStretch();
    return w;
}
