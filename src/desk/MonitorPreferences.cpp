#include "Workbench.h"
#include "ConsoleStyle.h"
#include "video/VideoPage.h"
#include <QtWidgets>

namespace {
class FullscreenPointer final : public QObject {
    QMainWindow *window;
    QSpinBox *seconds;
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
        if (seconds->value() > 0)
            timer.start(seconds->value() * 1000);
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
    FullscreenPointer(QMainWindow *host, QSpinBox *timeout)
        : QObject(timeout), window(host), seconds(timeout) {
        timer.setSingleShot(true);
        connect(seconds, &QSpinBox::valueChanged, this, [this] { reset(); });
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

void Workbench::signalAlarm() {
    if (alarmRepeat->isActive())
        return;
    alarmSoundsLeft = qBound(0, QSettings().value("desktop/alarmRepeats", 0).toInt(), 10);
    if (alarmSoundsLeft)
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
    theme->addItems({"视频黑", "深蓝", "石墨灰"});
    theme->setCurrentIndex(qBound(0, settings.value("desktop/style", 0).toInt(), 2));
    form->addRow("界面皮肤", theme);
    connect(theme, &QComboBox::currentIndexChanged, this, [](int i) {
        QSettings().setValue("desktop/style", i);
        console::theme();
    });
    auto *repeats = new QSpinBox;
    repeats->setRange(0, 10);
    repeats->setObjectName("desktop/alarmRepeats");
    repeats->setValue(settings.value("desktop/alarmRepeats", 0).toInt());
    repeats->setSpecialValueText("关闭");
    repeats->setSuffix(" 次");
    repeats->setToolTip("使用系统提示音，重复间隔 1 秒。播放期间的新警情不叠加。");
    form->addRow("警情提示音", repeats);
    alarmRepeat = new QTimer(this);
    alarmRepeat->setObjectName("alarmRepeatTimer");
    alarmRepeat->setSingleShot(true);
    connect(alarmRepeat, &QTimer::timeout, this, [this] {
        if (alarmSoundsLeft <= 0)
            return;
        if (!checking)
            QApplication::beep();
        --alarmSoundsLeft;
        alarmRepeat->start(alarmSoundsLeft ? 1000 : 200);
    });
    connect(repeats, &QSpinBox::valueChanged, this, [this](int n) {
        alarmRepeat->stop();
        alarmSoundsLeft = 0;
        QSettings().setValue("desktop/alarmRepeats", n);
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
        logo->setPixmap(image.isNull() ? console::brand(48)
                                       : image.scaled(48, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation));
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
            QMessageBox::information(this, "系统标志", "请选择不超过 3200 万像素的有效本机图片。");
            return;
        }
        QSettings().setValue("desktop/logo", data);
        applyLogo(data);
    });
    connect(reset, &QPushButton::clicked, this, [applyLogo] {
        QSettings().remove("desktop/logo");
        applyLogo({});
    });
    auto time = [&](const QString &key, const QString &name, int min, int max, int initial) {
        auto *field = new QSpinBox;
        field->setObjectName(key);
        field->setRange(min, max);
        field->setValue(settings.value(key, initial).toInt());
        field->setSuffix(" 秒");
        form->addRow(name, field);
        connect(field, &QSpinBox::valueChanged, this, [key](int n) { QSettings().setValue(key, n); });
        return field;
    };
    auto *hide = time("desktop/hidePointer", "全屏空闲隐藏鼠标", 0, 3600, 0);
    hide->setSpecialValueText("关闭");
    new FullscreenPointer(this, hide);
    auto *tip = time("desktop/tipSeconds", "状态提示时长", 1, 60, 5);
    tipMs = 1000 * tip->value();
    connect(tip, &QSpinBox::valueChanged, this, [this](int n) { tipMs = n * 1000; });
    auto *gap = time("desktop/alarmDisplay", "警情显示间隔", -1, 3600, -1);
    gap->setSpecialValueText("全部显示");
    gap->setToolTip("0 秒只显示当前通道的设备警情。正数限制左侧列表更新频率。告警入库、抓图和录像不受影响。");
    alarmGap = gap->value();
    connect(gap, &QSpinBox::valueChanged, this, [this](int n) {
        alarmGap = n;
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
