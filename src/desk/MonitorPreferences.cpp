#include "desk/Language.h"
#include "Workbench.h"
#include "DeskPolicy.h"
#include "ConsoleStyle.h"
#include "video/VideoPage.h"
#include "device/DevicePage.h"
#include <QtWidgets>

namespace {
class FullscreenPointer final : public QObject {
    QMainWindow *window;
    QComboBox *seconds;
    QTimer timer;
    bool hidden = false;
    void restore() {
        if (hidden) {
            if (QApplication::overrideCursor() && QApplication::overrideCursor()->shape() == Qt::BlankCursor)
                QApplication::restoreOverrideCursor();
            hidden = false;
        }
    }
    void reset() {
        restore();
        timer.stop();
        if (seconds->currentData().toInt() > 0)
            timer.start(seconds->currentData().toInt() * 1000);
    }
    bool eventFilter(QObject *source, QEvent *e) override {
        switch (e->type()) {
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        case QEvent::Wheel:
        case QEvent::TouchBegin:
        case QEvent::KeyPress:
        case QEvent::WindowStateChange:
        case QEvent::WindowDeactivate:
        case QEvent::WindowActivate:
        case QEvent::Enter:
            reset();
            break;
        default:
            break;
        }
        return QObject::eventFilter(source, e);
    }

  public:
    FullscreenPointer(QMainWindow *host, QComboBox *timeout)
        : QObject(timeout), window(host), seconds(timeout) {
        timer.setSingleShot(true);
        connect(seconds, &QComboBox::currentIndexChanged, this, [this] { reset(); });
        connect(&timer, &QTimer::timeout, this, [this] {
            if (window->isActiveWindow() && window->isFullScreen() && !QApplication::activeModalWidget() &&
                !QApplication::activePopupWidget() && !QApplication::overrideCursor() &&
                QApplication::mouseButtons() == Qt::NoButton) {
                QApplication::setOverrideCursor(Qt::BlankCursor);
                hidden = true;
            }
        });
        qApp->installEventFilter(this);
        reset();
    }
    ~FullscreenPointer() override { restore(); }
};
} // namespace

void Workbench::signalAlarm(bool fromOnvif) {
    // A normal alarm that overlaps a subscription keeps the current sequence
    // playing, even if the camera reports recovery or the operator leaves.
    if (!fromOnvif)
        eventAlarmPlaying = false;
    if (alarmRepeat->isActive())
        return;
    alarmSoundsLeft = qBound(0, QSettings().value("desktop/alarmRepeats", 0).toInt(), 100);
    if (!alarmSoundsLeft)
        return;
    eventAlarmPlaying = fromOnvif;
    alarmClip.load(desk::AlarmClip::path());
    alarmRepeat->start(1);
}

void Workbench::monitorPreferences(QFormLayout *form) {
    QSettings settings;
    auto *navigation = new QComboBox;
    navigation->setObjectName("desktop/navStyle");
    navigation->addItems({"左侧＋左侧", "左侧＋上侧", "上侧＋左侧", "上侧＋上侧"});
    navigation->setToolTip("依次选择主导航和设置导航的位置");
    navigation->setCurrentIndex(qBound(0, settings.value("desktop/navStyle", 2).toInt(), 3));
    form->addRow("导航样式", navigation);
    connect(navigation, &QComboBox::currentIndexChanged, this,
            [](int i) { QSettings().setValue("desktop/navStyle", i); });
    auto *theme = new QComboBox;
    theme->setObjectName("desktop/style");
    theme->addItems(console::themeNames());
    theme->setCurrentIndex(console::themeIndex());
    form->addRow("界面皮肤", theme);
    connect(theme, &QComboBox::currentIndexChanged, this, [](int i) {
        if (i < 0)
            return;
        QSettings().setValue("desktop/themeIndex", i);
        console::theme();
    });
    auto levels = [&](const QString &key, const QString &title, QList<int> options, int initial, int max,
                      bool sound = false) {
        auto *box = new QComboBox;
        box->setObjectName(key);
        auto n = settings.value(key, initial).toInt();
        if (!options.contains(n)) {
            if (n >= 0 && n <= max)
                options.append(n); // Retain a previously saved custom value.
            else
                n = initial;
        }
        for (int v : options) {
            const auto text = v == 10000                         ? tr("禁用")
                              : v == -1                          ? tr("全部显示")
                              : sound && v == 1 && ui::english() ? QString("1 play")
                              : sound                            ? ui::text("%1 次").arg(v)
                              : key != "desktop/alarmDisplay" && (v == 60 || v == 120)
                                  ? ui::text("%1 分钟").arg(v / 60)
                                  : ui::text("%1 秒").arg(v);
            box->addItem(text, v);
        }
        box->setCurrentIndex(box->findData(n));
        form->addRow(title, box);
        connect(box, &QComboBox::currentIndexChanged, this,
                [box, key] { QSettings().setValue(key, box->currentData()); });
        return box;
    };
    auto *repeats = levels("desktop/alarmRepeats", "警情提示音", {0, 1, 3, 5, 10, 20, 50, 100}, 0, 100, true);
    repeats->setToolTip("按警情音文件时长重复播放，缺少可用文件时使用系统提示音。播放期间的新警情不叠加。");
    alarmRepeat = new QTimer(this);
    alarmRepeat->setObjectName("alarmRepeatTimer");
    alarmRepeat->setSingleShot(true);
    alarmRepeat->setTimerType(Qt::PreciseTimer);
    connect(alarmRepeat, &QTimer::timeout, this, [this] {
        if (alarmSoundsLeft <= 0) {
            eventAlarmPlaying = false;
            alarmClip.stop();
            return;
        }
        const bool sound = checking ? alarmClip.duration() > 0 : alarmClip.play();
        if (!checking && !sound)
            QApplication::beep();
        --alarmSoundsLeft;
        alarmRepeat->start((sound ? alarmClip.duration() : 1000) + (alarmSoundsLeft ? 0 : 200));
    });
    connect(repeats, &QComboBox::currentIndexChanged, this, [this] {
        alarmRepeat->stop();
        alarmClip.stop();
        alarmSoundsLeft = 0;
        eventAlarmPlaying = false;
    });
    auto *logo = findChild<QLabel *>("headerLogo");
    auto *pick = new QPushButton("选择标志…");
    auto *reset = new QPushButton("恢复默认");
    pick->setObjectName("logoPick");
    reset->setObjectName("logoReset");
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(pick);
    buttons->addWidget(reset);
    form->addRow("系统标志", buttons);
    auto applyLogo = [logo, reset](const QByteArray &data) {
        auto image = QPixmap();
        if (data.size() <= 262144 && !data.isEmpty())
            image.loadFromData(data, "PNG");
        reset->setEnabled(!image.isNull());
        logo->setPixmap(image.isNull() ? console::brand(logo->height())
                                       : image.scaled(logo->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    };
    applyLogo(settings.value("desktop/logo").toByteArray());
    connect(pick, &QPushButton::clicked, this, [this, applyLogo] {
        const auto path =
            QFileDialog::getOpenFileName(this, "选择系统标志", {}, "本机图片 (*.png *.jpg *.jpeg *.bmp)");
        if (path.isEmpty())
            return;
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const auto size = reader.size();
        QImage pixels;
        if (size.isValid() && size.width() > 0 && size.height() > 0 &&
            qint64(size.width()) * size.height() <= 32000000)
            pixels = reader.read();
        QByteArray data;
        QBuffer buffer(&data);
        if (pixels.isNull() || !buffer.open(QIODevice::WriteOnly) ||
            !pixels.scaled(144, 144, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&buffer, "PNG")) {
            console::information(this, "系统标志", "请选择不超过 3200 万像素的有效本机图片。");
            return;
        }
        QSettings().setValue("desktop/logo", data);
        applyLogo(data);
    });
    connect(reset, &QPushButton::clicked, this, [applyLogo] {
        QSettings().remove("desktop/logo");
        applyLogo({});
    });
    auto *hide = desk::idleChoices("desktop/hidePointer", 3600);
    form->addRow("全屏空闲隐藏鼠标", hide);
    new FullscreenPointer(this, hide);
    auto *proportional = new QCheckBox("比例调速");
    proportional->setObjectName("ck_lppSp");
    proportional->setToolTip("与设备页的“按变倍降低速度”同步。仅扩展 Pelco-D 生效，变倍值过期时阻止运动。");
    proportional->setChecked(device->proportionalSpeed());
    form->addRow("云台控制", proportional);
    connect(proportional, &QCheckBox::toggled, device, &DevicePage::setProportionalSpeed);
    connect(device, &DevicePage::proportionalSpeedChanged, proportional, &QCheckBox::setChecked);
    auto *tip = levels("desktop/tipSeconds", "弹框时间", {0, 3, 5, 10, 20, 30, 60, 120, 10000}, 3, 120);
    tip->setToolTip("0 秒等待手动关闭。禁用只影响普通提示，操作确认和安全警告仍需处理。");
    const auto updateTip = [this, tip] {
        const int seconds = tip->currentData().toInt();
        tipMs = seconds == 10000 ? -1 : seconds * 1000;
        console::dismissTips(this);
        statusBar()->clearMessage();
    };
    connect(tip, &QComboBox::currentIndexChanged, this, updateTip);
    updateTip();
    auto *gap = levels("desktop/alarmDisplay", "警情显示间隔", {0, 1, 5, 10, 30, 60, 300, -1}, 0, 3600);
    gap->setToolTip("0 秒只显示当前通道的设备警情。正数限制左侧列表更新频率。告警入库、抓图和录像不受影响。");
    alarmGap = gap->currentData().toInt();
    connect(gap, &QComboBox::currentIndexChanged, this, [this, gap] {
        alarmGap = gap->currentData().toInt();
        lastAlarm.invalidate();
    });
    auto choice = [&](const QString &key, const QString &title, QStringList items) {
        auto *list = new QComboBox;
        list->addItems(items);
        list->setCurrentIndex(qBound(0, settings.value(key, 0).toInt(), list->count() - 1));
        list->setObjectName(key);
        form->addRow(title, list);
        connect(list, &QComboBox::currentIndexChanged, this, [key](int i) { QSettings().setValue(key, i); });
    };
    choice("desktop/openPolicy", "双击接入位置",
           {"当前或空闲通道", "首个空闲通道", "当前通道（替换前确认）"});
    // The original hides both this row and its label. Only the settings reader,
    // writer and combo access OpenNvrPolicy. It is not a playback command.
    auto *groupOptions = new QToolButton;
    groupOptions->setObjectName("nvrPolicyToggle");
    groupOptions->setText("原版分组设置");
    groupOptions->setCheckable(true);
    groupOptions->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    groupOptions->setArrowType(Qt::RightArrow);
    form->addRow(groupOptions);
    auto *groupPanel = new QWidget;
    auto *groupForm = new QFormLayout(groupPanel);
    groupForm->setContentsMargins(0, 0, 0, 0);
    auto *groupPolicy = new QComboBox;
    groupPolicy->setObjectName("cboxOpenNvrPolicy");
    groupPolicy->addItem("最后空白通道", 0);
    groupPolicy->addItem("从头清空通道", 1);
    const QString policyKey = "VideoConfig4/OpenNvrPolicy";
    bool validIndex = false;
    const int savedIndex = settings.value(policyKey, 1).toInt(&validIndex);
    groupPolicy->setCurrentIndex(validIndex && savedIndex == 0 ? 0 : 1);
    groupForm->addRow("分组双击", groupPolicy);
    auto *groupHelp = new QLabel("原版隐藏项。只保存本机设置，不会打开或清空通道。");
    groupHelp->setWordWrap(true);
    groupForm->addRow(groupHelp);
    form->addRow(groupPanel);
    groupPanel->hide();
    connect(groupOptions, &QToolButton::toggled, groupPanel, [groupOptions, groupPanel](bool shown) {
        groupOptions->setArrowType(shown ? Qt::DownArrow : Qt::RightArrow);
        groupPanel->setVisible(shown);
    });
    connect(groupPolicy, &QComboBox::currentIndexChanged, this, [policyKey](int index) {
        if (index == 0 || index == 1)
            QSettings().setValue(policyKey, index);
    });
    choice("desktop/stream", "双击默认码流", {"按设备档案", "主码流", "子码流"});
    choice("desktop/language", "语言（重启生效）", {"简体中文", "English"});
    choice("desktop/tablePolicy", "档案编辑方式", {"保留当前操作", "单选按下编辑", "多选双击编辑"});
    choice("desktop/imageAlarmStyle", "告警图片协议", {"私有协议 · 视频抓图", "JSON 协议 · 设备上传"});
    auto *alarmHelp = new QLabel("设备上传需连接数据口并启用告警抓图或告警短录。切回私有协议将停止本机联动，"
                                 "设备停传请在 48M 菜单确认。");
    alarmHelp->setWordWrap(true);
    alarmHelp->setMaximumWidth(400);
    alarmHelp->setMinimumHeight(54);
    form->addRow(alarmHelp);
    auto *show = new QCheckBox("显示监控工具栏");
    show->setObjectName("desktop/showTools");
    show->setChecked(settings.value("desktop/showTools", true).toBool());
    auto *strip = video->findChild<QWidget *>("videoStrip");
    strip->setVisible(show->isChecked());
    connect(show, &QCheckBox::toggled, strip, [strip](bool visible) {
        QSettings().setValue("desktop/showTools", visible);
        strip->setVisible(visible);
    });
    form->addRow(show);
}
