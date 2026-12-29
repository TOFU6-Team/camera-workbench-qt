#include "SoundButton.h"
#include "desk/Language.h"

#include <QCheckBox>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSlider>
#include <QVBoxLayout>

namespace media {
SoundButton::SoundButton(const QString &name, QWidget *parent) : QToolButton(parent), key(name + '/') {
    setObjectName(name + "Sound");
    setAccessibleName("音量和静音");
    setFixedSize(28, 30);
    setCursor(Qt::PointingHandCursor);
    popup = new QFrame(this, Qt::Popup);
    popup->setObjectName(name + "SoundPanel");
    popup->setFrameShape(QFrame::StyledPanel);
    auto *stack = new QVBoxLayout(popup);
    stack->setSpacing(7);
    value = new QLabel;
    value->setAlignment(Qt::AlignCenter);
    stack->addWidget(value);
    volume = new QSlider(Qt::Vertical);
    volume->setObjectName(name + "Volume");
    volume->setAccessibleName("音量");
    gain = qBound(0, QSettings().value(key + "soundValue", 100).toInt(), 100);
#ifdef Q_OS_WIN
    // WidgetSound uses the slider's default 0..99 range. Its saved startup
    // gain can still be 100 until the user actually moves the slider.
    volume->setRange(0, name == "video" ? 99 : 100);
#else
    volume->setRange(0, 100);
#endif
    volume->setValue(gain);
    volume->setFixedHeight(116);
    stack->addWidget(volume, 0, Qt::AlignHCenter);
    mute = new QPushButton;
    mute->setObjectName(name + "Mute");
    mute->setCheckable(true);
    mute->setChecked(QSettings().value(key + "soundMute", true).toBool());
    stack->addWidget(mute);
    if (name == "video") {
        channel = new QCheckBox("接收本路音频");
        channel->setToolTip("会重新接入当前视频。启用后如有音轨，录像也会保留声音。");
        channel->setObjectName("videoChannelAudio");
        stack->addWidget(channel);
        connect(channel, &QCheckBox::clicked, this, &SoundButton::channelToggled);
    }
    info = new QLabel;
    info->setObjectName(name + "AudioState");
    info->setFixedWidth(138);
    info->setWordWrap(true);
    info->setAlignment(Qt::AlignCenter);
    info->setMinimumHeight(38);
    stack->addWidget(info);
    updateLevel();
    connect(volume, &QSlider::valueChanged, this, [this](int v) {
        gain = v;
        QSettings().setValue(key + "soundValue", v);
        updateLevel();
    });
    connect(mute, &QPushButton::clicked, this, [this](bool checked) {
        QSettings().setValue(key + "soundMute", checked);
        updateLevel();
    });
    connect(this, &QToolButton::clicked, this, [this] {
        popup->adjustSize();
        const auto area = screen()->availableGeometry();
        const QPoint anchor = mapToGlobal(QPoint(width() / 2, 0));
        popup->move(qBound(area.left(), anchor.x() - popup->width() / 2,
                           qMax(area.left(), area.right() + 1 - popup->width())),
                    qMax(area.top(), anchor.y() - popup->height() - 3));
        popup->show();
        volume->setFocus();
    });
}
void SoundButton::setChannel(bool active, bool enabled, bool recording) {
    if (!channel)
        return;
    channel->setEnabled(active && !recording);
    channel->setChecked(enabled);
}
void SoundButton::setInfo(const QString &text) {
    const auto label = ui::text(text);
    if (info->text() != label)
        info->setText(label);
}
void SoundButton::dismiss() {
    popup->hide();
}
int SoundButton::level() const {
    return mute->isChecked() ? 0 : gain;
}
void SoundButton::updateLevel() {
    const bool silent = mute->isChecked();
    value->setText(ui::text("音量  %1%").arg(gain));
    mute->setText(ui::text(silent ? "取消静音" : "静音"));
    setToolTip(silent ? ui::text("音量和静音 · 已静音") : value->text());
    update();
    emit levelChanged(level());
}
void SoundButton::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    if (hasFocus() || underMouse())
        painter.fillRect(rect().adjusted(1, 1, -1, -1), QColor("#555e6c"));
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(width() / 2 - 10, height() / 2 - 10);
    painter.setPen(QPen(QColor("#eff3f7"), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPolygon(QPolygonF{{1, 7}, {5, 7}, {10, 3}, {10, 17}, {5, 13}, {1, 13}});
    if (level() == 0) {
        painter.drawLine(14, 8, 19, 13);
        painter.drawLine(14, 13, 19, 8);
    } else {
        painter.drawArc(QRectF(5, 5, 10, 10), -45 * 16, 90 * 16);
        if (level() > 50)
            painter.drawArc(QRectF(1, 1, 18, 18), -45 * 16, 90 * 16);
    }
}
} // namespace media
