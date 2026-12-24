#include "Panorama.h"
#include "DeviceWire.h"
#include "desk/ConsoleStyle.h"
#include "desk/Language.h"
#include <QtWidgets>
#include <QtEndian>
#include <cmath>

namespace {
constexpr auto scanStyle = "Scan/RunMode";
constexpr auto clickAction = "Scan/ClickFunction";
double wrap(double d) {
    return std::remainder(d, 360.);
}
double displayedPan(double degrees, bool reverse) {
    // DbData::getAddrPtzDir uses a 35999 endpoint for positive readings.
    int raw = qRound(degrees * 100);
    if (reverse)
        raw = raw > 0 ? 35999 - raw : -raw;
    return wrap(raw / 100.);
}
} // namespace

Panorama::Panorama(QWidget *parent, QLabel *thumb) : QDialog(parent), thumbnail(thumb) {
    setWindowTitle("全景扫描");
    setObjectName("cameraPanorama");
    resize(634, 520);
    auto *body = new QVBoxLayout(this);
    auto *params = new QGridLayout(options = new QWidget);
    params->setContentsMargins(0, 0, 0, 0);
    auto number = [&](const QString &text, const QString &name, int row, int col, double low, double high,
                      double def) {
        auto *s = new QDoubleSpinBox;
        s->setRange(low, high);
        s->setValue(def);
        s->setSingleStep(.1);
        s->setObjectName("scan" + name);
        params->addWidget(new QLabel(text), row, col);
        params->addWidget(s, row, col + 1);
        return s;
    };
    pitch = number("俯仰角 (°)", "Pitch", 0, 0, -179, 180, -.3);
    yaw = number("航向角起点 (°)", "Yaw", 0, 2, -179, 180, -.8);
    params->addWidget(new QLabel("扫描速度"), 1, 0);
    speed = new QSpinBox;
    speed->setObjectName("scanSpeed");
    speed->setRange(1, 63);
    speed->setValue(8);
    params->addWidget(speed, 1, 1);
    rate = number("云台速度 (°/s)", "Rate", 1, 2, .01, 60, .6);
    arc = number("扫描角度 (°)", "Arc", 2, 0, .5, 360, 360);
    params->addWidget(new QLabel("重叠区域 (%)"), 2, 2);
    overlap = new QSpinBox;
    overlap->setObjectName("scanOverlap");
    overlap->setRange(0, 99);
    overlap->setValue(50);
    params->addWidget(overlap, 2, 3);
    fov = number("水平视场角 (°)", "Fov", 3, 0, 0, 180, 0);
    fov->setSpecialValueText("请填写实测值");
    params->addWidget(new QLabel("扫描方式"), 3, 2);
    mode = new QComboBox;
    mode->setObjectName("scanMode");
    mode->addItems({"单次扫描", "循环扫描"});
    connect(mode, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index == 1)
            singleArc = arc->value();
        arc->setValue(index == 1 ? 360. : singleArc);
        arc->setEnabled(index != 1);
    });
    params->addWidget(mode, 3, 3);
    reverse = new QCheckBox("反向航向角");
    reverse->setObjectName("scanReversed");
    params->addWidget(reverse, 4, 0, 1, 2);
    current = new QPushButton("更新当前位置");
    current->setObjectName("scanCurrent");
    params->addWidget(current, 4, 2, 1, 2);
    clickMode = new QComboBox;
    clickMode->setObjectName("scanClickMode");
    clickMode->addItems({"查看局部图像", "转动云台到选中位置"});
    // Only an explicit choice is a preference. Restoring it does not start
    // a scan or make an image from another device eligible for positioning.
    connect(mode, &QComboBox::activated, this, [](int index) { QSettings().setValue(scanStyle, index); });
    connect(clickMode, &QComboBox::activated, this, [](int index) { QSettings().setValue(clickAction, index); });
    params->addWidget(new QLabel("单击拼接图"), 5, 0);
    params->addWidget(clickMode, 5, 1, 1, 3);
    body->addWidget(options);
    auto *tips = new QLabel("按实测角速度和当前倍率的水平视场角计算采样间隔。请保持画面、倍率和镜头方向一致。"
                            "单次按指定角度扫描。循环每圈 360°，请确认可以连续转动，并在完成后手动停止。");
    tips->setWordWrap(true);
    body->addWidget(tips);
    preview = new QLabel("等待扫描");
    preview->setAlignment(Qt::AlignCenter);
    preview->setObjectName("scanPreview");
    preview->setMinimumHeight(120);
    preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    preview->setStyleSheet("background:#20252c;");
    body->addWidget(preview, 1);
    preview->installEventFilter(this);
    preview->setToolTip("单次扫描完成后单击图像。角度取自生成拼接图时的起点、方向与视场角。");
    status = new QLabel;
    status->setWordWrap(true);
    status->setObjectName("scanStatus");
    body->addWidget(status);
    auto *buttons = new QHBoxLayout;
    auto action = [&](const QString &text, const QString &name) {
        auto *b = new QPushButton(text);
        b->setObjectName("scan" + name);
        b->setAutoDefault(false);
        buttons->addWidget(b);
        return b;
    };
    start = action("开始扫描", "Start");
    halt = action("停止扫描", "Stop");
    save = action("保存拼接图…", "Save");
    auto *close = action("关闭", "Close");
    body->addLayout(buttons);
    connect(current, &QPushButton::clicked, this, [this] {
        const double heading = displayedPan(pan, reverse->isChecked());
        if (!poseTime.isValid() || poseTime.elapsed() > 1500 || heading < -179 || tilt < -179)
            return status->setText("请等待有效的姿态上报。");
        yaw->setValue(heading);
        pitch->setValue(tilt);
        status->setText("已用当前姿态更新起点");
    });
    connect(start, &QPushButton::clicked, this, [this] {
        if (!ready || running())
            return;
        const double step = fov->value() * (1 - overlap->value() / 100.);
        if (fov->value() <= 0 || step / rate->value() < .5)
            return status->setText("请核实视场角、角速度和重叠区域。采样间隔须至少 500 毫秒。");
        if (!canBegin())
            return status->setText("需要同机视频和最近 1.5 秒内的姿态上报。");
        QString prompt = ui::text("%1，起点 %2° / %3°，向右 %4°，速度档 %5。\n请确认运动范围和现场停机条件。")
                             .arg(mode->currentText())
                             .arg(yaw->value())
                             .arg(pitch->value())
                             .arg(scope())
                             .arg(speed->value());
        if (mode->currentIndex() == 1)
            prompt += "\n" + ui::text("循环扫描会反复转动整周，直到手动停止或发生异常。");
        const QScopedValueRollback<QVariantList> pending(confirming, scanSettings());
        emit startRequested(prompt);
    });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(halt, &QPushButton::clicked, this, [this] { stop("已手动停止。"); });
    connect(save, &QPushButton::clicked, this, [this] {
        const auto file = QFileDialog::getSaveFileName(this, "保存拼接图", "panorama.png", "PNG (*.png)",
                                                       nullptr, QFileDialog::DontUseNativeDialog);
        if (file.isEmpty())
            return;
        QSaveFile target(file);
        status->setText(target.open(QIODevice::WriteOnly) && composite.save(&target, "PNG") && target.commit()
                            ? "已保存拼接图"
                            : "保存失败，请检查目录和磁盘空间。");
    });
    pulse.setInterval(50);
    connect(&pulse, &QTimer::timeout, this, &Panorama::tick);
    clearDevice();
}

void Panorama::setReady(bool value) {
    ready = value;
    updateControls();
}

void Panorama::updateControls() {
    options->setEnabled(!running());
    current->setEnabled(!running() && poseTime.isValid());
    start->setEnabled(ready && !running());
    halt->setEnabled(running());
    save->setEnabled(!running() && frameCount >= 2);
}

double Panorama::scope() const {
    return mode->currentIndex() == 1 ? 360. : arc->value();
}

bool Panorama::fresh() const {
    return poseTime.isValid() && poseTime.elapsed() <= 1500 && image && !image().isNull();
}

bool Panorama::canBegin() const {
    return isVisible() && ready && !running() && fresh() &&
           (confirming.isEmpty() || confirming == scanSettings());
}

QVariantList Panorama::scanSettings() const {
    return {mode->currentIndex(), scope(),       yaw->value(),     pitch->value(),
            speed->value(),       rate->value(), overlap->value(), fov->value(),
            reverse->isChecked(), zoom,          image().size()};
}

void Panorama::clearDevice(int direction) {
    stop("设备已变化。");
    if (thumbnail && !composite.isNull())
        thumbnail->setText(ui::text("尚未加载拼接图"));
    composite = {};
    frameCount = 0;
    completed = false;
    const QSettings preferences;
    mode->setCurrentIndex(preferences.value(scanStyle, 1).toString() == "1" ? 1 : 0);
    clickMode->setCurrentIndex(preferences.value(clickAction, 1).toString() == "1" ? 1 : 0);
    reverse->setChecked(direction == 1);
    reverse->setToolTip(direction == 1   ? "设备档案为反向。手动修改只对当前通道生效。"
                        : direction == 0 ? "设备档案为正向。手动修改只对当前通道生效。"
                                         : "设备档案未指定方向，请核对后手动选择。");
    poseTime.invalidate();
    preview->setText("等待扫描");
    status->setText("需登录控制会话、读取串口 ID 并接入同机视频。");
    hide();
    updateControls();
}

void Panorama::hideEvent(QHideEvent *e) {
    stop("窗口关闭。");
    QDialog::hideEvent(e);
}

bool Panorama::event(QEvent *e) {
    if (e->type() == QEvent::WindowDeactivate && running())
        stop("窗口已失焦。");
    return QDialog::event(e);
}

void Panorama::telemetry(const QByteArray &pose) {
    if (pose.size() != 14)
        return;
    const double horizontal = qFromBigEndian<qint32>(pose.constData() + 2) / 100.;
    const double vertical = qFromBigEndian<qint32>(pose.constData() + 6) / 100.;
    if (std::abs(horizontal) > 360 || std::abs(vertical) > 180) {
        poseTime.invalidate();
        stop("角度超出范围。");
        return;
    }
    ++observations;
    pan = horizontal;
    tilt = vertical;
    zoom = CameraWire::number(pose, 0);
    poseTime.start();
    if (!running())
        current->setEnabled(true);
}

void Panorama::begin(int id) {
    completed = false;
    head = id;
    cycles = 0;
    startZoom = zoom;
    pulse.start();
    state = AlignPan;
    updateControls();
    if (!poseTime.isValid() || poseTime.elapsed() > 1500 || !image || image().isNull())
        return stop("视频或姿态已失效。");
    position();
}

void Panorama::position() {
    timeout.start();
    status->setText("正在转到扫描起点…");
    move(AlignPan, CameraWire::scanPosition(head, false, qRound(yaw->value() * 100), reverse->isChecked()));
}

void Panorama::move(State phase, const QByteArray &payload) {
    state = phase;
    waiting = true;
    emit packet(payload);
}

void Panorama::acknowledge() {
    if (!running() || !waiting)
        return;
    waiting = false;
    if (!fresh() || startZoom != zoom)
        return stop("姿态、倍率或视频发生变化。");
    if (state == AlignPan)
        move(AlignTilt, CameraWire::scanPosition(head, true, qRound(pitch->value() * 100), false));
    else if (state == AlignTilt)
        state = Settling;
    else if (state == Braking) {
        if (travel >= scope()) {
            if (mode->currentIndex() == 0) {
                completed = frameCount >= 2;
                return stop("单次扫描完成。可单击拼接图查看或定位。", true);
            }
            position();
        } else {
            motion.start();
            move(Sweeping, CameraWire::pelco(head, 2, speed->value()));
        }
    }
}

void Panorama::tick() {
    if (!running())
        return;
    if (!fresh() || zoom != startZoom)
        return stop("姿态、倍率或视频发生变化。");
    if (state == Pointing) {
        if (timeout.elapsed() > 15000 || std::abs(tilt - capturedPitch) > .5)
            return stop("定位超时或俯仰角已变化。");
        const double heading = displayedPan(pan, capturedReverse);
        if (!waiting && observations > beforePoint && std::abs(wrap(heading - destination / 100.)) <= .3)
            stop("已收到目标方向的姿态上报。", true);
        return;
    }
    const double heading = displayedPan(pan, reverse->isChecked());
    if (state == AlignPan || state == AlignTilt || state == Settling) {
        if (timeout.elapsed() > 15000)
            return stop("到达起点超时。");
        if (state != Settling || std::abs(wrap(heading - yaw->value())) > .3 ||
            std::abs(tilt - pitch->value()) > .3)
            return;
        lastPan = heading;
        travel = lastCapture = 0;
        ++cycles;
        frameCount = 0;
        if (!capture(0))
            return stop("无法取得起始画面。");
        timeout.start();
        motion.start();
        interval.start();
        move(Sweeping, CameraWire::pelco(head, 2, speed->value()));
        return;
    }
    if (state != Sweeping)
        return;
    // Finish the existing stop path before displaying a non-interactive stitching notice.
    const auto stitchingFailure = [this](const QString &reason) {
        QPointer<Panorama> alive(this);
        stop(reason);
        if (alive && isVisible() && !running())
            console::showTip(this, reason);
    };
    const double change = wrap(heading - lastPan);
    if (change < -.3 || change > qMax(3., rate->value() * 2.5) || std::abs(tilt - pitch->value()) > .5)
        return stop("云台方向或角度变化异常。");
    if (change > 0) {
        travel = qRound((travel + change) * 100.) / 100.;
        lastPan = heading;
        timeout.restart();
    }
    if (timeout.elapsed() > 3500)
        return stitchingFailure("云台未继续转动。");
    const bool done = travel >= scope();
    // Bound every individual move. Between moves, require a stop reply before continuing.
    const bool brake = done || motion.elapsed() >= 1750;
    if (brake && waiting)
        return stop("移动指令未及时应答。");
    if (brake)
        move(Braking, CameraWire::pelco(head, 0, 0));
    if (!running())
        return;
    if ((interval.elapsed() >= 500 &&
         travel - lastCapture + .001 >= fov->value() * (1 - overlap->value() / 100.)) ||
        done) {
        if (!capture(travel))
            return stitchingFailure("画面尺寸变化或重叠不足，无法继续拼接。");
        interval.restart();
        lastCapture = travel;
    }
    status->setText(QString("第 %1 圈　已扫描 %2° / %3°　%4 帧")
                        .arg(cycles)
                        .arg(travel, 0, 'f', 2)
                        .arg(scope())
                        .arg(frameCount));
}

bool Panorama::capture(double angle) {
    const QImage frame = image();
    if (frame.isNull())
        return false;
    if (!frameCount) {
        origin = lastPan;
        capturedFov = fov->value();
        capturedPitch = tilt;
        capturedReverse = reverse->isChecked();
        inputSize = frameSize = frame.size();
        const auto width = qMin(1280, int(15000. / (1. + scope() / fov->value())));
        if (width < 24)
            return false;
        frameSize.scale(width, 720, Qt::KeepAspectRatio);
        composite = frame.scaled(frameSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_RGB32);
        if (composite.isNull())
            return false;
    } else {
        if (frame.size() != inputSize)
            return false;
        auto next = frame.scaled(frameSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_RGB32);
        const int offset = qRound(angle * frameSize.width() / fov->value());
        const int overlap = composite.width() - offset;
        if (next.isNull() || overlap < 0 || overlap > frameSize.width() || offset + frameSize.width() > 16384)
            return false;
        QImage joined(offset + frameSize.width(), frameSize.height(), QImage::Format_RGB32);
        if (joined.isNull())
            return false;
        QPainter p(&joined);
        p.drawImage(0, 0, composite);
        QLinearGradient gradient(0, 0, overlap, 0);
        gradient.setColorAt(0, Qt::transparent);
        gradient.setColorAt(1, Qt::white);
        if (overlap > 0) {
            auto blend = next.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            QPainter mask(&blend);
            mask.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            mask.fillRect(0, 0, overlap, blend.height(), QBrush(gradient));
            mask.end();
            p.drawImage(offset, 0, blend);
        } else {
            p.drawImage(offset, 0, next);
        }
        p.end();
        composite = joined;
    }
    ++frameCount;
    drawPreview();
    return true;
}

bool Panorama::canAim() const {
    return completed && ready && !running() && isVisible() && poseTime.isValid() &&
           poseTime.elapsed() <= 1500 && zoom == startZoom && reverse->isChecked() == capturedReverse &&
           std::abs(tilt - capturedPitch) <= .5 && image && image().size() == inputSize;
}

void Panorama::aim(int heading) {
    destination = heading;
    beforePoint = observations;
    timeout.start();
    pulse.start();
    status->setText("正在水平定位，等待姿态上报…");
    move(Pointing, CameraWire::panoramaHeading(head, heading, capturedReverse));
    updateControls();
}

bool Panorama::eventFilter(QObject *target, QEvent *event) {
    if (target == preview && !composite.isNull()) {
        if (event->type() == QEvent::Resize)
            drawPreview();
        if (event->type() == QEvent::MouseButtonPress && !running()) {
            auto *press = static_cast<QMouseEvent *>(event);
            if (press->button() == Qt::LeftButton) {
                selectPoint(press->position());
                return true;
            }
        }
    }
    return QDialog::eventFilter(target, event);
}

void Panorama::selectPoint(const QPointF &position) {
    const auto area = preview->contentsRect();
    const auto drawn = QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter,
                                           composite.size().scaled(area.size(), Qt::KeepAspectRatio), area);
    if (drawn.isEmpty() || !QRectF(drawn).contains(position) || !frameSize.width())
        return;
    const double x = (position.x() - drawn.left()) * composite.width() / drawn.width();
    const auto offset = (x / frameSize.width() - .5) * capturedFov;
    const int target = (qRound(wrap(origin + offset) * 100) + 36000) % 36000;
    const auto description = QString("水平角 %1°").arg(target / 100., 0, 'f', 2);
    if (!clickMode->currentIndex()) {
        QDialog detail(this);
        detail.setObjectName("panoramaDetail");
        detail.setWindowTitle("拼接图局部 · " + description);
        auto *layout = new QVBoxLayout(&detail);
        const int left = qBound(0, qRound(x) - frameSize.width() / 2, composite.width() - frameSize.width());
        auto *photo = new QLabel;
        photo->setPixmap(
            QPixmap::fromImage(composite.copy(left, 0, frameSize.width(), frameSize.height())
                                   .scaled(800, 480, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        layout->addWidget(photo);
        detail.exec();
        return;
    }
    if (!canAim() || offset < 0 || offset > lastCapture) {
        status->setText("请点选已完成的扫描区间，核对方向、倍率、俯仰角和最新姿态。");
        return;
    }
    status->setText(description + "，等待确认");
    emit aimRequested(target);
    if (!running() && status->text().endsWith("等待确认"))
        status->setText("已取消或姿态过期，未执行定位。");
}

void Panorama::drawPreview() {
    for (auto *view : {preview, thumbnail})
        view->setPixmap(QPixmap::fromImage(
            composite.scaled(view->contentsRect().size(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
}

void Panorama::stop(const QString &message, bool acknowledged) {
    if (!running())
        return;
    pulse.stop();
    waiting = false;
    state = Idle;
    updateControls();
    status->setText(message);
    emit stopped(message, acknowledged);
}
