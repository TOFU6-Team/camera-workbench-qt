#include "simulation/Isolation.h"
#include "TofuPage.h"
#include "desk/Language.h"
#include "desk/MonitorKeys.h"
#include "Stream.h"
#include "ProtocolPanel.h"
#include "BandSchedule.h"
#include "MaintenancePanel.h"
#include "Alignment.h"
#include "PressImage.h"
#include "TargetHistory.h"
#include "device/DeviceWire.h"

#include <QtWidgets>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtConcurrent/QtConcurrentRun>
#include <QtEndian>
#include <cmath>
#include <algorithm>

using namespace tofu;

namespace {
constexpr int All = -2;
#ifdef Q_OS_WIN
constexpr bool windowsPanel = true;
#else
constexpr bool windowsPanel = false;
#endif
QString categoryName(int label) {
    return label < 0 ? ui::text("未提供类别") : ui::text("类别 %1").arg(label);
}

// Scrolling through the settings panel must never select a device command.
class SettingChoice final : public QComboBox {
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
};

QJsonObject pelco(int opcode, int x = 0, int y = 0) {
    QByteArray bytes = QByteArray::fromHex("ff010000000000");
    bytes[3] = char(opcode);
    bytes[4] = char(x);
    bytes[5] = char(y);
    bytes[6] = char((1 + opcode + x + y) & 255);
    QJsonObject serial{{"Data", QString::fromLatin1(bytes.toHex().toUpper())}, {"Lens", 7}};
    return {{"ControlType", "SerialControl"}, {"SerialType", "PELCO_D"}, {"SerialData", serial}};
}

class BandSwitch final : public QPushButton {
  public:
    BandSwitch() {
        setObjectName("tofuBandToggle");
        setFixedHeight(30);
        setMinimumWidth(112);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    void setRunning(bool running) {
        active = running;
        setText(active ? "开启" : "关闭");
        const auto action = active ? "停止调度，保持当前波段" : "启用定时切换";
        setAccessibleName(action);
        setToolTip(action);
        update();
    }
  private:
    bool active = false;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(hasFocus() ? QPen(QColor("#8ccaff"), 2) : QPen(Qt::NoPen));
        p.setBrush(!isEnabled() ? QColor("#565e67") : active ? QColor("#248f9c") : QColor("#707d81"));
        p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 14, 14);
        p.setPen(Qt::NoPen);
        p.setBrush(isEnabled() ? Qt::white : QColor("#a8b2bb"));
        p.drawEllipse(QPoint(active ? width() - 15 : 15, 15), isDown() ? 10 : 12, isDown() ? 10 : 12);
        p.setPen(Qt::white);
        p.drawText(rect(), Qt::AlignCenter, text());
    }
};

QStringList alignmentNames() {
    return {ui::text("可见光_低倍率标定"), ui::text("可见光_高倍率标定"),
            ui::text("红外_低倍率标定"), ui::text("红外_高倍率标定")};
}
class Canvas : public QGraphicsView {
  public:
    PressImage *pressImage = new PressImage(viewport());
    QGraphicsScene sceneData;
    QSize sourceSize;
    QImage previewImage;
    QList<Target> targets;
    QList<QPolygonF> zones;
    // State 1 is the local detection fence. Only state 2 uses the writable mask buffer.
    enum Region { Off, Fence, Mask };
    Region drawMode = Off;
    QPolygonF drawing, localFence;
    QPointF candidate{-1, -1};
    QTimer vertexDelay{this};
    QPointF pendingVertex;
    bool incompleteFence = false;
    std::function<void()> drawingChanged;
    bool hasFence() const { return drawMode == Fence || !localFence.isEmpty(); }
    bool choosingVertex() const { return candidate.x() >= 0; }
    std::function<void(const QPoint &, bool)> choosePoint;
    QPoint pressed{-1, -1}, marked;
    enum class Pick { Preview, Position, Calibration };
    QString marker;
    void clearPoint() {
        marker.clear();
        viewport()->update();
    }
    bool displayBoxes = true, displayZones = true, crosshair = true;
    bool tracks = true;
    int category = All;
    qreal factor = 1;
    Canvas() {
        setScene(&sceneData);
        setBackgroundBrush(Qt::black);
        setFrameShape(QFrame::NoFrame);
        setDragMode(ScrollHandDrag);
        setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        setTransformationAnchor(AnchorUnderMouse);
        setMinimumSize(180, 140);
        vertexDelay.setObjectName("tofuVertexDelay");
        vertexDelay.setInterval(300);
        vertexDelay.setSingleShot(true);
        vertexDelay.setTimerType(Qt::PreciseTimer);
        connect(&vertexDelay, &QTimer::timeout, this, [this] {
            if (choosingVertex()) {
                appendVertex(pendingVertex);
                refreshDrawing();
            }
        });
    }
    QGraphicsPixmapItem *item = nullptr;
    void clearSelection() {
        // Keep the transform and source geometry while another frame is being decoded.
        previewImage = {};
        pressed = QPoint(-1, -1);
        pressImage->updateFrame({}, {});
        clearPoint();
        targets.clear();
        clearDrafts();
        if (item)
            item->hide();
        viewport()->update();
    }
    void setImage(const QImage &image, const QSize &size) {
        const bool changed = sourceSize != size;
        if (changed || image.isNull()) {
            clearSelection();
            factor = 1;
        }
        if (image.isNull()) {
            sceneData.clear();
            item = nullptr;
            sourceSize = {};
            sceneData.setSceneRect(QRectF(0, 0, 1, 1));
            return;
        }
        previewImage = image;
        sourceSize = size;
        targets.clear();
        if (!item) {
            item = sceneData.addPixmap({});
            item->setTransformationMode(Qt::SmoothTransformation);
        }
        item->setPixmap(QPixmap::fromImage(image));
        item->setTransform(QTransform::fromScale(double(size.width()) / image.width(),
                                                 double(size.height()) / image.height()));
        item->show();
        if (changed) {
            sceneData.setSceneRect(QRectF(QPointF(), size));
            fit();
        }
    }
    void fit() {
        if (sourceSize.isEmpty())
            return;
        const auto available = maximumViewportSize() - QSize(4, 4);
        const auto ratio = qMin(qreal(available.width()) / sourceSize.width(),
                                qreal(available.height()) / sourceSize.height());
        if (ratio <= 0)
            return;
        setTransform(QTransform::fromScale(ratio * factor, ratio * factor));
        if (factor == 1)
            centerOn(sceneData.sceneRect().center());
    }
    void zoom(qreal multiplier) {
        if (previewImage.isNull())
            return;
        const qreal next = std::clamp(factor * multiplier, 1.0, 64.0);
        scale(next / factor, next / factor);
        factor = next;
        if (factor == 1)
            fit();
    }
    void clearDrafts() {
        drawing.clear();
        startDrawing(Off);
    }
    void startDrawing(Region mode) {
        vertexDelay.stop();
        drawMode = mode;
        pressed = {-1, -1};
        candidate = {-1, -1};
        incompleteFence = false;
        localFence.clear();
        if (mode != Off) {
            pressImage->dismiss();
            clearPoint();
            drawing.clear();
        }
        setDragMode(mode == Off ? ScrollHandDrag : NoDrag);
        refreshDrawing();
    }
    void refreshDrawing() {
        viewport()->setMouseTracking(choosingVertex());
        viewport()->setCursor(drawMode == Off                          ? Qt::OpenHandCursor
                              : drawMode == Fence && !choosingVertex() ? Qt::ArrowCursor
                                                                       : Qt::CrossCursor);
        if (drawingChanged)
            drawingChanged();
        viewport()->update();
    }
    bool imagePoint(QPointF point) const {
        return point.x() >= 0 && point.x() < sourceSize.width() && point.y() >= 0 &&
               point.y() < sourceSize.height();
    }
    void appendVertex(QPointF point) {
        auto &points = drawMode == Fence ? localFence : drawing;
        if (points.size() >= (drawMode == Fence ? 6 : 8))
            points.removeFirst();
        points << QPointF(int(point.x()), int(point.y()));
    }
    void areaDoubleClick(const QPoint &pos) {
        // A Qt double-click includes an initial press. Drop its delayed single
        // click and use only the closing position, as in dblClickProcessSaveArea.
        vertexDelay.stop();
        const auto p = mapToScene(pos);
        if (!imagePoint(p))
            return;
        if (!choosingVertex()) {
            // Preserve the existing direct-click mask editor alongside the
            // original start / singles / finish gesture.
            if (drawMode == Mask && drawing.size() > 1)
                return startDrawing(Off);
            localFence.clear();
            drawing.clear();
            incompleteFence = false;
            candidate = p;
        } else {
            appendVertex(p);
            candidate = {-1, -1};
            if (drawMode == Mask) {
                if (drawing.size() < 3)
                    drawing.clear();
                return startDrawing(Off);
            }
            // A completed shape is a local preview only. The original fence
            // signal has no verified transport in this application.
            if (localFence.size() < 3) {
                localFence.clear();
                incompleteFence = true;
            }
        }
        refreshDrawing();
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (choosingVertex() && e->button() == Qt::LeftButton) {
            const auto point = mapToScene(e->pos());
            if (imagePoint(point)) {
                // Separate presses can arrive before the previous timer expires.
                if (vertexDelay.isActive())
                    appendVertex(pendingVertex);
                pendingVertex = candidate = point;
                vertexDelay.start();
                refreshDrawing();
            }
            return;
        }
        if (drawMode == Fence)
            return;
        if (!drawMode) {
            if (e->button() == Qt::LeftButton) {
                pressed = e->pos();
                selectPixel(pressed, Pick::Preview);
            }
            return QGraphicsView::mousePressEvent(e);
        }
        if (e->button() == Qt::RightButton) {
            if (vertexDelay.isActive())
                vertexDelay.stop();
            else if (!drawing.isEmpty())
                drawing.removeLast();
        } else if (e->button() == Qt::LeftButton) {
            const auto p = mapToScene(e->pos());
            // Both mask gestures retain the last eight in-image vertices.
            if (imagePoint(p))
                appendVertex(p);
        }
        viewport()->update();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (choosingVertex()) {
            const auto point = mapToScene(e->pos());
            if (imagePoint(point)) {
                candidate = point;
                viewport()->update();
            }
            return;
        }
        if (!drawMode && (e->buttons() & Qt::LeftButton) && pressed.x() >= 0 && pressed != e->pos()) {
            pressed = QPoint(-1, -1);
            pressImage->dismiss();
        }
        QGraphicsView::mouseMoveEvent(e);
    }
    void selectPixel(const QPoint &pos, Pick action) {
        if (!choosePoint || drawMode || previewImage.isNull() || !drawing.isEmpty() || !localFence.isEmpty())
            return;
        const auto scenePoint = mapToScene(pos);
        if (!sceneData.sceneRect().contains(scenePoint))
            return;
        auto pixel = QPoint(int(scenePoint.x()), int(scenePoint.y()));
        if (mapFromScene(sceneData.sceneRect().center()) == pos)
            pixel = sceneData.sceneRect().center().toPoint();
        if (QRect(QPoint(), sourceSize).contains(pixel)) {
            if (action == Pick::Preview)
                pressImage->select(pixel);
            else
                choosePoint(pixel, action == Pick::Calibration);
        }
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        QGraphicsView::mouseReleaseEvent(e);
        if (e->button() == Qt::LeftButton) {
            if (pressed == e->pos())
                selectPixel(e->pos(), Pick::Position);
            else
                pressImage->dismiss();
            pressed = QPoint(-1, -1);
        }
    }
    void contextMenuEvent(QContextMenuEvent *e) override {
        if (windowsPanel && previewImage.isNull() && drawMode == Off) {
            // Mirror the four choices on a blank canvas, with no command
            // handlers until the live frame and both poses have been validated.
            QMenu menu(this);
            menu.setToolTipsVisible(true);
            for (const auto &name : alignmentNames()) {
                auto *action = menu.addAction(name);
                action->setEnabled(false);
                action->setToolTip(ui::text("请启用云台，并核对联动授权、原生 48M 图像、跟随与镜头位姿"));
            }
            menu.exec(e->globalPos());
        } else {
            selectPixel(e->pos(), Pick::Calibration);
        }
        e->accept();
    }
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        pressed = QPoint(-1, -1);
        pressImage->dismiss();
        if (drawMode != Off) {
            if (event->button() == Qt::LeftButton)
                areaDoubleClick(event->pos());
            return;
        }
        zoom(factor == 1 ? 2.0 : 1.0 / factor);
    }
    void wheelEvent(QWheelEvent *e) override {
        zoom(e->angleDelta().y() > 0 ? 1.25 : 0.8);
        e->accept();
    }
    void resizeEvent(QResizeEvent *e) override {
        const auto anchor = mapToScene(QRect(QPoint(), e->oldSize()).center());
        QGraphicsView::resizeEvent(e);
        pressImage->place();
        fit();
        if (factor != 1 && e->oldSize().isValid())
            centerOn(anchor);
    }
    void drawForeground(QPainter *p, const QRectF &) override {
        if (previewImage.isNull())
            return;
        p->save();
        auto tx = p->worldTransform();
        p->resetTransform();
        p->setRenderHint(QPainter::Antialiasing);
        const auto visible = tx.mapRect(sceneData.sceneRect()).intersected(QRectF(viewport()->rect()));
        p->setClipRect(visible);
        auto zone = [&](const QPolygonF &poly, QColor color) {
            if (poly.isEmpty())
                return;
            p->setPen(QPen(color, 2));
            QColor fill = color;
            fill.setAlpha(42);
            p->setBrush(fill);
            const auto mapped = tx.map(poly);
            p->drawPolygon(mapped);
            for (auto point : mapped)
                p->drawEllipse(point, 3, 3);
        };
        if (crosshair) {
            const auto center = tx.map(sceneData.sceneRect().center());
            p->setPen(QPen(QColor("#ff483c"), 1.5));
            p->drawLine(center - QPointF(19, 0), center + QPointF(19, 0));
            p->drawLine(center - QPointF(0, 19), center + QPointF(0, 19));
        }
        if (!marker.isEmpty() && !drawMode) {
            const auto point = tx.map(QPointF(marked));
            p->setBrush(Qt::NoBrush);
            p->setPen(QPen(QColor("#49e2ff"), 2));
            p->drawRect(QRectF(point.x() - 10, point.y() - 10, 20, 20));
            const auto width = p->fontMetrics().horizontalAdvance(marker) + 12;
            QRectF badge(qMax(visible.left(), qMin(point.x() + 12, visible.right() - width)),
                         qMax(visible.top(), qMin(point.y() - 20, visible.bottom() - 22)), width, 22);
            p->fillRect(badge, QColor(16, 102, 120, 220));
            p->setPen(Qt::white);
            p->drawText(badge, Qt::AlignCenter, marker);
        }
        if (displayZones)
            for (const auto &poly : zones)
                zone(poly, QColor("#ff855e"));
        if (drawMode != Mask || !choosingVertex())
            zone(drawing, QColor("#ffca4a"));
        if (displayBoxes)
            for (const auto &target : targets) {
                if (category != All && category != target.label)
                    continue;
                const QRectF rect = tx.mapRect(QRectF(target.bounds));
                QColor color = target.lost ? QColor("#ffb463")
                                           : (target.tracked ? QColor("#5af8b8") : QColor("#67dafa"));
                p->setPen(QPen(color, 2));
                p->setBrush(Qt::NoBrush);
                p->drawRect(rect);
                if (tracks && !target.history.isEmpty()) {
                    QPolygonF points = tx.map(target.history);
                    points << rect.center();
                    p->drawPolyline(points);
                }
                const auto text = categoryName(target.label) +
                                  ui::text(target.lost ? " · 丢失" : target.tracked ? " · 跟踪" : "");
                const auto width = p->fontMetrics().horizontalAdvance(text) + 14;
                if (!rect.intersects(visible))
                    continue;
                const auto x = qMax(visible.left(), qMin(rect.left(), visible.right() - width));
                const auto y = qMax(visible.top(), qMin(rect.top() - 23., visible.bottom() - 22.));
                QRectF badge(x, y, width, 22);
                p->fillRect(badge, QColor(10, 28, 40, 225));
                p->drawText(badge, Qt::AlignCenter, text);
            }
        if (hasFence() || choosingVertex()) {
            auto points = tx.map(drawMode == Fence ? localFence : drawing);
            if (choosingVertex() && !points.isEmpty())
                points << tx.map(candidate);
            const auto color = drawMode == Fence ? QColor(240, 0, 0) : QColor(50, 50, 50);
            p->setPen(QPen(color, 2));
            p->setBrush(Qt::NoBrush);
            if (points.size() == 2)
                p->drawLine(points[0], points[1]);
            else if (points.size() >= 3)
                p->drawConvexPolygon(points);
            p->setBrush(color);
            for (const auto &point : std::as_const(points))
                p->drawEllipse(point, 3, 3);
        }
        p->restore();
    }
};

QList<Frame> examples() {
    QList<Frame> frames;
    for (int i = 0; i < 5; ++i) {
        Frame f;
        f.id = QString::number(101 + i);
        f.name = f.id + "_demo.jpg";
        f.note = "合成演示";
        f.hasInfo = true;
        f.size = QSize(1440, 810);
        QImage img(f.size, QImage::Format_RGB32);
        QPainter p(&img);
        QLinearGradient gradient(0, 0, 1440, 810);
        gradient.setColorAt(0, QColor("#102539"));
        gradient.setColorAt(1, QColor("#29475c"));
        p.fillRect(img.rect(), gradient);
        p.setPen(QColor(160, 209, 238, 28));
        for (int n = 0; n < 1440; n += 90)
            p.drawLine(n, 0, n, 810);
        for (int n = 0; n < 810; n += 90)
            p.drawLine(0, n, 1440, n);
        p.setPen(QColor("#dae8ef"));
        QFont font;
        font.setPixelSize(27);
        p.setFont(font);
        p.drawText(45, 57, ui::text("合成演示   /   帧 ") + f.id);
        p.setRenderHint(QPainter::Antialiasing);
        for (int j = 0; j < (i == 2 ? 0 : 2); ++j) {
            Target t;
            t.label = j == 0 ? 7 : (i == 3 ? -1 : 23);
            t.tracked = j == 0;
            t.bounds = QRect(155 + 650 * j + i * 69, 170 + 239 * j + 16 * i, 184, 163);
            if (!j)
                for (int k = 1; k <= 4; ++k)
                    t.history << QPointF(22 + k * 36 + i * 69, 120 + k * 28 + i * 16);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(j ? "#399ebc" : "#189284"));
            if (j)
                p.drawEllipse(t.bounds.adjusted(20, 12, -20, -12));
            else
                p.drawRoundedRect(t.bounds.adjusted(13, 18, -13, -18), 13, 13);
            f.targets << t;
        }
        p.end();
        QBuffer output(&f.jpeg);
        output.open(QIODevice::WriteOnly);
        img.save(&output, "JPEG", 92);
        frames << f;
    }
    return frames;
}
} // namespace

class TofuPage::Impl : public QObject {
  public:
    explicit Impl(TofuPage *page) : QObject(page), q(page) {
        makeUi();
        initSocket();
        connect(&decode, &QFutureWatcher<QImage>::finished, this, [this] {
            const auto image = decode.result();
            decoding = false;
            const auto selectedRow = current();
            const bool matching = selectedRow >= 0 &&
                (onlineView ? job.sequence == frames.at(selectedRow).sequence : jobRow == selectedRow);
            // Under load, finish presenting a matching live frame even if a newer one
            // arrived during its decode. Bind late annotations by arrival sequence.
            bool followFrame = false;
            if (!matching && jobGeneration == galleryGeneration && onlineView && follow->isChecked()) {
                for (const auto &frame : std::as_const(frames)) {
                    if (frame.sequence == job.sequence) {
                        job = frame;
                        break;
                    }
                }
                followFrame = canvas->category == All ||
                    std::any_of(job.targets.cbegin(), job.targets.cend(),
                                [this](const Target &t) { return t.label == canvas->category; });
            }
            if (jobGeneration == galleryGeneration && selectedRow >= 0 && (matching || followFrame)) {
                displayed = matching ? frames.at(selectedRow) : job;
                if (matching)
                    pending = false;
                canvas->setImage(image, job.size);
                canvas->pressImage->updateFrame(displayed, image);
                updateFrameControls();
                refreshDetails();
                if (image.isNull())
                    detail->setText("无法解码图像");
                else if (onlineView && requested && follow->isChecked() &&
                         job.sequence > lastImage) {
                    lastImage = job.sequence;
                    emit q->imageReady();
                }
            }
            if (pending)
                render();
        });
        replace({}, "尚未连接");
        q->installEventFilter(this);
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive) {
                delayedTilt.stop();
                release();
                haltBand("窗口失焦，调度已停止");
            }
        });
    }

    TofuPage *q;
    Canvas *canvas = new Canvas;
    QLabel *frameNotice = new QLabel(canvas->viewport());
    bool stalled = false;
    QLineEdit *host = new QLineEdit;
    QSpinBox *port = new QSpinBox;
    QPushButton *pair = new QPushButton("双口接入…");
    int controlPort = 8888;
    bool supplyingPort = false;
    QPushButton *link = new QPushButton("连接");
    QLabel *status = new QLabel("未连接");
    QLabel *detail = new QLabel;
    QLabel *counts = new QLabel;
    QLabel *folder = new QLabel;
    QTableWidget *table = new QTableWidget(0, 3);
    QPushButton *previousFrame = nullptr, *nextFrame = nullptr;
    QList<QPushButton *> imageTools;
    QComboBox *filter = new QComboBox;
    QCheckBox *reconnect = new QCheckBox("自动重连");
    QCheckBox *autosave = new QCheckBox("自动保存");
    QAction *tvmsTxt = nullptr;
    QCheckBox *cross = new QCheckBox("十字线");
    QCheckBox *uploadChoice = nullptr;
    QCheckBox *readAreaOnFrame = new QCheckBox("随实时帧读取区域（仅前台）");
    QCheckBox *follow = new QCheckBox("跟随最新帧");
    QSpinBox *speed = new QSpinBox;
    QPlainTextEdit *report = new QPlainTextEdit;
    QComboBox *key = new SettingChoice;
    QComboBox *baudRate = new SettingChoice;
    QLineEdit *value = new QLineEdit;
    QJsonObject settings;
    quint64 lastImage = 0;
    QComboBox *mode = new SettingChoice;
    QTableWidgetItem *minPixels = nullptr, *recognition = nullptr;
    QTableWidget *paramTable = new QTableWidget(0, 2);
    QTableWidget *times = new QTableWidget(0, 2);
    QTableWidget *guidance = new QTableWidget(0, 2);
    quint64 guideCount = 0;
    MaintenancePanel *maintenance = nullptr;
    ProtocolPanel *protocol = nullptr;
    std::function<bool()> protocolAllowed;
    TargetHistory *deviceHistory = nullptr;
    QLabel *position = new QLabel;
    QWidget *shield = nullptr;
    QScrollArea *controlScroll = new QScrollArea;
    QCheckBox *arm = new QCheckBox("启用云台");
    QToolButton *upload = new QToolButton;
    int lastMode = -1, controlMode = -1;
    QString targetFolder, hostName;
    QTcpSocket socket;
    QTabWidget *tabs = new QTabWidget;
    QTimeEdit *irStart = new QTimeEdit(QTime(13, 0)), *irEnd = new QTimeEdit(QTime(14, 0));
    BandSwitch *bandToggle = new BandSwitch;
    QPushButton *visibleBand = new QPushButton("停止并切至可见光");
    QLabel *bandNote = new QLabel;
    QString bandHost;
    QTimer positionTimeout{this};
    QPointF expectedLocation;
    quint64 freshPositionPacket = 0;
    int bandEpoch = 0;
    bool dual = false;
    BandSchedule schedule;
    QTimer bandTimer, ackTimer;
    QTimer clock, retry, hold;
    QPointer<MonitorKeys> motionKeys;
    QPointer<QPushButton> heldButton, cancelledMouseButton;
    int heldKey = 0;
    QTimer keyGuard{this};
    struct MotionFilter final : QObject {
        Impl &owner;
        explicit MotionFilter(Impl &page) : owner(page) {}
        bool eventFilter(QObject *target, QEvent *event) override {
            return owner.motionEvent(target, event);
        }
    } motionFilter{*this};
    QTimer alarmSubscription{this};
    bool alarmUpload = false, uploadStopped = false;
    QElapsedTimer lastRx, lastPulse, poseAt, peerPoseAt, selectedAt;
    QTimer delayedTilt;
    int motionRevision = 0;
    QPointF selectedPose;
    Decoder parser;
    bool requested = false, moving = false;
    bool sawMessage = false, sawPicture = false;
    QList<Frame> frames;
    QMap<QString, QJsonObject> infos;
    QMap<QString, QString> autoPaths, earlyTargets;
    QStringList infoOrder;
    QFutureWatcher<QImage> decode;
    Frame job, displayed;
    int generation = 0;
    // Invalidate pending image decodes when a live session ends. Local galleries stay available.
    int galleryGeneration = 0, jobGeneration = 0, jobRow = -1;
    bool pending = false, decoding = false, onlineView = false;
    int activePort = 8089;
    quint64 shots = 0;

    QWidget *left = new QWidget;
    QWidget *layers = new QWidget;
    QVBoxLayout *pictureLayout = new QVBoxLayout(left);
    QGridLayout *tools = new QGridLayout;
    QHBoxLayout *header = new QHBoxLayout;
    bool stacked = false, separateStatus = false;

    void arrangeTools(int width) {
        const bool compact = width < 805;
        if (stacked != compact) {
            stacked = compact;
            tools->removeWidget(layers);
            if (stacked)
                tools->addWidget(layers, 1, 0, 1, 3);
            else
                tools->addWidget(layers, 0, 1);
            if (!canvas->previewImage.isNull())
                refreshDetails();
        }
        const bool narrow = width < 755;
        if (separateStatus != narrow) {
            separateStatus = narrow;
            if (separateStatus) {
                header->removeWidget(status);
                pictureLayout->addWidget(status);
            } else {
                pictureLayout->removeWidget(status);
                header->addWidget(status, 1);
            }
        }
    }

    // Use the monitor's effective bindings, including explicit unbinds and
    // conflicts with page shortcuts. Only its four directions apply here.
    QPushButton *directionButton(int code) const {
        if (!motionKeys || !motionKeys->armed)
            return nullptr;
        const auto &bindings = MonitorKeys::bindings();
        for (int i = 0; i < bindings.size(); ++i) {
            const auto &b = bindings.at(i);
            if (b.action != MonitorKeys::Hold || !b.button.startsWith("motion"))
                continue;
            const auto key = motionKeys->key(i);
            if (!key.isEmpty() && key[0].key() == code)
                return q->findChild<QPushButton *>("tofuMove" + b.button.mid(6));
        }
        return nullptr;
    }
    bool directionFocus(QWidget *widget) const {
        if (!widget || widget->window() != q->window())
            return false;
        for (auto *w = widget; w; w = w->parentWidget()) {
            if (w == q)
                return true;
            if (qobject_cast<QLineEdit *>(w) || qobject_cast<QAbstractSpinBox *>(w) ||
                qobject_cast<QComboBox *>(w) || qobject_cast<QTextEdit *>(w) ||
                qobject_cast<QPlainTextEdit *>(w) || qobject_cast<QKeySequenceEdit *>(w) ||
                qobject_cast<QAbstractItemView *>(w))
                return false;
        }
        return false;
    }
    bool canHold(QPushButton *button) const {
        return button && foreground() && tabs->currentIndex() == 0 && arm->isEnabled() && arm->isChecked() &&
               protocolAllowed && protocolAllowed() && !pairedHost().isEmpty() && !maintenance->busy() &&
               !schedule.pending() && !schedule.active() && !delayedTilt.isActive() &&
               !positionTimeout.isActive() && !canvas->drawMode && !QApplication::activeModalWidget() &&
               !QApplication::activePopupWidget() && directionFocus(QApplication::focusWidget()) &&
               button->isEnabled() && button->isVisible() && !button->visibleRegion().isEmpty();
    }
    bool motionEvent(QObject *target, QEvent *event) {
        const auto type = event->type();
        if (heldKey && (type == QEvent::FocusOut || type == QEvent::WindowDeactivate ||
                        type == QEvent::WindowBlocked || type == QEvent::MouseButtonPress ||
                        (target == heldButton && (type == QEvent::Hide || type == QEvent::EnabledChange))))
            release();
        if (type != QEvent::KeyPress && type != QEvent::KeyRelease)
            return false;
        const auto *ev = static_cast<QKeyEvent *>(event);
        if (type == QEvent::KeyRelease) {
            if (!heldKey || heldKey != ev->key())
                return false;
            if (!ev->isAutoRepeat())
                release();
            return true;
        }
        if (heldKey) {
            if (ev->key() == heldKey)
                return true;
            if (!ev->isAutoRepeat()) {
                release();
                return ev->modifiers() == Qt::NoModifier && directionButton(ev->key());
            }
            return false;
        }
        if (ev->isAutoRepeat() || ev->modifiers() != Qt::NoModifier || moving ||
            QApplication::mouseButtons() != Qt::NoButton || !directionFocus(qobject_cast<QWidget *>(target)))
            return false;
        auto *button = directionButton(ev->key());
        if (!canHold(button) || button->isDown())
            return false;
        // The button owns the existing movement, stop and two-second limit.
        button->setDown(true);
        emit button->pressed();
        if (moving) {
            heldKey = ev->key();
            keyGuard.start();
        } else {
            button->setDown(false);
        }
        return true;
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        // A mouse drag back into a button can otherwise emit pressed() again
        // after the session ended or the two-second hold expired.
        if (watched == cancelledMouseButton) {
            if (event->type() == QEvent::MouseMove)
                return true;
            if (event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonPress)
                cancelledMouseButton.clear();
        }
        if (watched == left && event->type() == QEvent::Resize)
            arrangeTools(static_cast<QResizeEvent *>(event)->size().width());
        if (event->type() == QEvent::Hide || event->type() == QEvent::WindowDeactivate ||
            event->type() == QEvent::FocusOut)
            release();
        if (watched == q && (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::Hide)) {
            delayedTilt.stop();
            haltBand("48M 页面已隐藏或失焦，调度已停止");
        }
        return QObject::eventFilter(watched, event);
    }

    QPushButton *button(const QString &name, std::function<void()> action) {
        auto *b = new QPushButton(name);
        connect(b, &QPushButton::clicked, this, [action](bool) { action(); });
        return b;
    }
    QLabel *label(const QString &text) {
        auto *l = new QLabel(text);
        l->setTextFormat(Qt::PlainText);
        return l;
    }

    void makeUi() {
        q->setObjectName("tofu48");
        q->setStyleSheet(R"(
            QWidget#tofu48 QTableWidget {gridline-color:palette(mid);alternate-background-color:palette(alternate-base);
                selection-background-color:palette(highlight);selection-color:palette(highlighted-text);}
            QWidget#tofu48 QHeaderView::section {padding:3px;color:white;background:#448db7;
                border:none;border-right:1px solid #343f49;}
            QWidget#tofu48 QTableWidget::item {padding:0px 4px;}
            QWidget#tofu48 QTabBar::tab {padding:6px 4px;min-width:0px;}
            QWidget#tofu48 QTabBar::tab:selected {color:white;background:#448db7;}
            QWidget#tofu48 QPushButton {padding:3px 7px;min-width:0px;min-height:17px;}
            QWidget#tofu48 QGroupBox {margin-top:7px; padding:6px 3px 2px 3px;}
            QWidget#tofu48 QGroupBox::title {subcontrol-origin:margin; left:9px;}
            QWidget#tofu48 QPushButton[moveKey="true"] {font-size:17px; font-weight:600; min-width:35px; padding:0px;}
            QWidget#tofu48 QPushButton[moveKey="true"]:enabled {color:#aff292;}
            QWidget#tofu48 QSlider::groove:horizontal {height:7px;background:#91cdd2;border-radius:3px;}
            QWidget#tofu48 QSlider::sub-page:horizontal {background:#2c9ca5;border-radius:3px;}
            QWidget#tofu48 QSlider::handle:horizontal {width:14px; margin:-6px 0;border-radius:9px;
                border:2px solid #209da3; background:white;}
            QWidget#tofu48 QToolButton {padding:3px 14px 3px 7px;min-height:17px;}
        )");
        auto *root = new QHBoxLayout(q);
        root->setContentsMargins(5, 5, 5, 4);
        header->setSpacing(5);
        host->setPlaceholderText("设备 IPv4");
        host->setMaxLength(32);
        host->setMaximumWidth(210);
        const auto savedPort = [](const QString &name, int fallback) {
            const int value = QSettings().value(name).toInt();
            return value > 0 && value <= 65535 ? value : fallback;
        };
        controlPort = savedPort("tofu/serverAIPort", 8888);
        port->setRange(1, 65535);
        port->setKeyboardTracking(false);
        port->setValue(savedPort("tofu/serverJsonPort", 8089));
        port->setToolTip(ui::text("JSON 数据端口，默认 8089"));
        connect(port, &QSpinBox::valueChanged, this, [this](int value) {
            if (!supplyingPort)
                QSettings().setValue("tofu/serverJsonPort", value);
            refreshPosition();
        });
        host->setObjectName("tofuHost");
        host->setText(CameraWire::canonical(QSettings().value("tofu/serverIp").toString()));
        connect(host, &QLineEdit::editingFinished, this, [this] {
            if (!host->isModified())
                return;
            const auto address = CameraWire::canonical(host->text());
            if (host->text().trimmed().isEmpty())
                QSettings().remove("tofu/serverIp");
            else if (!address.isEmpty()) {
                host->setText(address);
                QSettings().setValue("tofu/serverIp", address);
            }
            host->setModified(false);
        });
        port->setObjectName("tofuPort");
        link->setObjectName("tofuConnect");
        link->setToolTip(ui::text("仅连接或断开 JSON 数据通道"));
        pair->setObjectName("tofuPair");
        pair->setToolTip(
            ui::text("核对 AI 控制端口和 JSON 数据端口，使用同一台设备。切换前请先断开数据通道。"));
        connect(pair, &QPushButton::clicked, this, [this] { editConnection(); });
        status->setObjectName("tofuConnectionNote");
        reconnect->setObjectName("tofuRetry");
        header->addWidget(label("48M"));
        header->addWidget(host, 2);
        header->addWidget(port);
        header->addWidget(link);
        header->addWidget(pair);
        header->addWidget(reconnect);
        header->addSpacing(8);
        header->addWidget(status, 1);
        status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        status->setTextFormat(Qt::PlainText);
        connect(link, &QPushButton::clicked, this, [this] {
            emit q->manualDataSession();
            if (requested)
                shutdown();
            else
                begin(host->text().trimmed(), port->value());
        });
        auto *library = new QToolButton;
        auto *menu = new QMenu(library);
        library->setObjectName("tofuFileMenu");
        library->setMenu(menu);
        library->setText("文件");
        library->setPopupMode(QToolButton::InstantPopup);
        menu->addAction("打开图像目录…", this, [this] { chooseFolder(); })->setObjectName("tofuFileOpen");
        menu->addAction("导入 8089…", this, [this] { importFile(); })->setObjectName("tofuFileImport");
        if (windowsPanel) {
            tvmsTxt = menu->addAction(ui::english() ? "TVMS TXT (coordinates only, no classes)"
                                                    : "原厂 TXT（仅坐标，不含类别）");
            tvmsTxt->setObjectName("tofuTvmsTxt");
            tvmsTxt->setCheckable(true);
            tvmsTxt->setToolTip(ui::english()
                                    ? "Applies to Save Frame and Auto Save. Stop Auto Save to change the format."
                                    : "用于保存本帧和自动保存。更改格式前请先关闭自动保存。");
            menu->setToolTipsVisible(true);
            // A JPEG and a delayed AI report must use the same format, in either arrival order.
            connect(autosave, &QCheckBox::toggled, tvmsTxt, &QAction::setDisabled);
        }
        menu->addAction("画面另存为 PNG…", this, [this] { exportPreview(); })->setObjectName("tofuFilePng");
        menu->addAction("全部 CSV…", this, [this] { exportCsv(); })->setObjectName("tofuFileCsv");
        menu->addAction("引导记录 CSV…", this, [this] { exportGuidance(); })
            ->setObjectName("tofuFileGuidance");
        menu->addAction("设备历史统计…", this, [this] { historyWindow()->openStandalone(); })
            ->setObjectName("tofuFileHistory");
        menu->addSeparator();
        menu->addAction("合成演示", this, [this] {
            emit q->manualDataSession();
            shutdown();
            replace(examples(), "合成演示");
        })->setObjectName("tofuDemo");
        autosave->setObjectName("tofuAutoSave");
        connect(autosave, &QCheckBox::clicked, this, [this](bool on) {
            // A later result must not write to a folder after the user closed it.
            autoPaths.clear();
            earlyTargets.clear();
            if (!on)
                return;
            autosave->setChecked(false);
            targetFolder = QFileDialog::getExistingDirectory(
                q, txtFormat() == TxtFormat::TvmsCoordinates
                       ? (ui::english() ? "Auto Save · JPEG and TVMS TXT (no classes)"
                                        : "自动保存原图和原厂 TXT（不含类别）")
                       : "实时图像与同帧 TXT 保存位置");
            autosave->setChecked(!targetFolder.isEmpty());
            autosave->setToolTip(targetFolder);
        });

        auto *split = new QSplitter;
        split->setHandleWidth(6);
        split->setChildrenCollapsible(false);
        left->setMinimumWidth(395);
        pictureLayout->setContentsMargins(0, 0, 0, 0);
        pictureLayout->setSpacing(4);
        pictureLayout->addWidget(canvas, 1);
        tools->setSpacing(5);
        tools->setColumnStretch(1, 1);
        auto *pages = new QHBoxLayout;
        auto *overlay = new QHBoxLayout(layers);
        overlay->setContentsMargins(0, 0, 0, 0);
        auto *zoom = new QHBoxLayout;
        tools->addLayout(pages, 0, 0);
        tools->addWidget(layers, 0, 1);
        tools->addLayout(zoom, 0, 2);
        pages->addWidget(library);
        auto *saveFrame = button("保存本帧", [this] { saveCurrent(); });
        previousFrame = button("上一帧", [this] { step(-1); });
        nextFrame = button("下一帧", [this] { step(1); });
        pages->addWidget(saveFrame);
        pages->addWidget(previousFrame);
        pages->addWidget(nextFrame);
        auto *boxes = new QCheckBox("目标框");
        auto *trail = new QCheckBox("轨迹");
        boxes->setChecked(true);
        trail->setChecked(true);
        connect(boxes, &QCheckBox::toggled, this, [this](bool on) {
            canvas->displayBoxes = on;
            canvas->viewport()->update();
        });
        connect(trail, &QCheckBox::toggled, this, [this](bool on) {
            canvas->tracks = on;
            canvas->viewport()->update();
        });
        overlay->addWidget(boxes);
        overlay->addWidget(trail);
        cross->setObjectName("tofuCrosshair");
        cross->setChecked(!windowsPanel || QSettings().value("tofu/showCrosshair", true).toBool());
        canvas->crosshair = cross->isChecked();
        connect(cross, &QCheckBox::toggled, this, [this](bool enabled) {
            canvas->crosshair = enabled;
            if (windowsPanel)
                QSettings().setValue("tofu/showCrosshair", enabled);
            canvas->viewport()->update();
        });
        overlay->addWidget(windowsPanel ? follow : cross);
        overlay->addWidget(detail, 1);
        imageTools = {button("−", [this] { canvas->zoom(0.66); }),
                      button("适配", [this] { canvas->zoom(1. / canvas->factor); }),
                      button("+", [this] { canvas->zoom(1.5); })};
        for (auto *tool : imageTools)
            zoom->addWidget(tool);
        imageTools.append(saveFrame);
        pictureLayout->addLayout(tools);
        detail->setObjectName("tofuFrameDetails");
        counts->setObjectName("tofuFrameTotals");
        filter->setObjectName("tofuClassFilter");
        detail->setTextFormat(Qt::PlainText);
        detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        pictureLayout->addLayout(header);
        left->installEventFilter(this);
        split->addWidget(left);
        QWidget *gallery = new QWidget;
        auto *g = new QVBoxLayout(gallery);
        for (auto *l : {counts, folder}) {
            l->setWordWrap(true);
            l->setTextFormat(Qt::PlainText);
            l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            g->addWidget(l);
        }
        g->addWidget(filter);
        frameNotice->setObjectName("tofuFrameNotice");
        frameNotice->setAttribute(Qt::WA_TransparentForMouseEvents);
        frameNotice->setTextFormat(Qt::PlainText);
        frameNotice->setStyleSheet("background: #542e12; color: #ffe3aa; padding: 4px 8px; border-radius: 3px");
        frameNotice->move(7, 7);
        frameNotice->hide();
        follow->setChecked(true);
        connect(follow, &QCheckBox::toggled, this, [this] { updateFrameNotice(); });
        connect(follow, &QCheckBox::clicked, this, [this](bool enabled) {
            if (enabled) {
                canvas->clearDrafts();
                rebuild(true);
            }
        });

        filter->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        table->setHorizontalHeaderLabels({"图号", "框数", "图像"});
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();
        table->horizontalHeader()->setStretchLastSection(true);
        table->setColumnWidth(0, 72);
        table->setColumnWidth(1, 49);
        table->setAlternatingRowColors(true);
        g->addWidget(table, 2);
        g->addWidget(times, 1);
        connect(table, &QTableWidget::currentCellChanged, this, [this] {
            if (onlineView)
                follow->setChecked(false);
            render();
        });
        connect(filter, &QComboBox::currentIndexChanged, this, [this] {
            rebuild(onlineView && follow->isChecked());
        });
        g->addWidget(button("打开图像目录…", [this] { chooseFolder(); }));
        g->addWidget(button("导出筛选结果 CSV…", [this] { exportCsv(true); }));
        g->addWidget(button("导出全部 CSV…", [this] { exportCsv(); }));
        tabs->setObjectName("tofuPages");
        tabs->addTab(controls(), "控制/参数");
        maintenance = new MaintenancePanel(q, [this] {
            const bool active = requested && onlineView && !bandHost.isEmpty() && bandHost == hostName &&
                                socket.state() == QAbstractSocket::ConnectedState &&
                                socket.peerAddress() == QHostAddress(bandHost) && socket.peerPort() == activePort &&
                                !moving && !schedule.pending() && !schedule.active();
            const int pair = settings.value("ControlDoubleTofu6").toInt(-1);
            const int single = settings.value("ControlOneTofu6Dual").toInt(-1);
            return MaintenancePanel::Session{hostName, generation, bandEpoch, active,
                                             pair == 1 || (pair == 0 && (single == 0 || single == 1)),
                                             pair == 1 || (pair == 0 && single == 1), activePort};
        });
        connect(host, &QLineEdit::textChanged, maintenance, &MaintenancePanel::clearIdentity);
        connect(host, &QLineEdit::textChanged, maintenance, &MaintenancePanel::cancelRestartReconnect);
        connect(port, &QSpinBox::valueChanged, maintenance, &MaintenancePanel::cancelRestartReconnect);
        connect(q, &TofuPage::manualDataSession, maintenance, &MaintenancePanel::cancelRestartReconnect);
        canvas->choosePoint = [this](const QPoint &point, bool menu) { selectPoint(point, menu); };
        delayedTilt.setSingleShot(true);
        tabs->addTab(maintenance, "版本/升级");
        tabs->addTab(gallery, "目标");
        tabs->addTab(bandControls(), "波段切换");
        tabs->addTab(parameters(), "明细");
        protocol = new ProtocolPanel(
            [this] {
                const auto ip = pairedHost();
                const bool ready = !ip.isEmpty() && !maintenance->busy() && !moving && !schedule.pending() &&
                                   !schedule.active() && !positionTimeout.isActive();
                return ProtocolPanel::Session{ready ? ip + ":" + QString::number(activePort) : QString(),
                                              generation, bandEpoch, parser.nextFreshPacket(),
                                              protocolAllowed && protocolAllowed()};
            },
            [this](int type, const QJsonObject &value) { return send(type, value); });
        tabs->addTab(protocol, ui::text("透传"));
        if (ui::english()) {
            const QStringList compact{windowsPanel ? "Control/Par" : "Control",
                                      windowsPanel ? "Version/Upgrade" : "Version",
                                      "Targets", "Band", "Details", "Serial"};
            for (int i = 0; i < tabs->count(); ++i) {
                tabs->setTabToolTip(i, ui::text(tabs->tabText(i)));
                tabs->setTabText(i, compact.at(i));
            }
        }
        connect(tabs, &QTabWidget::currentChanged, this, [this] { release(); });
        if (windowsPanel)
            makeExtraMenu();
        refreshBand();
        auto *right = new QWidget;
        auto *rightLayout = new QVBoxLayout(right);
        rightLayout->setContentsMargins(0, 0, 0, 0);
        rightLayout->setSpacing(5);
        rightLayout->addWidget(tabs, 1);
        rightLayout->addWidget(position);
        position->setStyleSheet("color:#edf4fb;background:#283846;padding:3px 5px;");
        position->setTextFormat(Qt::PlainText);
        position->setObjectName("tofuConnectionState");
        position->setWordWrap(true);
        refreshPosition();
        position->setAlignment(Qt::AlignRight);
        position->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        right->setMinimumWidth(346);
        split->addWidget(right);
        split->setStretchFactor(0, 1);
        split->setSizes({950, 371});
        root->addWidget(split, 1);
    }

    void makeExtraMenu() {
        // Keep the page indices stable for direct navigation from the device
        // window and for parameter editing. The band tab is owned by refreshBand.
        auto *more = new QToolButton;
        more->setObjectName("tofuMore");
        more->setText(ui::english() ? "More" : "更多");
        more->setPopupMode(QToolButton::InstantPopup);
        auto *menu = new QMenu(more);
        more->setMenu(menu);
        tabs->setCornerWidget(more);
        for (int i : {2, 4, 5}) {
            auto *page = tabs->widget(i);
            auto *action = menu->addAction(tabs->tabText(i), this, [this, i] {
                tabs->setTabVisible(i, true);
                tabs->setCurrentIndex(i);
            });
            action->setObjectName("tofuMore" + QString::number(i));
            tabs->setTabVisible(i, false);
            connect(tabs, &QTabWidget::currentChanged, this, [this, i, page](int) {
                tabs->setTabVisible(i, tabs->currentWidget() == page);
            });
        }
    }

    void supplyPort(int value) {
        QScopedValueRollback<bool> guard(supplyingPort, true);
        port->setValue(value);
    }

    void editConnection() {
        if (requested || maintenance->busy())
            return;
        if (!q->hasPairingHandler()) {
            note(ui::text("此窗口未接入控制服务。请使用主界面登录设备。"));
            return;
        }
        const int epoch = generation;
        const QString previousIp = host->text();
        const int previousData = port->value(), previousControl = controlPort;
        QDialog dialog(q);
        dialog.setObjectName("tofuPairDialog");
        dialog.setWindowTitle(ui::text("48M 双口接入"));
        auto *form = new QFormLayout(&dialog);
        auto *address = new QLineEdit(previousIp);
        address->setObjectName("tofuPairHost");
        address->setMaxLength(32);
        form->addRow(ui::text("设备 IPv4"), address);
        auto number = [&](const QString &name, const QString &title, int current) {
            auto *field = new QSpinBox;
            field->setObjectName(name);
            field->setRange(1, 65535);
            field->setValue(current);
            form->addRow(title, field);
            return field;
        };
        auto *control = number("tofuPairControl", ui::text("AI 控制端口"), previousControl);
        auto *data = number("tofuPairData", ui::text("JSON 数据端口"), previousData);
        auto *help =
            label(ui::text("继续后记住地址和端口，再由主界面确认登录。不会记住本次密码或在启动时自动连接。"));
        help->setWordWrap(true);
        help->setMinimumWidth(330);
        form->addRow(help);
        auto *issue = label({});
        issue->setObjectName("tofuPairError");
        issue->setWordWrap(true);
        form->addRow(issue);
        auto *buttons = new QDialogButtonBox;
        auto *cancel = buttons->addButton(ui::text("取消"), QDialogButtonBox::RejectRole);
        auto *apply = buttons->addButton(ui::text("继续"), QDialogButtonBox::AcceptRole);
        apply->setObjectName("tofuPairApply");
        cancel->setObjectName("tofuPairCancel");
        form->addRow(buttons);
        // Reparenting the button box into the dialog can clear a default set too early.
        apply->setAutoDefault(false);
        apply->setDefault(false);
        cancel->setDefault(true);
        connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
        QString ip;
        connect(apply, &QPushButton::clicked, &dialog, [&] {
            ip = CameraWire::canonical(address->text());
            if (ip.isEmpty()) {
                issue->setText(ui::text("请填写单台设备的 IPv4 地址和端口"));
                address->setFocus();
                return;
            }
            if (control->value() == data->value()) {
                issue->setText(ui::text("控制端口与数据端口不能相同。"));
                data->setFocus();
                return;
            }
            dialog.accept();
        });
        if (dialog.exec() != QDialog::Accepted)
            return;
        if (generation != epoch || requested || maintenance->busy() || !q->isVisible() ||
            host->text() != previousIp || port->value() != previousData || controlPort != previousControl) {
            note(ui::text("接入目标已变化，请重新核对。"));
            return;
        }
        maintenance->cancelRestartReconnect();
        host->setText(ip);
        controlPort = control->value();
        supplyPort(data->value());
        QSettings saved;
        saved.setValue("tofu/serverIp", ip);
        saved.setValue("tofu/serverAIPort", controlPort);
        saved.setValue("tofu/serverJsonPort", port->value());
        refreshPosition();
        note(ui::text("等待主界面确认接入"));
        emit q->pairedConnectionRequested(ip, controlPort, port->value());
    }

    TargetHistory *historyWindow() {
        if (!deviceHistory)
            deviceHistory = new TargetHistory(
                q, [this] { return pairedHost(); },
                [this](const QJsonObject &obj) { return send(0x10, obj); });
        deviceHistory->bind(pairedHost());
        return deviceHistory;
    }
    QString pairedHost() const {
        if (requested && onlineView && !bandHost.isEmpty() && hostName == bandHost &&
            socket.state() == QAbstractSocket::ConnectedState &&
            socket.peerAddress() == QHostAddress(bandHost) && socket.peerPort() == activePort)
            return bandHost;
        return {};
    }
    bool bandReady() const { return dual && !pairedHost().isEmpty(); }
    bool locationExtra = false;
    void endPositionCheck(const QString &text) {
        positionTimeout.stop();
        emit q->positionResult(hostName, activePort, text, false);
    }
    void setPosition(const QString &ip, int port, double lon, double lat, const LocationOptions &options) {
        if (positionTimeout.isActive())
            return;
        if (!options.valid() || ip.isEmpty() || ip != pairedHost() || port != activePort ||
            !std::isfinite(lon) || !std::isfinite(lat) || std::abs(lon) > 180 || std::abs(lat) > 85.051128 ||
            moving || schedule.pending() || schedule.active() || QApplication::activeModalWidget()) {
            emit q->positionResult(ip, port, "会话、设备状态或坐标无效，未发送。", false);
            return;
        }
        const auto body = options.message(lon, lat);
        locationExtra = !options.empty();
        const auto epoch = bandEpoch;
        freshPositionPacket = parser.nextFreshPacket();
        expectedLocation = {lon, lat};
        if (!send(0x20, body) || epoch != bandEpoch || ip != pairedHost()) {
            emit q->positionResult(ip, port, "发送异常，设备状态未核实。", false);
            return;
        }
        positionTimeout.start(8000);
        emit q->positionResult(ip, port, "已发送，等待同值坐标上报。", true);
    }
    void checkPosition(const QJsonObject &obj) {
        if (!positionTimeout.isActive() || pairedHost().isEmpty() || parser.packets < freshPositionPacket ||
            obj.contains("Error") || !obj.contains("Latitude") || !obj.contains("Longitude"))
            return;
        auto matches = [](const QJsonValue &field, double expected, bool longitude) {
            const auto value = field.toString().trimmed().toUpper();
            static const QRegularExpression format(R"(^[0-9]{1,3}(?:\.[0-9]{1,10})?[NSEW]\z)");
            if (!format.match(value).hasMatch())
                return false;
            const auto direction = value.back();
            if (!(longitude ? QStringLiteral("EW") : QStringLiteral("NS")).contains(direction))
                return false;
            bool ok = false;
            auto magnitude = value.chopped(1).toDouble(&ok);
            if (!ok || magnitude > (longitude ? 180. : 90.))
                return false;
            if (direction == 'S' || direction == 'W')
                magnitude = -magnitude;
            return qRound64(magnitude * 1e7) == qRound64(expected * 1e7);
        };
        if (matches(obj.value("Longitude"), expectedLocation.x(), true) &&
            matches(obj.value("Latitude"), expectedLocation.y(), false))
            endPositionCheck(locationExtra ? ui::text("设备上报坐标相同，附加字段及永久保存未核实。")
                                           : ui::text("设备上报坐标相同，永久保存未核实。"));
    }
    void refreshBand() {
        const bool enabled = schedule.active();
        const bool idle = !enabled && !schedule.pending();
        bandToggle->setEnabled(enabled || (idle && bandReady()));
        bandToggle->setRunning(enabled);
        visibleBand->setEnabled(!schedule.pending() && bandReady());
        irStart->setEnabled(idle);
        irEnd->setEnabled(idle);
        tabs->setTabVisible(3, dual);
        if (dual && !bandReady())
            bandNote->setText("需通过同一设备的已授权 8888 会话联动启动数据通道。");
    }
    void haltBand(const QString &reason) {
        bandTimer.stop();
        if (!schedule.active())
            return;
        schedule.stop();
        bandNote->setText(reason);
        refreshBand();
    }
    void resetMotionSession() {
        release();
        delayedTilt.stop();
        selectedAt.invalidate();
        // Position picking starts on press but commits on release.
        canvas->pressed = {-1, -1};
        canvas->pressImage->dismiss();
        canvas->clearPoint();
        poseAt.invalidate();
        peerPoseAt.invalidate();
    }
    void resetBand() {
        resetMotionSession();
        if (protocol)
            protocol->reset();
        if (positionTimeout.isActive())
            endPositionCheck("会话中断，设备坐标未核实。");
        emit q->positionSession({}, 0);
        if (minPixels && recognition) {
            minPixels->setText("—");
            recognition->setText("—");
        }
        if (deviceHistory)
            deviceHistory->detach();
        maintenance->lostAuthorization();
        ++bandEpoch;
        bandTimer.stop();
        ackTimer.stop();
        schedule.reset();
        bandHost.clear();
        controlMode = -1;
        refreshMode();
        refreshBand();
        refreshPosition();
    }
    void bindBand(const QString &ip, bool ready) {
        resetBand();
        if (ready && requested && onlineView && hostName == QHostAddress(ip).toString() &&
            (socket.state() == QAbstractSocket::ConnectedState ||
             socket.state() == QAbstractSocket::ConnectingState)) {
            bandHost = hostName;
            bandNote->setText("已绑定 " + bandHost + "，自动切换未启用");
        }
        if (deviceHistory)
            deviceHistory->bind(pairedHost());
        if (!pairedHost().isEmpty())
            emit q->positionSession(pairedHost(), activePort);
        refreshBand();
        refreshPosition();
    }
    bool foreground() const {
        return q->isVisible() && q->window()->isActiveWindow() &&
               QGuiApplication::applicationState() == Qt::ApplicationActive;
    }
    void requestBand(int code) {
        if (!code || !bandReady() || code != schedule.pending())
            return;
        bandNote->setText(QString("已请求 %1，等待 8888 回读").arg(code == 1 ? "红外" : "可见光"));
        ackTimer.start(20000);
        refreshBand();
        emit q->bandRequested(bandHost, code);
    }
    void checkBand(QTime now, bool hasFocus) {
        if (!bandReady() || !hasFocus) {
            haltBand("会话或焦点已变更，自动切换停止");
            return;
        }
        requestBand(schedule.next(now));
    }
    void finishBand(const QString &ip, int code, bool ok) {
        if (!bandReady() || QHostAddress(ip).toString() != bandHost || !schedule.finish(code, ok))
            return;
        ackTimer.stop();
        if (!ok) {
            bandTimer.stop();
            bandNote->setText("设备未确认请求，已停止调度。请检查设备回读。");
        } else {
            const QString status = schedule.active() ? "定时运行中" : "定时已停止";
            bandNote->setText(QString("%1 · 已回读 %2").arg(status, code == 1 ? "红外组" : "可见光组"));
        }
        refreshBand();
    }
    void confirmBand(bool enable) {
        if (!bandReady() || schedule.pending())
            return;
        const auto from = irStart->time(), until = irEnd->time();
        if (enable && from == until) {
            bandNote->setText("开始和结束时间需不同");
            return;
        }
        const int token = bandEpoch;
        const auto address = bandHost;
        haltBand("自动切换已停止");
        const QString action =
            enable
                ? QString(
                      "每天 %1 至 %2 请求红外组 01，其余时段请求可见光组 02。按本机时间，每 60 秒检查一次。")
                      .arg(from.toString("HH:mm:ss"), until.toString("HH:mm:ss"))
                : QString("停止定时，并立即请求切回可见光组 02。");
        const auto choice = QMessageBox::question(
            q, "确认波段切换",
            address + "\n" + action + "\n此操作会通过 8888 更改设备模型选项。请确认当前机型支持。",
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (choice != QMessageBox::Yes || !bandReady() || token != bandEpoch || bandHost != address)
            return;
        if (enable) {
            if (!schedule.arm(from, until))
                return;
            bandTimer.start(60000);
            bandNote->setText("运行中 · 约一分钟后首次检查。切离窗口或退出 48M 页会停止。");
            refreshBand();
        } else if (schedule.requestVisible())
            requestBand(2);
    }
    QWidget *bandControls() {
        auto *pane = new QWidget;
        auto *layout = new QVBoxLayout(pane);
        auto *group = new QGroupBox("自动波段切换");
        auto *form = new QFormLayout(group);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setHorizontalSpacing(24);
        form->addRow("开启 / 关闭", bandToggle);
        irStart->setObjectName("tofuIRStart");
        irEnd->setObjectName("tofuIREnd");
        for (auto *field : {irStart, irEnd}) {
            const auto key = "tofu/" + field->objectName();
            const auto saved = QSettings().value(key).toTime();
            if (saved.isValid())
                field->setTime(saved);
            field->setDisplayFormat("HH:mm:ss");
            connect(field, &QTimeEdit::timeChanged, this, [key](const QTime &time) {
                QSettings().setValue(key, time);
            });
        }
        form->addRow("红外运行开始时间", irStart);
        form->addRow("红外运行结束时间", irEnd);
        layout->addWidget(group);
        auto *explain = label(
            "按本机时区计算，包含两端，支持跨午夜。每 60 秒检查一次。时段内为红外组，时段外为可见光组。");
        for (auto *item : {explain, bandNote}) {
            item->setWordWrap(true);
            item->setTextFormat(Qt::PlainText);
            layout->addWidget(item);
        }
        layout->addWidget(visibleBand);
        layout->addStretch();
        bandTimer.setTimerType(Qt::PreciseTimer);
        ackTimer.setSingleShot(true);
        connect(bandToggle, &QPushButton::clicked, this, [this] {
            if (schedule.active())
                haltBand("已停止调度，不改变当前波段");
            else
                confirmBand(true);
        });
        connect(visibleBand, &QPushButton::clicked, this, [this] { confirmBand(false); });
        connect(&bandTimer, &QTimer::timeout, this,
                [this] { checkBand(QTime::currentTime(), foreground()); });
        connect(&ackTimer, &QTimer::timeout, this, [this] {
            resetBand();
            bandNote->setText("回读超时，已取消授权绑定。请重新建立联动会话。");
        });
        return pane;
    }

    QWidget *controls() {
        auto *container = new QWidget;
        auto *body = new QVBoxLayout(container);
        body->setContentsMargins(6, 4, 6, 4);
        body->setSpacing(4);
        auto *ai = new QHBoxLayout;
        ai->addWidget(label(windowsPanel && ui::english() ? "AI-Mode" : "AI 模式"));
        mode->setObjectName("tofuMode");
        mode->setPlaceholderText("未回读");
        if (windowsPanel)
            mode->addItems(ui::english() ? QStringList{"Close", "Detection"} : QStringList{"关闭", "识别"});
        else
            mode->addItems({"关闭识别", "识别"});
        mode->setCurrentIndex(-1);
        connect(mode, &QComboBox::activated, this, [this](int i) {
            mode->setCurrentIndex(lastMode);
            confirm(3, {{"ControlType", "SetWorkMode"}, {"SetWorkMode", i}},
                    i ? "开启识别" : "关闭识别");
        });
        ai->addWidget(mode, 1);
        ai->addWidget(button("读取参数", [this] { send(5); send(12); send(14); }));
        body->addLayout(ai);

        auto *group = new QGroupBox(windowsPanel && ui::english() ? "PTZ" : "云台运动");
        auto *motion = new QVBoxLayout(group);
        motion->setContentsMargins(6, 7, 6, 3);
        motion->setSpacing(4);
        auto *slide = new QSlider(Qt::Horizontal);
        slide->setObjectName("tofuSpeedSlider");
        slide->setRange(0, 63);
        speed->setRange(0, 63);
        connect(slide, &QSlider::valueChanged, speed, &QSpinBox::setValue);
        connect(speed, &QSpinBox::valueChanged, slide, &QSlider::setValue);
        speed->setObjectName("tofuSpeed");
        speed->setValue(QSettings().value("tofu/handSpeed", 13).toInt());
        connect(speed, &QSpinBox::valueChanged, this, [](int value) {
            QSettings().setValue("tofu/handSpeed", value);
        });
        auto *top = new QHBoxLayout;
        if (windowsPanel) {
            ai->addWidget(arm);
            auto *protocolChoice = new SettingChoice;
            protocolChoice->setObjectName("tofuPtzProtocol");
            protocolChoice->addItems({"Pelco-D", "LPP"});
            const QString hint = ui::english()
                                     ? "Only Pelco-D movement is available. LPP is not supported."
                                     : "仅支持 Pelco-D 运动控制。暂不支持 LPP。";
            protocolChoice->setToolTip(hint);
            protocolChoice->setItemData(1, hint, Qt::ToolTipRole);
            // The 48M motion path encodes Pelco-D only. Never fall back to
            // those commands for an unsupported protocol.
            if (auto *model = qobject_cast<QStandardItemModel *>(protocolChoice->model()))
                model->item(1)->setEnabled(false);
            else
                protocolChoice->setEnabled(false);
            auto *caption = label(ui::english() ? "Protocol" : "协议");
            caption->setBuddy(protocolChoice);
            top->addWidget(caption);
            top->addWidget(protocolChoice);
        } else
            top->addWidget(arm);
        top->addWidget(label("速度"));
        top->addWidget(slide, 1);
        top->addWidget(speed);
        motion->addLayout(top);
        auto *pad = new QWidget;
        pad->setEnabled(false);
        arm->setEnabled(false);
        arm->setObjectName("tofuArm");
        arm->setToolTip("确认现场安全后启用。按住移动，松开停止，单次最多 2 秒。");
        connect(arm, &QCheckBox::toggled, pad, &QWidget::setEnabled);
        connect(arm, &QCheckBox::toggled, this, [this](bool enabled) {
            if (!enabled) {
                delayedTilt.stop();
                canvas->clearPoint();
                release();
            }
        });
        connect(&socket, &QTcpSocket::stateChanged, this, [this](QAbstractSocket::SocketState state) {
            const bool online = state == QAbstractSocket::ConnectedState;
            arm->setEnabled(online);
            if (!online)
                arm->setChecked(false);
        });
        auto *horizontal = new QHBoxLayout(pad);
        horizontal->setContentsMargins(0, 0, 0, 0);
        auto *buttons = new QGridLayout;
        buttons->setSpacing(3);
        auto configurePadButton = [](QPushButton *b) {
            // Keyboard control must go through the authorized motion filter.
            b->setFocusPolicy(Qt::NoFocus);
            b->setAutoRepeat(false);
            b->setProperty("moveKey", true);
            b->setFixedSize(35, 27);
        };
        auto direction = [&](QString name, int row, int col, int code) {
            auto *b = new QPushButton(name);
            configurePadButton(b);
            b->setObjectName("tofuMove" + QString::number(code));
            b->setAccessibleName(code == 8 ? "上" : code == 16 ? "下" : code == 4 ? "左" : "右");
            b->setToolTip("按住移动，松开停止，单次最多 2 秒");
            b->installEventFilter(this);
            connect(b, &QPushButton::pressed, this, [this, b, code] {
                delayedTilt.stop();
                canvas->clearPoint();
                release();
                const int v = speed->value();
                moving = send(3, pelco(code, code < 8 ? v : 0, code < 8 ? 0 : v));
                if (moving) {
                    heldButton = b;
                    hold.start(2000);
                }
            });
            connect(b, &QPushButton::released, this, [this, b] {
                if (heldButton == b)
                    release();
            });
            buttons->addWidget(b, row, col);
        };
        direction("▲", 0, 1, 8);
        direction("▼", 2, 1, 16);
        direction("◀", 1, 0, 4);
        direction("▶", 1, 2, 2);
        auto *stop = button("■", [this] { release(true); });
        configurePadButton(stop);
        stop->setObjectName("tofuMoveStop");
        stop->setToolTip("停止");
        buttons->addWidget(stop, 1, 1);
        horizontal->addLayout(buttons);
        horizontal->addSpacing(8);
        auto *actions = new QGridLayout;
        actions->setSpacing(4);
        actions->addWidget(button("水平归零", [this] { confirm(3, pelco(0x4b), "水平归零"); }), 0, 0);
        actions->addWidget(button("垂直归零", [this] { confirm(3, pelco(0x4d), "垂直归零"); }), 0, 1);
        auto *zoom = new QDoubleSpinBox;
        zoom->setRange(1.0, 100.0);
        zoom->setSuffix(" ×");
        actions->addWidget(zoom, 1, 0);
        actions->addWidget(button("变倍", [this, zoom] {
            const int n = qRound(zoom->value() * 100);
            confirm(3, pelco(0x5f, n >> 8, n & 255), "按主程序的倍率编码发送给地址 01，设备支持情况待核实。");
        }), 1, 1);
        actions->addWidget(button("雨刷 ＋", [this] { confirm(3, pelco(0x09, 0, 1), "开启雨刷"); }), 2, 0);
        actions->addWidget(button("雨刷 −", [this] { confirm(3, pelco(0x0b, 0, 1), "关闭雨刷"); }), 2, 1);
        horizontal->addLayout(actions, 1);
        auto *point = button("定位到点击位置", [this] { moveToPoint(); });
        point->setObjectName("tofuPointPosition");
        actions->addWidget(point, 3, 0, 1, 2);
        motion->addWidget(pad);
        body->addWidget(group);

        shield = new QGroupBox("屏蔽区域设置");
        shield->setObjectName("tofuShield");
        auto *grid = new QGridLayout(shield);
        grid->setContentsMargins(6, 7, 6, 3);
        grid->setSpacing(4);
        auto startRegion = [this](Canvas::Region mode) {
            if (canvas->previewImage.isNull()) {
                if (windowsPanel && !requested && mode == Canvas::Mask) {
                    // An empty viewport can enter and leave draw mode, but it
                    // has no image coordinates. A new source clears the draft.
                    canvas->startDrawing(mode);
                    return true;
                }
                note("请先接收设备图像或打开本地图片");
                return false;
            }
            if (onlineView) {
                follow->setChecked(false);
                if (current() < 0 || displayed.sequence != frames.at(current()).sequence) {
                    note("图像正在更新，请待显示完成后再绘制");
                    return false;
                }
            }
            canvas->startDrawing(mode);
            return true;
        };
        auto *draw = button("开始绘制区域", [this, startRegion] {
            if (canvas->drawMode == Canvas::Mask) {
                canvas->startDrawing(Canvas::Off);
                note(canvas->previewImage.isNull() ? ui::text("未连接") : ui::text("已结束绘制。写入区域前请核对草稿"));
            } else if (startRegion(Canvas::Mask)) {
                note(canvas->previewImage.isNull() ? ui::text("请先接收设备图像或打开本地图片")
                                                   : ui::text("双击开始，单击加点，双击末点完成。也可直接单击绘制 3–8 点。"));
            }
        });
        draw->setObjectName("tofuMaskDraw");
        auto *toolsRow = new QHBoxLayout;
        toolsRow->setSpacing(3);
        toolsRow->addWidget(draw);
        auto *toggleFence = new QPushButton("检测区");
        toggleFence->setObjectName("tofuFenceToggle");
        toggleFence->setCheckable(true);
        toggleFence->setToolTip("展开或收起检测区草稿。仅在本机预览。");
        if (!windowsPanel)
            toolsRow->addWidget(toggleFence);
        grid->addLayout(toolsRow, 0, windowsPanel ? 1 : 0);
        auto *clearMask = button("清空区域", [this] {
            confirm(15, {{"ControlType", "SetIgnoreArea"}, {"IgnoreArea", QJsonObject{{"AreaItem", 0}}}},
                    "清空设备的屏蔽区域");
        });
        clearMask->setObjectName("tofuMaskClear");
        if (windowsPanel && ui::english())
            clearMask->setText("Clear All Areas");
        grid->addWidget(clearMask, 0, windowsPanel ? 0 : 1);
        auto *hide = new QPushButton("隐藏区域");
        hide->setObjectName("tofuMaskHide");
        if (windowsPanel && ui::english())
            hide->setText("Hide");
        hide->setCheckable(true);
        connect(hide, &QPushButton::toggled, this, [this, hide](bool hidden) {
            canvas->displayZones = !hidden;
            QSettings().setValue("tofu/showShieldArea", !hidden);
            if (windowsPanel && ui::english())
                hide->setText(hidden ? "Show" : "Hide");
            else
                hide->setText(hidden ? "显示区域" : "隐藏区域");
            canvas->viewport()->update();
        });
        hide->setChecked(!QSettings().value("tofu/showShieldArea", true).toBool());
        grid->addWidget(hide, 0, 2);
        auto *cancelMask = button("取消绘制", [this] { canvas->clearDrafts(); });
        grid->addWidget(cancelMask, 1, 0);
        auto *writeMask = button("写入区域", [this] {
            if (canvas->hasFence() || canvas->choosingVertex() || canvas->drawing.size() < 3 || !onlineView) {
                note("请在当前连接的图像上绘制 3–8 个点");
                return;
            }
            QJsonArray vertices;
            for (const auto &pt : canvas->drawing)
                vertices.append(QJsonObject{{"X", int(pt.x())}, {"Y", int(pt.y())}});
            QJsonObject zone{{"AreaItem", 1}, {"AreaPoint", vertices}};
            confirm(15, {{"ControlType", "SetIgnoreArea"}, {"AreaCount", 1},
                         {"IgnoreArea", QJsonArray{zone}}}, "替换设备上的屏蔽区");
        });
        grid->addWidget(writeMask, 1, 1);
        grid->addWidget(button("读取区域", [this] { send(14); }), 1, 2);
        readAreaOnFrame->setObjectName("tofuAreaOnFrame");
        readAreaOnFrame->setEnabled(false);
        if (windowsPanel && ui::english())
            readAreaOnFrame->setText("Read per frame");
        readAreaOnFrame->setToolTip(
            ui::text("仅在控制页处于前台时，每收到一张实时图片就读取一次屏蔽区域。断开后自动取消。"));
        if (windowsPanel)
            grid->addWidget(toggleFence, 2, 2);
        grid->addWidget(readAreaOnFrame, 2, 0, 1, windowsPanel ? 2 : 3);
        body->addWidget(shield);

        auto *fence = new QGroupBox("检测区草稿（仅本机）");
        fence->setObjectName("tofuFence");
        auto *local = new QGridLayout(fence);
        auto *hint = label({});
        hint->setWordWrap(true);
        hint->setObjectName("tofuFenceHint");
        auto *drawFence = button("开始绘制围栏", [this, startRegion] {
            if (canvas->drawMode == Canvas::Fence) {
                canvas->startDrawing(Canvas::Off);
                note("已清除本机检测区草稿。");
            } else if (startRegion(Canvas::Fence)) {
                note("检测区仅供本机预览，超过 6 点时移除最早的点。");
            }
        });
        drawFence->setObjectName("tofuFenceDraw");
        auto *clearFence = button("清除本机草稿", [this] {
            if (canvas->hasFence()) {
                canvas->clearDrafts();
                note("已清除本机检测区草稿。");
            }
        });
        clearFence->setObjectName("tofuFenceClear");
        auto *count = label({});
        count->setObjectName("tofuFenceCount");
        auto *pixels = label({});
        pixels->setObjectName("tofuFencePixels");
        pixels->setTextFormat(Qt::PlainText);
        pixels->setWordWrap(true);
        pixels->setTextInteractionFlags(Qt::TextSelectableByMouse);
        local->addWidget(drawFence, 0, 0);
        local->addWidget(clearFence, 0, 1);
        local->addWidget(count, 0, 2);
        local->addWidget(hint, 1, 0, 1, 3);
        local->addWidget(pixels, 2, 0, 1, 3);
        auto *draft = new QPlainTextEdit;
        draft->setObjectName("tofuFenceMessage");
        draft->setReadOnly(true);
        draft->setFixedHeight(84);
        draft->setToolTip(ui::text("检测区从 (1,1) 起算。仅预览 0x06，不写入设备。"));
        local->addWidget(draft, 3, 0, 1, 3);
        body->addWidget(fence);
        fence->hide();
        connect(toggleFence, &QPushButton::toggled, this, [this, fence](bool open) {
            if (!open && canvas->hasFence())
                canvas->clearDrafts();
            fence->setVisible(open);
            if (open)
                QTimer::singleShot(0, fence, [this, fence] { controlScroll->ensureWidgetVisible(fence); });
        });
        canvas->drawingChanged = [this, draw, drawFence, clearFence, clearMask, cancelMask, writeMask, count,
                                  hint, pixels, draft] {
            const bool localOnly = canvas->hasFence();
            const bool active = canvas->drawMode == Canvas::Fence;
            if (windowsPanel && ui::english())
                draw->setText(canvas->drawMode == Canvas::Mask ? "End Draw Area" : "Draw Area");
            else
                draw->setText(canvas->drawMode == Canvas::Mask ? "结束绘制区域" : "开始绘制区域");
            drawFence->setText(active ? "结束绘制围栏" : "开始绘制围栏");
            clearFence->setEnabled(localOnly);
            clearMask->setEnabled(!localOnly);
            cancelMask->setEnabled(!localOnly);
            writeMask->setEnabled(!localOnly && !canvas->choosingVertex());
            count->setText(QString::number(canvas->localFence.size()) + " / 6");
            QStringList points;
            for (const QPointF &point : std::as_const(canvas->localFence))
                points << QString("%1\u00a0(%2,\u00a0%3)")
                              .arg(points.size() + 1)
                              .arg(int(point.x()))
                              .arg(int(point.y()));
            pixels->setText(ui::text("原图坐标  %1").arg(points.join("   ")));
            pixels->setVisible(!points.isEmpty());
            draft->clear();
            const auto &shape = canvas->localFence;
            const bool complete =
                active && !canvas->choosingVertex() && shape.size() >= 3 && shape.size() <= 6 &&
                std::all_of(shape.cbegin(), shape.cend(),
                            [this](const QPointF &point) { return canvas->imagePoint(point); });
            if (complete) {
                QJsonArray vertices;
                for (auto point : shape)
                    vertices.append(QJsonObject{{"X", int(point.x()) + 1}, {"Y", int(point.y()) + 1}});
                const QJsonObject zone{{"AreaItem", 1}, {"AreaPoint", vertices}};
                const QJsonObject body{{"ControlType", "SetAreaDot"}, {"WarnArea", zone}};
                draft->setPlainText(QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact)));
            }
            draft->setVisible(complete);
            if (!active)
                hint->setText("切换绘制模式、切换画面或收起检测区会清除草稿。");
            else if (canvas->incompleteFence)
                hint->setText("不足 3 点，未生成检测区。请双击重新开始。");
            else if (!canvas->choosingVertex())
                hint->setText(points.isEmpty() ? "双击开始，单击加点，双击末点完成。共 3–6 点。"
                                               : "仅本机预览。双击可重画，结束绘制会清除草稿。");
            else if (canvas->localFence.size() == 6)
                hint->setText("已选满 6 点，再加点会移除最早的点。");
            else
                hint->setText("单击加入顶点，双击加入最后一点并预览。");
        };
        canvas->drawingChanged();

        auto *files = new QHBoxLayout;
        auto *menu = new QMenu(upload);
        upload->setObjectName("tofuUploadMenu");
        upload->setMenu(menu);
        upload->setPopupMode(QToolButton::InstantPopup);
        for (int i : {1, 0})
            menu->addAction(i ? "开启上传" : "停止上传", this, [this, i] {
                confirm(9, {{"ControlType", "ImageUpload"}, {"Upload", i}},
                        i ? "请求设备开启图片上传" : "请求设备停止图片上传");
            })->setObjectName(i ? "tofuUploadStart" : "tofuUploadStop");
        if (windowsPanel) {
            // The box and its dropdown share the same two confirmed actions.
            // Never send a request on construction, reconnect or a UI refresh.
            uploadChoice = new QCheckBox(ui::english() ? "Upload image" : "图片上传");
            uploadChoice->setObjectName("tofuUploadChoice");
            uploadChoice->setToolTip(ui::english()
                ? "Offline default or last request only. Check the device for actual upload status."
                : "仅表示离线默认选项或本次发送的请求。上传状态请以设备为准。");
            uploadChoice->setChecked(true);
            connect(uploadChoice, &QCheckBox::clicked, this, [this, menu](bool checked) {
                uploadChoice->setChecked(!checked);
                menu->actions().at(checked ? 0 : 1)->trigger();
            });
            upload->setAccessibleName(ui::text("图片上传"));
            upload->setToolTip(ui::text("图片上传"));
            upload->setArrowType(Qt::DownArrow);
            upload->setStyleSheet("QToolButton#tofuUploadMenu {padding:1px;} "
                                  "QToolButton#tofuUploadMenu::menu-indicator {image:none;}");
            files->setSpacing(4);
            files->addWidget(uploadChoice);
            cross->setAccessibleName("OSD");
            cross->setToolTip(ui::english() ? "OSD · Crosshair" : "OSD · 十字线");
            if (ui::english())
                cross->setText("OSD");
            autosave->setToolTip(ui::english() ? "Save images and recognition info" : "保存图片和识别信息");
        } else
            upload->setText("图片上传");
        files->addWidget(upload);
        files->addWidget(autosave);
        files->addWidget(windowsPanel ? cross : follow);
        body->addLayout(files);
        paramTable->setObjectName("tofuSettings");
        times->setObjectName("tofuTimes");
        if (windowsPanel && ui::english())
            paramTable->setHorizontalHeaderLabels({"Par name", "Par value"});
        else
            paramTable->setHorizontalHeaderLabels({"参数名", "参数值"});
        times->setHorizontalHeaderLabels({"序号", "接收时间"});
        guidance->setObjectName("tofuGuidance");
        if (windowsPanel && ui::english())
            guidance->setHorizontalHeaderLabels({"No.", "Guidance Time"});
        else
            guidance->setHorizontalHeaderLabels({"序号", "引导时间"});
        guidance->setColumnWidth(0, 67);
        guidance->setMinimumHeight(76);
        guidance->setToolTip("最近 10 条 Track=1 上报，双击查看同图号的缓存图像");
        for (auto *t : {paramTable, times, guidance}) {
            t->setEditTriggers(QAbstractItemView::NoEditTriggers);
            t->setSelectionMode(QAbstractItemView::SingleSelection);
            t->setSelectionBehavior(QAbstractItemView::SelectRows);
            t->verticalHeader()->hide();
            t->verticalHeader()->setMinimumSectionSize(20);
            t->verticalHeader()->setDefaultSectionSize(27);
            t->horizontalHeader()->setStretchLastSection(true);
            t->setAlternatingRowColors(true);
        }
        paramTable->setMinimumHeight(100);
        if (windowsPanel) {
            // The two tables stay in the same control pane. Reserve four
            // optical rows and three guidance rows at the active font size.
            const int rowHeight = qMax(22, paramTable->fontMetrics().height() + 4);
            for (auto *t : {paramTable, guidance}) {
                t->verticalHeader()->setDefaultSectionSize(rowHeight);
                t->setMinimumHeight(t->horizontalHeader()->sizeHint().height() +
                                    (t == paramTable ? 4 : 3) * rowHeight + 2 * t->frameWidth());
            }
        }
        times->setMinimumHeight(76);
        paramTable->setColumnWidth(0, 192);
        times->setColumnWidth(0, 67);
        connect(paramTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
            if (paramTable->isRowHidden(row))
                return;
            const auto cell = paramTable->item(row, 1);
            if (cell == minPixels || cell == recognition) {
                const auto ip = pairedHost();
                if (ip.isEmpty() || maintenance->busy())
                    return note("请先登录同一设备的控制口，并联动连接数据通道");
                emit q->thresholdDetailsRequested(ip);
                return;
            }
            const auto field = paramTable->item(row, 0)->data(Qt::UserRole);
            const int index = key->findData(field);
            if (index < 0) {
                note("此项仅供回读");
                return;
            }
            key->setCurrentIndex(index);
            tabs->setCurrentIndex(4);
            if (field == "PtBaudRate")
                baudRate->setFocus();
            else
                value->setFocus();
        });
        for (auto *history : {times, guidance})
            connect(history, &QTableWidget::cellDoubleClicked, this, [this, history](int row, int) {
                auto *item = history->item(row, 0);
                if (!item)
                    return;
                const auto n = item->data(Qt::UserRole).toULongLong();
                for (int k = 0; k < table->rowCount(); ++k) {
                    const int index = table->item(k, 0)->data(Qt::UserRole).toInt();
                    if (n && index >= 0 && index < frames.size() && frames[index].sequence == n) {
                        follow->setChecked(false);
                        table->setCurrentCell(k, 0);
                        return;
                    }
                }
                note("未找到同帧图像，请检查接收状态、缓存和目标筛选");
            });
        body->addWidget(paramTable, 2);
        body->addWidget(guidance, 1);
        controlScroll->setWidgetResizable(true);
        controlScroll->setWidget(container);
        controlScroll->setFrameShape(QFrame::NoFrame);
        return controlScroll;
    }

    void refreshPosition() {
        auto angle = [this](const QString &field) {
            const auto v = settings.value(field);
            return v.isDouble() ? QString::number(v.toDouble(), 'f', 1) : QStringLiteral("—");
        };
        const auto aiMode = lastMode < 0    ? QString("—")
                            : lastMode      ? ui::text("识别")
                            : ui::english() ? QString("Off")
                                            : QString("关闭");
        const bool connected = requested && onlineView && socket.state() == QAbstractSocket::ConnectedState;
        const auto channelState = !requested                 ? ui::text("未连接")
                                  : !onlineView              ? ui::text("等待重连")
                                  : !connected               ? ui::text("连接中…")
                                  : sawMessage || sawPicture ? ui::text("已接收")
                                                             : ui::text("已连接");
        const auto aiState = pairedHost().isEmpty() ? ui::text("未绑定") : ui::text("已认证");
        const QString format = windowsPanel && ui::english()
            ? "PAN: %1    TILT: %2    %3 %4\nJson status: %5 · %6    AI Status: %7 · %8"
            : "PAN %1    TILT %2    %3 %4\nJSON %5 · %6    AI %7 · %8";
        position->setText(format
                              .arg(angle("PTZInfoH"), angle("PTZInfoV"), ui::text("模式"), aiMode)
                              .arg(port->value())
                              .arg(channelState)
                              .arg(controlPort)
                              .arg(aiState));
        position->setToolTip(position->text());
    }

    bool fieldAvailable(const QString &field) const {
        if (field == "PtBaudRate" || field == "PTZSerialportServerAddr")
            return settings.value("HavePtAngle").toBool();
        const int pair = settings.value("ControlDoubleTofu6").toInt(-1);
        if (field == "Tofu6IPAddr_IR")
            return pair == 1;
        if (field.endsWith("_IR") || field.startsWith("Tofu6IR"))
            return pair == 1 || (pair == 0 && settings.value("ControlOneTofu6Dual").toInt(-1) == 1);
        return true;
    }

    void refreshMode() {
        // 0B09 uses 00/02, whereas WorkMode uses 00/01. Prefer an actual JSON
        // readback. A control-port mode cannot confirm a JSON write.
        const bool fromData = settings.contains("WorkMode");
        lastMode = fromData ? settings.value("WorkMode").toInt(-1) : controlMode;
        if (lastMode != 0 && lastMode != 1)
            lastMode = -1;
        mode->setCurrentIndex(lastMode);
        mode->setToolTip(lastMode < 0 ? ui::text("未回读")
                         : fromData   ? ui::text("来自 JSON 数据通道的模式回读")
                                      : ui::text("来自 AI 控制通道的模式回读，等待 JSON 数据。"));
    }

    void refreshSettings() {
        refreshMode();
        for (int i = 0; i < paramTable->rowCount(); ++i) {
            auto *cell = paramTable->item(i, 1);
            if (cell == minPixels || cell == recognition)
                continue;
            auto field = paramTable->item(i, 0)->data(Qt::UserRole).toString();
            const bool available = fieldAvailable(field);
            if (paramTable->isRowHidden(i) == available) {
                paramTable->setRowHidden(i, !available);
                const int index = key->findData(field);
                if (index >= 0) {
                    auto *model = qobject_cast<QStandardItemModel *>(key->model());
                    if (model)
                        model->item(index)->setEnabled(available);
                    if (!available && index == key->currentIndex())
                        key->setCurrentIndex(-1);
                }
            }
            if (field == "Tofu6IPAddr_IR" && settings.contains("Tofu6IpAddr_IR"))
                field = "Tofu6IpAddr_IR";
            const auto val = settings.value(field);
            auto text = val.toVariant().toString();
            if (field == "PtBaudRate") {
                const auto index = val.toInt(-1);
                text = index == 0 || index == 1 ? baudRate->itemText(index) : QString{};
            }
            // The vendor's offline placeholders are display-only. Never put
            // them into settings, the editor, or the pose calculation.
            const auto offline = cell->data(Qt::UserRole).toString();
            if (!requested && settings.isEmpty() && !offline.isEmpty()) {
                cell->setText((ui::english() ? "Ref. " : "参考 ") + offline);
                cell->setToolTip(ui::english() ? "Offline reference only. No device reading received."
                                               : "原厂离线界面参考值，当前没有设备回读。");
                continue;
            }
            cell->setText(text.isEmpty() ? "—" : text);
            cell->setToolTip(field + "  " + text);
        }
        refreshPosition();
    }

    void initFields() {
        auto add = [this](const QString &field, const QString &title, bool editable = true) {
            const int row = paramTable->rowCount();
            paramTable->insertRow(row);
            const QString caption = ui::text(title);
            auto *cell = new QTableWidgetItem(caption);
            cell->setToolTip(field + ui::text(editable ? "  ·  双击修改" : "  ·  只读"));
            cell->setData(Qt::UserRole, field);
            paramTable->setItem(row, 0, cell);
            paramTable->setItem(row, 1, new QTableWidgetItem);
            if (editable)
                key->addItem(caption, field);
        };
        auto optical = [&](const QString &field, const QString &name, const QString &english,
                           const QString &reference) {
            add(field, windowsPanel && ui::english() ? english : name);
            if (windowsPanel)
                paramTable->item(paramTable->rowCount() - 1, 1)->setData(Qt::UserRole, reference);
        };
        optical("Tofu7PixSize", "tofu7 相机像元尺寸", "tofu7 Pixel size", "0.8");
        optical("Tofu7MinFocalLength", "tofu7 相机最小焦距", "tofu7 min focal length", "12");
        optical("Tofu6PixSize", "tofu6 相机像元尺寸", "tofu6 Pixel size", "0.0");
        optical("Tofu6MinFocalLength", "tofu6 相机最小焦距", "tofu6 min focal length", "0");
        add("Tofu6ExpectedSize", "tofu6 相机期望像素数量");
        for (QString suffix : QStringList{"", "_IR"})
            for (QString side : QStringList{"Min", "Max"})
                for (QString axis : QStringList{"X", "Y"})
                    add(side + "ZoomOffset" + axis + suffix,
                        ui::english() ? QString("%1 %2 zoom %3 offset (°)")
                                            .arg(suffix.isEmpty() ? "Visible" : "IR",
                                                 side == "Min" ? "low" : "high", axis)
                                      : QString("%1%2倍焦距 %3 偏移 (度)")
                                            .arg(suffix.isEmpty() ? "可见光" : "红外",
                                                 side == "Min" ? "低" : "高", axis));
        add("PTZSerialportServerAddr", "云台串口服务器 IP");
        add("Tofu6IPAddr", "tofu6 可见光 IP");
        add("Tofu6IPAddr_IR", "tofu6 红外 IP");
        add("PtBaudRate", "云台串口波特率");
        auto threshold = [&](const QString &title) {
            add({}, title, false);
            const int row = paramTable->rowCount() - 1;
            auto *cell = paramTable->item(row, 1);
            cell->setText("—");
            for (int column : {0, 1})
                paramTable->item(row, column)->setToolTip(ui::text("8888 · 0B 34  双击进入设备识别阈值设置"));
            return cell;
        };
        minPixels = threshold("识别 Min 像素阈值");
        recognition = threshold("识别阈值");
        add("Tofu6IRPixSize", "tofu6 红外像元尺寸", false);
        add("Tofu6IRMinFocalLength", "tofu6 红外最小焦距", false);
        add("MinZoom", "可见光最低倍率", false);
        add("MaxZoom", "可见光最高倍率", false);
        add("MinZoom_IR", "红外最低倍率", false);
        add("MaxZoom_IR", "红外最高倍率", false);
        add("ZoomInfo", "当前倍率", false);
        add("ControlDoubleTofu6", "双机联动", false);
        add("ControlOneTofu6Dual", "单机双光", false);
        baudRate->setObjectName("tofuBaudRate");
        baudRate->setPlaceholderText("请选择波特率");
        baudRate->addItems({"9600", "115200"});
        baudRate->setCurrentIndex(-1);
        baudRate->hide();
        key->setPlaceholderText("请选择参数");
        connect(key, &QComboBox::currentIndexChanged, this, [this] {
            const bool baud = key->currentData().toString() == "PtBaudRate";
            value->clear();
            value->setVisible(!baud);
            baudRate->setCurrentIndex(-1);
            baudRate->setVisible(baud);
        });
        refreshSettings();
    }

    QWidget *parameters() {
        auto *pane = new QWidget;
        auto *layout = new QVBoxLayout(pane);
        layout->addWidget(button("读取当前参数", [this] {
            send(5);
            send(12);
            send(14);
        }));
        report->setReadOnly(true);
        report->setPlaceholderText("设备返回的工作模式、联动参数及镜头状态");
        layout->addWidget(report, 1);
        initFields();
        key->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        key->setMinimumContentsLength(14);
        key->setObjectName("tofuField");
        value->setObjectName("tofuNewValue");
        value->setPlaceholderText("填写单项新值");
        layout->addWidget(key);
        layout->addWidget(value);
        layout->addWidget(baudRate);
        auto *apply = button("确认并写入此项", [this] {
            const auto field = key->currentData().toString(), s = value->text().trimmed();
            if (field.isEmpty() || !fieldAvailable(field))
                return note("请选择当前设备支持的参数");
            QJsonValue v;
            if (field == "PtBaudRate") {
                const int index = baudRate->currentIndex();
                if (index < 0 || index > 1)
                    return note("请选择 9600 或 115200");
                if (settings.value(field).toInt(-1) == index)
                    return note("波特率与设备回读相同");
                v = index;
            } else if (field.contains("Addr")) {
                const auto ip = CameraWire::canonical(s);
                if (ip.isEmpty()) {
                    note("请填写 IPv4 地址");
                    return;
                }
                v = ip;
            } else {
                bool ok;
                const auto n = s.toDouble(&ok);
                if (!ok || !std::isfinite(n) || qAbs(n) > 10000000 || (!field.contains("Offset") && n <= 0)) {
                    note("请核对参数值");
                    return;
                }
                if (field == "Tofu6ExpectedSize" && std::floor(n) != n) {
                    note("此参数必须是整数");
                    return;
                }
                v = field == "Tofu6ExpectedSize" ? n : std::round(n * 10) / 10;
                if (!field.contains("Offset") && v.toDouble() <= 0)
                    return note("参数保留一位小数后须为正数");
            }
            const auto text = field == "PtBaudRate" ? "云台串口波特率 = " + baudRate->currentText()
                                                     : field + " = " + v.toVariant().toString();
            confirm(13, {{"ControlType", "48MTofu7Setting"}, {field, v}}, text, field);
        });
        apply->setObjectName("tofuWriteField");
        layout->addWidget(apply);
        return pane;
    }

    bool pointReady(bool calibrate) const {
        // Following a category may show its last match long after another frame arrived.
        // Use the local arrival sequence: camera frame IDs can be reused.
        if (!displayed.sequence || displayed.sequence != shots || !displayed.receivedAt.isValid() ||
            displayed.receivedAt.elapsed() > 5000)
            return false;
        if (!requested || !onlineView || hostName.isEmpty() || hostName != bandHost || moving ||
            maintenance->busy() || schedule.active() || schedule.pending() ||
            socket.state() != QAbstractSocket::ConnectedState ||
            socket.peerAddress() != QHostAddress(hostName) || !arm->isChecked() || canvas->drawMode ||
            !canvas->drawing.isEmpty() || !canvas->localFence.isEmpty() || !follow->isChecked() ||
            canvas->previewImage.isNull() || canvas->sourceSize != Alignment::sensor || !poseAt.isValid() ||
            poseAt.elapsed() > 5000)
            return false;
        if (calibrate && (!peerPoseAt.isValid() || peerPoseAt.elapsed() > 5000))
            return false;
        return Alignment::valid(settings, calibrate);
    }
    void selectPoint(const QPoint &point, bool menu) {
        if (!onlineView || (!menu && !arm->isChecked()))
            return;
        if (!pointReady(menu)) {
            note("请启用云台，并核对联动授权、原生 48M 图像、跟随与镜头位姿");
            return;
        }
        const auto pos = Alignment::pose(settings, point);
        if (!menu) {
            canvas->marked = point;
            canvas->marker = QString("tofu7 (%1, %2)").arg(pos.x(), 0, 'f', 2).arg(pos.y(), 0, 'f', 2);
            canvas->viewport()->update();
            selectedAt.start();
            selectedPose = pos;
            QTimer::singleShot(10020, this, [this] {
                if (selectedAt.isValid() && selectedAt.elapsed() >= 10000)
                    canvas->clearPoint();
            });
            note("已选择参考点。核对后可点“定位到点击位置”");
            return;
        }
        const auto session = generation, epoch = bandEpoch;
        const auto original = settings;
        const bool infrared = dual || settings.value("ControlOneTofu6Dual").toInt() == 1;
        QMenu choices(canvas);
        const auto names = alignmentNames();
        for (int i = 0; i < (infrared ? 4 : 2); ++i) {
            auto *action = choices.addAction(names[i]);
            action->setObjectName("tofuAlignment" + QString::number(i));
            connect(
                action, &QAction::triggered, this,
                [this, i, session, epoch, original, point, name = names[i]] {
                    if (session != generation || epoch != bandEpoch || !pointReady(true))
                        return;
                    const auto update = Alignment::offsets(original, point, i % 2, i >= 2);
                    QStringList detail;
                    for (auto it = update.constBegin(); it != update.constEnd(); ++it)
                        if (it.key() != "ControlType")
                            detail << QString("%1  %2°").arg(it.key()).arg(it.value().toDouble(), 0, 'f', 1);
                    if (QMessageBox::question(
                            q, name, hostName + "\n本次会覆盖本组镜头偏移。\n" + detail.join('\n'),
                            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
                        return;
                    if (session != generation || epoch != bandEpoch || !pointReady(true) ||
                        update != Alignment::offsets(settings, point, i % 2, i >= 2)) {
                        note("设备或姿态已变化，已取消标定");
                        return;
                    }
                    if (!send(13, update))
                        return;
                    note("已提交标定参数，等待读回");
                    QTimer::singleShot(450, this, [this, session, epoch] {
                        if (session == generation && epoch == bandEpoch && requested)
                            send(12);
                    });
                });
        }
        choices.exec(canvas->viewport()->mapToGlobal(canvas->mapFromScene(point)));
    }
    void moveToPoint() {
        auto valid = [this] {
            return pointReady(false) && !canvas->marker.isEmpty() && selectedAt.isValid() &&
                   selectedAt.elapsed() < 10000 && Alignment::pose(settings, canvas->marked) == selectedPose;
        };
        if (!valid()) {
            note("请先在实时原图上点选位置，位姿变化后需重新点选");
            return;
        }
        const int session = generation, epoch = bandEpoch, revision = motionRevision;
        const auto target = selectedPose;
        const QString text = QString("%1\n将转至水平 %2°、垂直 %3°。请确认设备周围无遮挡且允许移动。")
                                 .arg(hostName)
                                 .arg(target.x(), 0, 'f', 2)
                                 .arg(target.y(), 0, 'f', 2);
        if (QMessageBox::question(q, "定位到点击位置", text, QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        if (!valid() || session != generation || epoch != bandEpoch || revision != motionRevision ||
            target != selectedPose) {
            note("参考点已失效，未发送定位请求");
            return;
        }
        const int pan = qRound(target.x() * 100);
        const int tilt = 36000 - qRound(target.y() * 100);
        const int encodedTilt = target.y() < 0 ? tilt - 36000 : tilt;
        canvas->clearPoint();
        if (!send(3, pelco(0x4B, pan >> 8, pan & 255)))
            return;
        disconnect(&delayedTilt, nullptr, this, nullptr);
        connect(&delayedTilt, &QTimer::timeout, this, [this, session, epoch, revision, encodedTilt] {
            if (session != generation || epoch != bandEpoch || revision != motionRevision ||
                !pointReady(false) || !q->isVisible() || tabs->currentIndex() != 0)
                return;
            if (send(3, pelco(0x4D, encodedTilt >> 8, encodedTilt & 255)))
                note("已发送双轴定位请求，请核对设备实际姿态");
        });
        delayedTilt.start(100);
    }

    void note(const QString &text) {
        status->setText(text);
        status->setToolTip(text);
    }
    void channel(const QString &text) {
        note(text);
        emit q->dataStatus(hostName, activePort, text);
    }
    bool send(int type, const QJsonObject &obj = {}) {
        if (socket.state() != QAbstractSocket::ConnectedState) {
            note("请先连接数据通道");
            return false;
        }
        const auto payload = request(type, obj);
        if (socket.write(payload) != payload.size()) {
            note("命令未能发送");
            return false;
        }
        if (type == 9 && obj.value("ControlType") == "ImageUpload") {
            // An explicit 48M menu action takes precedence over a pending automatic request.
            alarmSubscription.stop();
            uploadStopped = obj.value("Upload").toInt() == 0;
            if (uploadChoice)
                uploadChoice->setChecked(!uploadStopped);
        }
        socket.flush();
        return true;
    }
    void setAlarmUpload(bool enabled) {
        if (alarmUpload == enabled)
            return;
        alarmUpload = enabled;
        alarmSubscription.stop();
        // The monitoring client only sends Upload=1. Stopping the device upload
        // is a separate, confirmed 48M operation.
        if (enabled && requested && socket.state() == QAbstractSocket::ConnectedState) {
            uploadStopped = false;
            alarmSubscription.start();
        }
    }
    void release(bool force = false) {
        if (heldKey) {
            keyGuard.stop();
            heldKey = 0;
        } else if (heldButton && heldButton->isDown())
            cancelledMouseButton = heldButton;
        if (heldButton) {
            heldButton->setDown(false);
            heldButton.clear();
        }
        if (force || moving) {
            ++motionRevision;
            delayedTilt.stop();
        }
        if (!moving && !force)
            return;
        hold.stop();
        moving = false;
        if (socket.state() == QAbstractSocket::ConnectedState)
            send(3, pelco(0));
    }
    void confirm(int type, const QJsonObject &obj, const QString &text, const QString &field = {}) {
        if (!requested || socket.state() != QAbstractSocket::ConnectedState) {
            note("请先连接数据通道");
            return;
        }
        auto session = generation;
        const auto before = settings.value(field);
        if (QMessageBox::question(q, "确认设备操作", hostName + "\n" + text,
                                  QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Yes ||
            session != generation)
            return;
        if (!field.isEmpty() && (!fieldAvailable(field) || before != settings.value(field) ||
                                 key->currentData().toString() != field))
            return note("设备参数已变化，请重新核对");
        if (send(type, obj)) {
            note(type == 9 ? "已发送，请核对设备上传状态" : "已发送，等待设备回读确认");
            QTimer::singleShot(450, this, [this, type, session] {
                if (generation == session && requested && type != 9)
                    send(type == 15 ? 14 : type == 13 ? 12 : 5);
            });
        }
    }
    void initSocket() {
        socket.setReadBufferSize(1048576);
        alarmSubscription.setObjectName("tofuAlarmSubscription");
        alarmSubscription.setSingleShot(true);
        alarmSubscription.setTimerType(Qt::PreciseTimer);
        alarmSubscription.setInterval(100);
        connect(&alarmSubscription, &QTimer::timeout, this, [this] {
            if (alarmUpload && !uploadStopped && requested && onlineView &&
                socket.state() == QAbstractSocket::ConnectedState)
                send(9, {{"ControlType", "ImageUpload"}, {"Upload", 1}});
        });
        positionTimeout.setSingleShot(true);
        positionTimeout.setObjectName("tofuPositionTimeout");
        connect(&positionTimeout, &QTimer::timeout, this, [this] {
            endPositionCheck("未收到同值坐标上报，未自动重试。");
        });
        hold.setSingleShot(true);
        keyGuard.setInterval(50);
        connect(&keyGuard, &QTimer::timeout, this, [this] {
            if (heldKey && (!canHold(heldButton) || directionButton(heldKey) != heldButton))
                release();
        });
        retry.setSingleShot(true);
        connect(&hold, &QTimer::timeout, this, [this] { release(); });
        connect(&retry, &QTimer::timeout, this, [this] {
            if (requested && reconnect->isChecked())
                dial();
        });
        connect(reconnect, &QCheckBox::toggled, this, [this](bool enabled) {
            if (!enabled && retry.isActive())
                shutdown("已取消重连");
        });
        connect(&socket, &QTcpSocket::connected, this, [this] {
            uploadStopped = false;
            if (alarmUpload)
                alarmSubscription.start();
            if (!pairedHost().isEmpty())
                emit q->positionSession(pairedHost(), activePort);
            if (deviceHistory) {
                deviceHistory->detach(true);
                deviceHistory->bind(pairedHost());
            }
            lastRx.start();
            lastPulse.start();
            readAreaOnFrame->setEnabled(true);
            refreshPosition();
            channel("TCP 已连接 · 等待协议数据");
            const auto ticket = generation;
            for (int i = 0; i < 3; ++i)
                QTimer::singleShot((alarmUpload ? 150 : 100) + i * 100, this, [this, i, ticket] {
                    if (requested && generation == ticket)
                        send(i == 0 ? 5 : i == 1 ? 12 : 14);
                });
        });
        connect(&socket, &QTcpSocket::readyRead, this, [this] {
            const auto data = socket.readAll();
            if (!requested || retry.isActive() || data.isEmpty())
                return;
            lastRx.start();
            const bool first = !parser.packets;
            if (!parser.feed(data)) {
                shutdown(parser.error);
                return;
            }
            if (first && parser.packets && !sawMessage && !sawPicture)
                channel("已收协议帧 · 等待参数或图像");
        });
        connect(&socket, &QTcpSocket::disconnected, this, [this] {
            if (requested)
                lost("连接已断开");
        });
        connect(&socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
            if (requested)
                lost("连接错误 · " + socket.errorString());
        });
        connect(&clock, &QTimer::timeout, this, [this] {
            updateFrameNotice();
            if (sawPicture && !stalled && !frames.isEmpty() && frames.last().receivedAt.isValid() &&
                frames.last().receivedAt.elapsed() >= TofuPage::StaleFrameMs) {
                stalled = true;
                emit q->dataStatus(hostName, activePort, ui::english() ? "No new images" : "画面停更");
            }
            const bool modern = protocol->vendorTiming() && socket.state() == QAbstractSocket::ConnectedState;
            if (!modern && lastRx.elapsed() >= 11000) {
                lost("设备超时");
                return;
            }
            if (socket.state() == QAbstractSocket::ConnectedState &&
                lastPulse.elapsed() >= (modern ? 5000 : 6000)) {
                send(17);
                lastPulse.restart();
            }
        });
    }

    void lost(const QString &reason) {
        if (!requested || retry.isActive())
            return;
        bool again = reconnect->isChecked();
        shutdown(reason + (again ? " · 10 秒后重连" : ""));
        if (again) {
            requested = true;
            refreshControls();
            retry.start(10000);
        }
    }
    void refreshControls() {
        host->setEnabled(!requested);
        port->setEnabled(!requested);
        pair->setEnabled(!requested);
        refreshPosition();
        link->setText(requested ? "断开" : "连接");
    }
    void shutdown(QString reason = "未连接") {
        readAreaOnFrame->setChecked(false);
        readAreaOnFrame->setEnabled(false);
        alarmSubscription.stop();
        if (uploadChoice)
            uploadChoice->setChecked(true);
        const bool hadSession = requested;
        requested = false;
        dual = false;
        resetBand();
        retry.stop();
        clock.stop();
        release();
        if (socket.bytesToWrite() > 0)
            socket.waitForBytesWritten(150);
        socket.abort();
        refreshControls();
        ++generation;
        if (onlineView) {
            replace({}, "数据通道未连接");
            settings = {};
            refreshSettings();
            report->clear();
            value->clear();
            parser = Decoder();
        }
        if (hadSession)
            channel(reason);
        else
            note(reason);
    }
    void begin(const QString &addr, int p) {
        if (!isolation::dataAllowed(addr, p))
            return note(isolation::notice());
        maintenance->cancelRestartReconnect();
        QHostAddress target;
        if (!target.setAddress(addr) || target.protocol() != QAbstractSocket::IPv4Protocol ||
            target.isMulticast() || target.isNull() || target == QHostAddress::AnyIPv4 ||
            target == QHostAddress::Broadcast || p < 1 || p > 65535) {
            note("请填写单台设备的 IPv4 地址和端口");
            return;
        }
        shutdown();
        hostName = target.toString();
        activePort = p;
        host->setText(hostName);
        supplyPort(p);
        requested = true;
        dial();
    }
    void dial() {
        if (!isolation::dataAllowed(hostName, activePort))
            return shutdown(isolation::notice());
        refreshControls();
        replace({}, ui::text("实时接收 · %1:%2").arg(hostName).arg(activePort));
        onlineView = true;
        sawPicture = sawMessage = false;
        follow->setVisible(true);
        follow->setChecked(true);
        settings = {};
        refreshSettings();
        report->clear();
        value->clear();
        parser = Decoder();
        parser.picture = [this, ticket = generation](const QString &id, const QByteArray &jpeg) {
            receivePicture(id, jpeg);
            if (ticket == generation && requested && onlineView && readAreaOnFrame->isChecked() &&
                foreground() && tabs->currentIndex() == 0 && !maintenance->busy() && !moving &&
                socket.state() == QAbstractSocket::ConnectedState)
                send(14);
        };
        parser.snapshot = [this](const QByteArray &jpeg) {
            const int session = generation;
            receivePicture("snapshot_" + QString::number(shots + 1), jpeg);
            if (session == generation && alarmUpload && !uploadStopped && requested && onlineView &&
                socket.state() == QAbstractSocket::ConnectedState)
                emit q->alarmImage(hostName, activePort, jpeg);
        };
        parser.ack = [this](int status) { protocol->onAck(status); };
        parser.control = [this](int type, const QJsonObject &obj) {
            protocol->onReport(type, obj, parser.packets);
        };
        parser.message = [this](const QString &id, const QJsonObject &obj) { receiveInfo(id, obj); };
        channel("连接中…");
        lastRx.start();
        clock.setTimerType(Qt::PreciseTimer);
        clock.start(500);
        if (isolation::simulated())
            socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost(QHostAddress(hostName), quint16(activePort));
    }

    void recordGuidance(const QString &id, const QJsonObject &obj, quint64 sequence) {
        // The original signalTrack is emitted per tracked object, independent of JPEG timing.
        const auto objects = obj.value("Object").toObject();
        for (auto it = objects.constBegin(); it != objects.constEnd(); ++it) {
            if (it.value().toObject().value("Track").toInt() != 1)
                continue;
            guidance->insertRow(0);
            auto *number = new QTableWidgetItem(QString::number(++guideCount));
            number->setData(Qt::UserRole, sequence);
            number->setData(Qt::UserRole + 1, id);
            number->setData(Qt::UserRole + 2, it.key());
            number->setToolTip(ui::text("图号 %1 · 目标 %2").arg(id, it.key()));
            guidance->setItem(0, 0, number);
            const auto time = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");
            guidance->setItem(0, 1, new QTableWidgetItem(time));
            if (guidance->rowCount() > 10)
                guidance->removeRow(10);
        }
    }

    void receiveInfo(const QString &id, const QJsonObject &obj) {
        if (!sawMessage && !sawPicture)
            channel("已收业务帧 · 等待图像");
        if (!sawMessage) {
            sawMessage = true;
            refreshPosition();
        }
        const auto kind = obj.value("ControlType").toString();
        if (kind == "ZoomInfo")
            checkPosition(obj);
        if (kind == "TargetCount") {
            if (deviceHistory)
                deviceHistory->receive(pairedHost(), obj);
            return;
        }
        emit q->deviceMessage(obj);
        if (kind == "AIInfo") {
            emit q->detection(obj);
            if (id.isEmpty())
                return;
            for (int i = int(frames.size()) - 1; i >= 0; --i) {
                auto &frame = frames[i];
                if (frame.id != id)
                    continue;
                recordGuidance(id, obj, frame.sequence);
                attach(frame, obj);
                if (frame.hasInfo && autosave->isChecked() && autoPaths.contains(id)) {
                    const auto path = autoPaths.take(id);
                    if (shouldSaveTxt(frame, txtFormat()) && !writeFile(path, annotations(frame, txtFormat())))
                        stopAutoSave();
                }
                rebuild(onlineView && follow->isChecked());
                return;
            }
            recordGuidance(id, obj, 0);
            // A valid AIInfo can be the only record received when JPEG upload is off.
            // Archive it immediately. Coalesce identical reports within the pending-ID window.
            if (autosave->isChecked() && !targetFolder.isEmpty() &&
                (!earlyTargets.contains(id) || infos.value(id) != obj)) {
                Frame detection;
                detection.id = id + "_48mtarget";
                detection.hasInfo = parseInfo(obj, detection.targets);
                if (shouldSaveTxt(detection, txtFormat())) {
                    const auto base = basePath(detection, targetFolder);
                    if (writeFile(base + ".txt", annotations(detection, txtFormat()))) {
                        earlyTargets.insert(id, base);
                        note(ui::text("已保存识别记录，暂未收到同帧图片。"));
                    } else
                        stopAutoSave();
                }
            }
            if (!infos.contains(id))
                infoOrder << id;
            infos[id] = obj;
            while (infoOrder.size() > 32) {
                const auto expired = infoOrder.takeFirst();
                earlyTargets.remove(expired);
                infos.remove(expired);
            }
        } else if (kind == "GetIgnoreArea") {
            canvas->zones.clear();
            for (const auto &v : obj.value("IgnoreArea").toArray()) {
                const auto zone = v.toObject();
                if (zone.value("AreaItem").toInt() != 1)
                    continue;
                QPolygonF points;
                for (const auto &a : zone.value("AreaPoint").toArray()) {
                    auto pt = a.toObject();
                    int x = pt.value("X").toInt(-1), y = pt.value("Y").toInt(-1);
                    if (x >= 0 && y >= 0 && points.size() < 8)
                        points << QPointF(x, y);
                }
                if (points.size() >= 3 && canvas->zones.size() < 128)
                    canvas->zones << points;
            }
            canvas->viewport()->update();
        } else if (kind == "ImageSetting" || kind == "48MTofu7Getting" || kind == "ZoomInfo") {
            if (kind == "48MTofu7Getting")
                maintenance->settingsReading(obj);
            if (kind == "48MTofu7Getting" && obj.contains("ControlDoubleTofu6")) {
                bool nowDual = obj.value("ControlDoubleTofu6").toInt() == 1;
                if (dual != nowDual) {
                    dual = nowDual;
                    ++bandEpoch;
                    resetMotionSession();
                    if (!dual) {
                        haltBand("设备已退出双机模式");
                        if (schedule.pending())
                            resetBand();
                    } else
                        bandNote->setText("已收到双机状态，定时切换未启用");
                    refreshBand();
                }
            }
            if (obj.value("PTZInfoH").isDouble() && obj.value("PTZInfoV").isDouble())
                poseAt.start();
            if (obj.value("PTZInfoHTofu6").isDouble() && obj.value("PTZInfoVTofu6").isDouble())
                peerPoseAt.start();
            for (auto it = obj.begin(); it != obj.end(); ++it) {
                if (kind != "48MTofu7Getting" &&
                    (it.key() == "HavePtAngle" || it.key() == "PtBaudRate" ||
                     it.key() == "ControlDoubleTofu6" || it.key() == "ControlOneTofu6Dual"))
                    continue;
                if (it.key() != "ControlType" && (settings.size() < 200 || settings.contains(it.key())))
                    settings.insert(it.key(), it.value());
            }
            refreshSettings();
            report->setPlainText(QString::fromUtf8(QJsonDocument(settings).toJson(QJsonDocument::Indented)));
        }
    }

    void attach(Frame &frame, const QJsonObject &obj) {
        if (parseInfo(obj, frame.targets) && inside(frame.size, frame.targets)) {
            frame.hasInfo = true;
            frame.note.clear();
        } else {
            frame.hasInfo = false;
            frame.targets.clear();
            frame.note = "标注无效";
        }
    }
    TxtFormat txtFormat() const {
        return tvmsTxt && tvmsTxt->isChecked() ? TxtFormat::TvmsCoordinates : TxtFormat::WithClass;
    }
    static bool shouldSaveTxt(const Frame &frame, TxtFormat format) {
        // V2.7 writes no sidecar for zero detections. The default archive keeps
        // an empty TXT to distinguish a valid empty report from missing data.
        return frame.hasInfo && (format != TxtFormat::TvmsCoordinates || !frame.targets.isEmpty());
    }
    void stopAutoSave() {
        autosave->setChecked(false);
        autoPaths.clear();
        earlyTargets.clear();
        autosave->setToolTip(ui::text("自动保存失败，请检查保存路径与磁盘空间"));
        note(autosave->toolTip());
    }
    bool matchingEarlyFile(const QString &base, const Frame &frame) const {
        if (base.isEmpty() || !shouldSaveTxt(frame, txtFormat()) || QFileInfo::exists(base + ".jpg"))
            return false;
        QFile file(base + ".txt");
        const QFileInfo info(file);
        const auto bytes = annotations(frame, txtFormat());
        return info.isFile() && !info.isSymLink() && info.size() == bytes.size() &&
               file.open(QIODevice::ReadOnly) && file.read(bytes.size() + 1) == bytes &&
               file.error() == QFile::NoError;
    }
    void receivePicture(const QString &id, const QByteArray &jpeg) {
        Frame f;
        f.receivedAt.start();
        f.sequence = shots + 1;
        f.name = id + ".jpg";
        f.id = id;
        f.jpeg = jpeg;
        f.size = imageSize(jpeg);
        if (infos.contains(id)) {
            attach(f, infos.take(id));
            for (int i = 0; i < guidance->rowCount(); ++i) {
                auto *number = guidance->item(i, 0);
                if (!number->data(Qt::UserRole).toULongLong() && number->data(Qt::UserRole + 1) == id)
                    number->setData(Qt::UserRole, f.sequence);
            }
            infoOrder.removeOne(id);
        }
        bool saveFailed = false;
        const auto early = earlyTargets.take(id);
        if (autosave->isChecked() && !targetFolder.isEmpty()) {
            const bool paired = matchingEarlyFile(early, f);
            const auto base = paired ? early : basePath(f, targetFolder);
            if (!writeFile(base + ".jpg", jpeg) ||
                (shouldSaveTxt(f, txtFormat()) && !paired && !writeFile(base + ".txt", annotations(f, txtFormat())))) {
                stopAutoSave();
                saveFailed = true;
            } else if (!f.hasInfo)
                autoPaths[id] = base + ".txt";
        }
        const auto before = current();
        const auto prior = before < 0 ? quint64(0) : frames.at(before).sequence;
        frames << f;
        qint64 bytes = 0;
        for (const auto &frame : std::as_const(frames))
            bytes += frame.jpeg.size();
        while (frames.size() > 60 || bytes > 96 * 1024 * 1024) {
            auto dropped = frames.takeFirst();
            bytes -= dropped.jpeg.size();
            autoPaths.remove(dropped.id);
        }
        times->insertRow(0);
        auto *serial = new QTableWidgetItem(QString::number(++shots));
        serial->setData(Qt::UserRole, f.sequence);
        serial->setToolTip(f.id + "  ·  双击查看此帧");
        times->setItem(0, 0, serial);
        times->setItem(0, 1, new QTableWidgetItem(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz")));
        times->setRowCount(int(frames.size()));
        if (follow->isChecked())
            times->scrollToTop();
        rebuild(follow->isChecked(), prior);
        emit q->framesReceived(shots);
        if (!sawPicture || stalled) {
            stalled = false;
            sawPicture = true;
            refreshPosition();
            channel("已收到图像");
        }
        if (saveFailed)
            note(autosave->toolTip());
        else
            note(ui::english() && shots == 1 ? QString("Connected · 1 frame received")
                                            : ui::text("已连接 · 收到 %1 帧").arg(shots));
    }

    int current() const {
        const int r = table->currentRow();
        if (r < 0 || !table->item(r, 0))
            return -1;
        const int idx = table->item(r, 0)->data(Qt::UserRole).toInt();
        return idx >= 0 && idx < frames.size() ? idx : -1;
    }
    void replace(const QList<Frame> &collection, const QString &title) {
        ++generation;
        ++galleryGeneration;
        lastImage = 0;
        times->setRowCount(0);
        guidance->setRowCount(0);
        guideCount = 0;
        shots = 0;
        stalled = false;
        frameNotice->hide();
        infos.clear();
        autoPaths.clear();
        earlyTargets.clear();
        infoOrder.clear();
        frames = collection;
        onlineView = false;
        follow->setVisible(false);
        displayed = {};
        canvas->zones.clear();
        canvas->setImage({}, {});
        folder->setText(title);
        folder->setToolTip(title);
        emit q->previewReset();
        {
            QSignalBlocker stop(filter);
            filter->clear();
        }
        rebuild(false);
    }
    void rebuild(bool followLive, quint64 prior = 0) {
        QSignalBlocker noSelection(table), noFilter(filter);
        int old = current();
        int category = filter->currentIndex() < 0 ? All : filter->currentData().toInt();
        QMap<int, int> numbers;
        int count = 0;
        for (const auto &f : std::as_const(frames))
            for (const auto &t : f.targets) {
                ++count;
                ++numbers[t.label];
            }
        filter->clear();
        filter->addItem(ui::text("全部类别"), All);
        for (auto it = numbers.begin(); it != numbers.end(); ++it)
            filter->addItem(categoryName(it.key()) + (ui::english() && it.value() == 1
                                                          ? QString("  ·  1 box")
                                                          : ui::text("  ·  %1 个框").arg(it.value())),
                            it.key());
        filter->setCurrentIndex(qMax(0, filter->findData(category)));
        category = filter->currentData().toInt();
        canvas->category = category;
        table->setRowCount(0);
        int selected = -1;
        for (int i = 0; i < frames.size(); ++i) {
            const auto &f = frames.at(i);
            int matching = 0;
            for (const auto &t : f.targets)
                if (category == All || category == t.label)
                    ++matching;
            if (category != All && !matching)
                continue;
            const int row = table->rowCount();
            table->insertRow(row);
            auto *id = new QTableWidgetItem(f.id);
            id->setData(Qt::UserRole, i);
            table->setItem(row, 0, id);
            table->setItem(row, 1,
                           new QTableWidgetItem(f.hasInfo ? QString::number(matching) : QStringLiteral("—")));
            table->setItem(row, 2, new QTableWidgetItem(f.name));
            if (followLive || (prior ? f.sequence == prior : i == old))
                selected = row;
        }
        int tracked = 0, lost = 0;
        for (const auto &f : std::as_const(frames))
            for (const auto &target : f.targets)
                if (category == All || target.label == category) {
                    tracked += int(target.tracked);
                    lost += int(target.lost);
                }
        counts->setText(ui::text("共 %1 帧 · %2 个框 · 筛选 %3 帧\n当前筛选  跟踪 %4  丢失 %5")
                            .arg(frames.size()).arg(count).arg(table->rowCount()).arg(tracked).arg(lost));
        times->setVisible(onlineView);
        if (table->rowCount())
            table->setCurrentCell(qMax(0, selected), 0);
        render();
    }
    void updateFrameNotice() {
        // Receiving, rendering and reviewing a cached frame are independent.
        // Show the age of the actual displayed frame, even when the socket is busy.
        const auto age = displayed.receivedAt.isValid() ? displayed.receivedAt.elapsed() : -1;
        const bool review = onlineView && !follow->isChecked();
        if (!onlineView || canvas->previewImage.isNull() || age < 0 ||
            (!review && age < TofuPage::StaleFrameMs)) {
            frameNotice->hide();
            return;
        }
        const auto message = review ? (ui::english() ? "Review · %1s ago" : "历史回看 · %1 秒前")
                                    : (ui::english() ? "Still frame · %1s ago" : "画面停更 · %1 秒前");
        frameNotice->setText(QString::fromUtf8(message).arg(age / 1000));
        frameNotice->adjustSize();
        frameNotice->show();
        frameNotice->raise();
    }
    void updateFrameControls() {
        updateFrameNotice();
        const int row = table->currentRow();
        previousFrame->setEnabled(row > 0);
        nextFrame->setEnabled(row >= 0 && row + 1 < table->rowCount());
        for (auto *tool : imageTools)
            tool->setEnabled(row >= 0 && !canvas->previewImage.isNull());
    }
    void render() {
        const int i = current();
        if (i < 0) {
            canvas->setImage({}, {});
            updateFrameControls();
            detail->setText(frames.isEmpty() ? QString() : QStringLiteral("暂无符合条件的图像"));
            detail->setToolTip({});
            pending = false;
            return;
        }
        const auto &selected = frames.at(i);
        if (onlineView && selected.sequence == displayed.sequence && !canvas->previewImage.isNull()) {
            // Late annotations and unrelated arrivals need no second JPEG decode.
            displayed = selected;
            pending = false;
            updateFrameControls();
            refreshDetails();
            return;
        }
        if (!onlineView || !follow->isChecked()) {
            canvas->clearSelection();
            displayed = {};
        }
        updateFrameControls();
        if (canvas->previewImage.isNull())
            detail->setText("正在读取图像…");
        if (decoding) {
            pending = true;
            return;
        }
        jobRow = i;
        job = frames.at(i);
        jobGeneration = galleryGeneration;
        pending = false;
        decoding = true;
        decode.setFuture(QtConcurrent::run([copy = job] { return preview(copy); }));
    }
    void refreshDetails() {
        int i = current();
        if (i < 0)
            return;
        const auto &f = displayed;
        canvas->targets = f.targets;
        canvas->viewport()->update();
        QString description =
            ui::text("帧 %1    %2 × %3    %4    %5")
                .arg(f.id)
                .arg(f.size.width())
                .arg(f.size.height())
                .arg(f.hasInfo ? (ui::english() ? QString("Boxes: %1") : QString("目标框 %1")).arg(f.targets.size())
                               : ui::text("无同帧标注"),
                     ui::text(f.note));
        detail->setText(stacked ? ui::text("帧 %1  %2×%3").arg(f.id).arg(f.size.width()).arg(f.size.height())
                                : description);
        detail->setToolTip(description);
    }
    void step(int delta) {
        const int next = table->currentRow() + delta;
        if (next >= 0 && next < table->rowCount()) {
            if (onlineView)
                follow->setChecked(false);
            table->setCurrentCell(next, 0);
        }
    }
    QString basePath(const Frame &f, const QString &path) {
        return QDir(path).filePath((f.id.isEmpty() ? "image" : f.id) + "_" +
                                   QDateTime::currentDateTime().toString("yyyy-MM-dd-hh-mm-ss-zzz") + "_" +
                                   QUuid::createUuid().toString(QUuid::Id128).left(8));
    }
    void saveCurrent() {
        int i = current();
        if (i < 0)
            return;
        const auto f = onlineView && !displayed.jpeg.isEmpty() ? displayed : frames.at(i);
        const auto format = txtFormat();
        const auto dir = QFileDialog::getExistingDirectory(
            q, format == TxtFormat::TvmsCoordinates
                   ? (ui::english() ? "Save Frame · JPEG and TVMS TXT (no classes)"
                                    : "保存本帧原图和原厂 TXT（不含类别）")
                   : "保存本帧原图和同帧坐标");
        if (dir.isEmpty())
            return;
        const auto base = basePath(f, dir);
        const bool jpg =
            f.path.isEmpty() ? writeFile(base + ".jpg", f.jpeg) : QFile::copy(f.path, base + ".jpg");
        if (!jpg || (shouldSaveTxt(f, format) && !writeFile(base + ".txt", annotations(f, format))))
            note("部分文件保存失败");
        else
            note("已保存 " + base + ".jpg");
    }
    void exportPreview() {
        if (canvas->previewImage.isNull()) {
            note("当前没有可另存的画面");
            return;
        }
        const auto picture = canvas->viewport()->grab();
        auto path = QFileDialog::getSaveFileName(q, "保存当前可见画面", "preview.png", "PNG (*.png)");
        if (path.isEmpty())
            return;
        QSaveFile output(path);
        const bool ok = output.open(QIODevice::WriteOnly) && picture.save(&output, "PNG") && output.commit();
        note(ok ? "已保存 " + path : "画面保存失败");
    }

    void saveCsv(const QByteArray &bytes, const QString &title, const QString &name) {
        const auto path = QFileDialog::getSaveFileName(q, title, name, "CSV (*.csv)");
        if (!path.isEmpty())
            note(writeFile(path, bytes, false) ? "已导出 " + path : "导出失败");
    }
    void exportGuidance() {
        if (!guidance->rowCount()) {
            note("未收到跟踪引导记录");
            return;
        }
        QByteArray text = QByteArray::fromHex("efbbbf") + QStringLiteral("序号,引导时间,图号,目标序号\r\n").toUtf8();
        for (int i = 0; i < guidance->rowCount(); ++i) {
            const auto *item = guidance->item(i, 0);
            text += QString("%1,%2,%3,%4\r\n")
                        .arg(item->text(), guidance->item(i, 1)->text(),
                             item->data(Qt::UserRole + 1).toString(), item->data(Qt::UserRole + 2).toString())
                        .toUtf8();
        }
        saveCsv(text, "导出最近引导记录", "guidance.csv");
    }
    void exportCsv(bool filtered = false) {
        if (frames.isEmpty()) {
            note("当前没有可导出的图像");
            return;
        }
        if (!filtered) {
            saveCsv(csv(frames), "导出全部目标", "targets.csv");
            return;
        }
        QList<Frame> selected;
        for (int row = 0; row < table->rowCount(); ++row) {
            auto f = frames.at(table->item(row, 0)->data(Qt::UserRole).toInt());
            if (canvas->category != All)
                f.targets.removeIf([this](const Target &t) { return t.label != canvas->category; });
            selected << f;
        }
        saveCsv(csv(selected), "导出筛选结果", "filtered.csv");
    }
    void chooseFolder() {
        const auto folderPath = QFileDialog::getExistingDirectory(q, "读取 JPEG 与同帧 TXT");
        if (!folderPath.isEmpty())
            load(folderPath);
    }
    void importFile() {
        const auto file = QFileDialog::getOpenFileName(q, "选择 8089 单向字节流文件");
        if (file.isEmpty())
            return;
        const auto parent = QFileDialog::getExistingDirectory(q, "选择父目录，程序将创建独立回放目录");
        if (!parent.isEmpty())
            load(QDir(parent).filePath("Replay-" + QUuid::createUuid().toString(QUuid::Id128).left(8)), file);
    }
    void load(const QString &path, const QString &file = {}) {
        emit q->manualDataSession();
        shutdown();
        const int ticket = generation;
        note("正在读取…");
        struct Result {
            QList<Frame> frames;
            QString error;
        };
        auto *watch = new QFutureWatcher<Result>(this);
        connect(watch, &QFutureWatcher<Result>::finished, this, [this, watch, ticket, path] {
            watch->deleteLater();
            if (ticket != generation)
                return;
            auto r = watch->result();
            if (!r.error.isEmpty()) {
                note(r.error);
                return;
            }
            replace(r.frames, QFileInfo(path).fileName());
            note("已打开 " + path);
        });
        watch->setFuture(QtConcurrent::run([path, file] {
            if (!file.isEmpty()) {
                const auto status = TofuPage::unpack(file, path);
                if (status.contains("issue"))
                    return Result{{}, status["issue"].toString()};
            }
            return Result{openFolder(path), {}};
        }));
    }
};

bool TofuPage::hasPairingHandler() const {
    return isSignalConnected(QMetaMethod::fromSignal(&TofuPage::pairedConnectionRequested));
}

TofuPage::TofuPage(QWidget *parent) : QWidget(parent), d(std::make_unique<Impl>(this)) {
}
TofuPage::~TofuPage() {
    QSignalBlocker block(this);
    d->shutdown();
}
void TofuPage::setAutoReconnect(bool enabled) {
    d->reconnect->setChecked(enabled);
}
void TofuPage::setAlarmUpload(bool enabled) {
    d->setAlarmUpload(enabled);
}
void TofuPage::setTransmissionPermission(std::function<bool()> allowed) {
    if (d->heldKey)
        d->release();
    d->protocolAllowed = std::move(allowed);
}
void TofuPage::setMotionKeys(MonitorKeys *keys) {
    if (d->heldKey)
        d->release();
    qApp->removeEventFilter(&d->motionFilter);
    d->motionKeys = keys;
    if (keys)
        qApp->installEventFilter(&d->motionFilter);
}
void TofuPage::showTransmission(int target, const QString &hex) {
    d->tabs->setCurrentWidget(d->protocol);
    d->protocol->edit(target, hex);
}
void TofuPage::showShieldControls() {
    d->tabs->setCurrentIndex(0);
    if (d->shield)
        d->controlScroll->ensureWidgetVisible(d->shield, 0, 8);
    d->note("在当前画面选择“开始绘制区域”，双击结束。写入需要单独确认。");
}
void TofuPage::controlReading(const QString &ip, int code, const QByteArray &payload) {
    if (code == 0x0B09) {
        if (!ip.isEmpty() && ip == d->bandHost && ip == currentHost() && payload.size() == 2 &&
            payload.at(0) == 0) {
            const int value = quint8(payload.at(1));
            d->controlMode = value == 2 ? 1 : value == 0 ? 0 : -1;
            d->refreshMode();
            d->refreshPosition();
        }
        return;
    }
    if (code == 0x0B34) {
        // The 48M client uses fields 2 and 8 of the same block edited by DevicePage.
        if (!ip.isEmpty() && ip == d->bandHost && ip == currentHost() &&
            (payload.size() == 17 || payload.size() == 21) && payload.at(0) == 0) {
            d->minPixels->setText(QString::number(CameraWire::number(payload, 3)));
            d->recognition->setText(QString::number(CameraWire::number(payload, 15)));
        }
        return;
    }
    d->maintenance->controlReading(ip, code, payload);
}
void TofuPage::setHost(const QString &ip) {
    if (d->requested && QHostAddress(ip) != QHostAddress(d->hostName))
        d->shutdown();
    if (!d->requested)
        d->host->setText(ip);
}
void TofuPage::setPort(int port) {
    if (port < 1 || port > 65535)
        return;
    if (d->requested && d->activePort != port)
        d->shutdown();
    if (!d->requested)
        d->supplyPort(port);
}
void TofuPage::setControlPort(int port) {
    if (port < 1 || port > 65535 || port == d->controlPort)
        return;
    if (!d->bandHost.isEmpty())
        d->resetBand();
    d->controlPort = port;
    d->refreshPosition();
}
bool TofuPage::matchesPairRequest(const QString &ip, int controlPort, int dataPort) const {
    return !ip.isEmpty() && currentHost() == ip && controlPort == d->controlPort &&
           dataPort == d->port->value() && controlPort != dataPort && !d->requested &&
           !d->maintenance->busy();
}
void TofuPage::pairedConnectionResult(const QString &ip, int controlPort, int dataPort,
                                      const QString &message) {
    if (matchesPairRequest(ip, controlPort, dataPort) && !message.isEmpty())
        d->note(message);
}
tofu::TargetHistory *TofuPage::targetHistory() {
    return d->historyWindow();
}
QString TofuPage::currentHost() const {
    return d->requested ? d->hostName : d->host->text().trimmed();
}
int TofuPage::connectedPort() const {
    return d->requested ? d->activePort : 0;
}
bool TofuPage::pairedDataReady() const {
    // connectedPort() also covers a pending connection and the retry interval.
    return !d->pairedHost().isEmpty();
}
void TofuPage::connectDevice(const QString &ip, int port) {
    d->begin(ip, port);
}
void TofuPage::setBandSession(const QString &ip, bool ready) {
    d->bindBand(ip, ready);
}
void TofuPage::requestPosition(const QString &ip, int port, double longitude, double latitude,
                               const LocationOptions &options) {
    d->setPosition(ip, port, longitude, latitude, options);
}
void TofuPage::bandResult(const QString &ip, int band, bool ok) {
    d->finishBand(ip, band, ok);
}
void TofuPage::maintenanceResult(const QString &ip, int code, const QString &issue) {
    d->maintenance->result(ip, code, issue);
}
void TofuPage::cancelRestartReconnect() {
    d->maintenance->cancelRestartReconnect();
}
void TofuPage::restartReconnectResult(bool started) {
    d->maintenance->restartReconnectResult(started);
}
void TofuPage::stopAll() {
    d->shutdown();
}
QImage TofuPage::previewFrame(QString *frameId) const {
    if (frameId) {
        frameId->clear();
        if (!d->canvas->previewImage.isNull()) {
            const QString source = d->onlineView ? (followingLive() ? "设备接收" : "历史回看")
                                   : d->displayed.path.isEmpty() ? "合成演示"
                                                                 : "本地回放";
            *frameId = d->displayed.id + " · " + source;
        }
    }
    return d->canvas->previewImage;
}
bool TofuPage::followingLive() const {
    return d->requested && d->onlineView && d->follow->isChecked();
}
qint64 TofuPage::previewAgeMs() const {
    return hasPreview() && d->displayed.receivedAt.isValid() ? d->displayed.receivedAt.elapsed() : -1;
}
bool TofuPage::hasPreview() const {
    return !d->canvas->previewImage.isNull();
}
bool TofuPage::send8089(int type, const QJsonObject &obj) {
    if (type == 0x20 || obj.value("ControlType").toString() == "SetLatlng")
        return false;
    return d->send(type, obj);
}

// Synthetic fixtures exercise the production parser, Qt network path and gallery, with no device.
int TofuPage::selfTest(const QString &directory) {
    auto bad = [](const char *step) {
        qWarning() << "48M check failed:" << step;
        return 1;
    };
    if (!QDir().mkpath(directory))
        return bad("scratch directory");
    QTemporaryDir work(QDir(directory).absoluteFilePath("tofu-XXXXXX"));
    if (!work.isValid())
        return bad("temporary directory");
    TofuPage page;
    auto &p = *page.d;
    if (page.hasPreview() || !p.frames.isEmpty())
        return bad("empty at startup");
    int readyCount = 0;
    connect(&page, &TofuPage::imageReady, &page, [&] { ++readyCount; });
    auto *demo = page.findChild<QAction *>("tofuDemo");
    if (!demo)
        return bad("demo action");
    auto until = [](auto predicate) {
        QElapsedTimer elapsed;
        elapsed.start();
        while (!predicate() && elapsed.elapsed() < 2500) {
            QEventLoop wait;
            QTimer::singleShot(10, &wait, &QEventLoop::quit);
            wait.exec();
        }
        return predicate();
    };
    page.setAttribute(Qt::WA_DontShowOnScreen);
    page.resize(1360, 680);
    page.show();
    demo->trigger();
    if (p.frames.size() != 5 || !p.frames[2].targets.isEmpty())
        return bad("demo");
    if (!until([&] { return page.hasPreview(); }))
        return bad("demo preview");
    auto *canvas = p.canvas;
    auto center = [canvas] { return canvas->mapToScene(canvas->viewport()->rect().center()); };
    canvas->zoom(3.375);
    canvas->centerOn(320, 350);
    QApplication::processEvents();
    const auto anchor = center();
    p.step(1);
    if (!until([&] { return page.hasPreview() && p.displayed.id == "102"; }) ||
        qAbs(canvas->factor - 3.375) > .001 || QLineF(anchor, center()).length() > 3)
        return bad("preserve zoom and focal point across frames");
    page.resize(800, 500);
    QApplication::processEvents();
    if (!p.stacked || !p.separateStatus || p.detail->width() < 96 || p.status->width() < 260)
        return bad("compact transport and status");
    for (auto *b : p.left->findChildren<QPushButton *>())
        if (b->isVisible() && b->width() < b->fontMetrics().horizontalAdvance(b->text()) + 8)
            return bad("cropped toolbar control");
    page.resize(1360, 680);
    QApplication::processEvents();
    if (p.stacked || p.separateStatus)
        return bad("wide transport");
    canvas->setImage(page.previewFrame().scaled(320, 180), QSize(7680, 4320));
    QApplication::processEvents();
    if (canvas->item->sceneBoundingRect() != QRectF(0, 0, 7680, 4320))
        return bad("preview-to-native scale");
    canvas->zoom(2.);
    canvas->centerOn(3000, 2000);
    canvas->startDrawing(Canvas::Mask);
    QPointF click = canvas->viewport()->rect().center();
    QMouseEvent press(QEvent::MouseButtonPress, click, click, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(canvas->viewport(), &press);
    if (canvas->drawing.size() != 1 || QLineF(canvas->drawing.first(), center()).length() > 1.5)
        return bad("native polygon coordinates");
    p.step(-1);
    if (!until([&] { return page.hasPreview() && p.displayed.id == "101"; }) ||
        !canvas->drawing.isEmpty() || canvas->drawMode || canvas->factor != 1)
        return bad("reset stale drawing on geometry change");
    const auto jpeg = p.frames.first().jpeg;
    if (imageSize(jpeg) != QSize(1440, 810))
        return bad("JPEG");
    const quint64 id = 9007199254740993ULL;
    auto packets = [&](quint64 frame) {
        QList<QByteArray> parts;
        int count = (int(jpeg.size()) + 4095) / 4096;
        for (int k = 0; k < count; ++k) {
            QByteArray part(25, '\0');
            auto *b = part.data();
            b[0] = char(0xeb);
            b[1] = char(0x90);
            b[2] = char(0x0d);
            const auto chunk = jpeg.mid(k * 4096, 4096);
            qToLittleEndian<quint64>(frame, b + 3);
            qToLittleEndian<quint32>(quint32(jpeg.size()), b + 11);
            qToLittleEndian<quint16>(quint16(count), b + 15);
            qToLittleEndian<quint16>(quint16(chunk.size()), b + 17);
            qToLittleEndian<quint16>(quint16(k), b + 19);
            qToLittleEndian<quint32>(quint32(k * 4096), b + 21);
            quint8 sum = 0;
            for (int j = 3; j < 13; ++j)
                sum += quint8(b[j]);
            parts << part + chunk + char(sum) + QByteArray::fromHex("eb900a");
        }
        return parts;
    };
    auto a = packets(id);
    auto b = packets(42);
    const auto json = QJsonDocument::fromJson(R"({"ControlType":"AIInfo","Index":9007199254740993,
        "ObjectCount":1,"Object":{"01":{"Class":7,"Track":1,"Points":{"Left":13,"Top":21,
        "Right":108,"Bottom":217},"TrackChain":[{"Left":1,"Top":1,"Right":3,"Bottom":3}]}}})")
                          .object();
    const auto data = request(5, json);
    QByteArray combined = a.last();
    for (int i = 0; i < a.size(); ++i) {
        combined += a[a.size() - 1 - i];
        combined += b[i];
    }
    combined += data;
    const auto input = work.filePath("sample.bin");
    const auto output = work.filePath("output");
    if (!writeFile(input, combined))
        return bad("input");
    const auto result = unpack(input, output);
    if (result["images"].toInt() != 2 || result["boxes"].toInt() != 1)
        return bad("unpack");
    if (!unpack(input, output).contains("issue"))
        return bad("overwrite");
    if (QFileInfo::exists(QDir(output).filePath("42.txt")))
        return bad("cross-frame leak");
    const auto loaded = openFolder(output);
    if (loaded.size() != 2 || loaded.last().id != QString::number(id) || loaded.last().targets.size() != 1 ||
        loaded.last().targets.first().label != 7 || preview(loaded.first()).isNull() ||
        !csv(loaded).contains("13,21,108,217"))
        return bad("matching and CSV");
    QFile restored(loaded.last().path);
    if (!restored.open(QIODevice::ReadOnly) || restored.readAll() != jpeg)
        return bad("image bytes");
    Decoder incremental;
    int imageCount = 0;
    incremental.picture = [&](const QString &, const QByteArray &bytes) {
        if (jpeg == bytes)
            ++imageCount;
    };
    for (int k = 0; k < combined.size(); k += 11)
        if (!incremental.feed(combined.mid(k, 11)))
            return bad("split reads");
    if (!incremental.complete() || imageCount != 2)
        return bad("assembly");
    QByteArray snap(15, '\0');
    snap.replace(0, 3, QByteArray::fromHex("eb9204"));
    qToBigEndian<quint32>(quint32(jpeg.size()), snap.data() + 3);
    quint8 checksum = 0;
    for (int i = 0; i < 7; ++i)
        checksum += quint8(snap.at(i));
    snap += jpeg + char(checksum) + QByteArray::fromHex("fb92");
    Decoder alarms;
    int snapshots = 0;
    alarms.snapshot = [&](const QByteArray &bytes) { snapshots += int(bytes == jpeg); };
    if (!alarms.feed(snap.chopped(1)) || alarms.complete() || snapshots ||
        !alarms.feed(snap.right(1) + request(17)) || !alarms.complete() || snapshots != 1 ||
        alarms.packets != 2)
        return bad("alarm snapshot boundaries");
    for (int pos : {1, 2, 3}) {
        auto broken = snap;
        broken[broken.size() - pos] = char(quint8(broken.at(broken.size() - pos)) ^ 1);
        Decoder rejected;
        rejected.snapshot = alarms.snapshot;
        if (rejected.feed(broken) || snapshots != 1)
            return bad("alarm snapshot validation");
    }
    Decoder invalid;
    auto corrupt = a.first();
    corrupt[corrupt.size() - 4] = char(quint8(corrupt.at(corrupt.size() - 4)) ^ 1);
    if (invalid.feed(corrupt))
        return bad("checksum");
    Decoder truncated;
    if (!truncated.feed(a.first().chopped(1)) || truncated.complete())
        return bad("tail");
    auto collision = a.last();
    collision[25] = char(quint8(collision.at(25)) ^ 1);
    Decoder duplicate;
    if (duplicate.feed(a.last() + collision))
        return bad("conflict");
    if (pelco(0)["SerialData"].toObject()["Data"].toString() != "FF010000000001" ||
        pelco(0x4b)["SerialData"].toObject()["Data"].toString() != "FF01004B00004C" ||
        pelco(0x4d)["SerialData"].toObject()["Data"].toString() != "FF01004D00004E" ||
        pelco(0x09, 0, 1)["SerialData"].toObject()["Data"].toString() != "FF01000900010B" ||
        pelco(0x0b, 0, 1)["SerialData"].toObject()["Data"].toString() != "FF01000B00010D" ||
        pelco(0x5f, 0, 200)["SerialData"].toObject()["Data"].toString() != "FF01005F00C828")
        return bad("serial framing");

    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0))
        return bad("loopback bind");
    auto *up = page.findChild<QPushButton *>("tofuMove8");
    if (!up || up->isEnabled())
        return bad("PTZ gated before connect");
    QEventLoop eventLoop;
    QByteArray received;
    int notifications = 0;
    connect(&page, &TofuPage::detection, &eventLoop, [&](const QJsonObject &) { ++notifications; });
    connect(&server, &QTcpServer::newConnection, &eventLoop, [&] {
        auto *peer = server.nextPendingConnection();
        connect(peer, &QTcpSocket::readyRead, &eventLoop, [&, peer] { received += peer->readAll(); });
        peer->write(combined + request(12, {{"ControlType", "48MTofu7Getting"}, {"Tofu6ExpectedSize", 48}}));
        QTimer::singleShot(350, &eventLoop, [&] {
            p.arm->click();
            up->pressed();
            QEvent lostFocus(QEvent::WindowDeactivate);
            QCoreApplication::sendEvent(&page, &lostFocus);
            p.arm->click();
        });
    });
    QTimer::singleShot(850, &eventLoop, &QEventLoop::quit);
    if (readyCount || p.arm->isEnabled())
        return bad("offline frame or PTZ state");
    page.connectDevice("127.0.0.1", server.serverPort());
    if (page.hasPreview() || !p.frames.isEmpty() || !page.previewFrame().isNull())
        return bad("demo during dial");
    eventLoop.exec();
    QString origin;
    if (page.previewFrame(&origin).isNull() || !origin.endsWith("设备接收") || origin.contains("127.0.0.1"))
        return bad("live preview source");
    if (p.frames.size() != 2 || p.frames[0].targets.size() != 1 || !p.frames[1].targets.isEmpty() ||
        notifications != 1 || p.settings.value("Tofu6ExpectedSize").toInt() != 48)
        return bad("live matching");
    if (!received.contains(request(5)) || !received.contains(request(12)) ||
        !received.contains(request(14)) ||
        !received.contains(request(3, pelco(8, 0, 13)) + request(3, pelco(0))))
        return bad("readback and release");
    const QTime dawn(6, 0), night(20, 0);
    if (BandSchedule::target(dawn, dawn, night) != 1 || BandSchedule::target(night, dawn, night) != 1 ||
        BandSchedule::target(night.addMSecs(1), dawn, night) != 2 ||
        BandSchedule::target(QTime(0, 0), night, dawn) != 1 || BandSchedule::target(dawn, night, dawn) != 1 ||
        BandSchedule::target(dawn.addMSecs(1), night, dawn) != 2 ||
        BandSchedule::target(QTime(12, 0), night, dawn) != 2)
        return bad("band time ranges");
    const QString ip = "127.0.0.1", other = "127.0.0.2";
    if (!readyCount || !p.arm->isEnabled() || p.arm->isChecked() || p.times->rowCount() != 2 ||
        p.paramTable->item(4, 1)->text() != "48")
        return bad("live controls and feedback");
    p.filter->setCurrentIndex(p.filter->findData(7));
    if (!until([&] { return p.displayed.sequence == 1 && !p.decoding; }))
        return bad("select tracked category");
    auto late = json;
    late.insert("Index", p.frames.last().id.toLongLong());
    p.receiveInfo(p.frames.last().id, late);
    if (!until([&] { return p.displayed.sequence == 2 && !p.decoding; }) ||
        p.canvas->targets.size() != 1 || !p.follow->isChecked())
        return bad("follow late annotation in selected category");
    p.filter->setCurrentIndex(0);
    p.step(-1);
    if (!until([&] { return p.displayed.sequence == 1 && !p.decoding; }))
        return bad("pause history");
    p.receivePicture(p.frames.first().id, jpeg);
    if (p.current() != 0 || p.decoding || p.frames.last().hasInfo || p.displayed.sequence != 1)
        return bad("reused index copied metadata or moved paused frame");
    p.follow->click();
    if (!until([&] { return p.displayed.sequence == 3 && !p.decoding; }) || !p.canvas->targets.isEmpty())
        return bad("resume unmarked image");
    p.receiveInfo({}, {{"ControlType", "ImageSetting"}, {"WorkMode", 1}});
    p.receiveInfo({}, {{"ControlType", "ZoomInfo"}, {"PTZInfoH", 7.5}, {"PTZInfoV", 2.3}});
    if (p.mode->currentIndex() != 1 || !p.position->text().contains("PAN 7.5"))
        return bad("AI and PTZ feedback");
    p.paramTable->cellDoubleClicked(4, 0);
    if (p.tabs->currentIndex() != 4 || p.key->currentData().toString() != "Tofu6ExpectedSize")
        return bad("parameter editor");
    page.showShieldControls();
    if (p.tabs->currentIndex() != 0 || !p.shield || p.canvas->drawMode)
        return bad("shield command navigation");
    page.controlReading(other, 0x0E05, CameraWire::example(0x0E05).mid(9, 51));
    if (!p.maintenance->field(5).isEmpty())
        return bad("foreign version");
    page.controlReading(ip, 0x0E05, CameraWire::example(0x0E05).mid(9, 51));
    page.controlReading(ip, 0x0B1E, CameraWire::example(0x0B1E).mid(9, 2));
    QByteArray network;
    for (auto field : {ip, QString("255.0.0.0"), other})
        network.append(char(field.size())).append(field.toLatin1());
    page.controlReading(ip, 0x0B13, network);
    page.controlReading(ip, 0x0B13, network.chopped(1));
    if (p.maintenance->field(0) != ip || p.maintenance->field(2) != other ||
        p.maintenance->field(5) != "ALG0003" || p.maintenance->field(7) != CameraWire::model(5))
        return bad("version and network readback");
    QList<int> writes;
    connect(&page, &TofuPage::bandRequested, &eventLoop,
            [&](const QString &address, int code) { writes << (address == ip ? code : -1); });
    auto dual = [&](int enabled) {
        p.receiveInfo({}, {{"ControlType", "48MTofu7Getting"}, {"ControlDoubleTofu6", enabled}});
    };
    page.setBandSession(ip, true);
    if (p.bandReady() || p.tabs->isTabVisible(3))
        return bad("missing dual condition");
    dual(1);
    if (!p.bandReady() || !p.tabs->isTabVisible(3) || p.schedule.active())
        return bad("default off");
    page.setBandSession(other, true);
    p.checkBand(night, true);
    if (p.bandReady() || !writes.isEmpty())
        return bad("foreign session");
    page.setBandSession(ip, true);
    if (!p.bandToggle->isEnabled() || !p.schedule.arm(night, dawn))
        return bad("band toggle eligibility");
    p.refreshBand();
    p.bandToggle->click();
    if (p.schedule.active() || !writes.isEmpty() || p.bandToggle->text() != "关闭")
        return bad("stop band with UI");
    if (p.schedule.arm(night, night) || !p.schedule.arm(night, dawn))
        return bad("arm");
    p.checkBand(night, true);
    page.bandResult(other, 1, true);
    page.bandResult(ip, 2, true);
    if (p.schedule.pending() != 1)
        return bad("foreign acknowledgement");
    p.checkBand(night, true);
    page.bandResult(ip, 1, true);
    p.checkBand(night, true);
    p.checkBand(QTime(12, 0), true);
    page.bandResult(ip, 2, false);
    p.checkBand(QTime(12, 0), true);
    if (writes != QList<int>{1, 2} || p.schedule.active())
        return bad("deduplicate and fail closed");
    p.schedule.arm(night, dawn);
    p.checkBand(night, false);
    if (p.schedule.active() || writes.size() != 2)
        return bad("inactive window");
    p.schedule.arm(night, dawn);
    QEvent deactivated(QEvent::WindowDeactivate);
    QCoreApplication::sendEvent(&page, &deactivated);
    if (p.schedule.active() || writes.size() != 2)
        return bad("lost focus");
    p.schedule.arm(night, dawn);
    dual(0);
    if (p.schedule.active() || p.tabs->isTabVisible(3))
        return bad("dual disabled");
    dual(1);
    p.schedule.arm(night, dawn);
    page.setBandSession(ip, false);
    if (p.schedule.active() || p.bandReady())
        return bad("session revoked");
    page.setBandSession(ip, true);
    p.schedule.arm(night, dawn);
    page.stopAll();
    if (p.schedule.active() || p.bandReady() || writes.size() != 2)
        return bad("disconnect");
    if (page.hasPreview() || !p.frames.isEmpty() || !p.settings.isEmpty() || !p.report->toPlainText().isEmpty())
        return bad("stale data after disconnect");

    // Exercise a real TCP close, automatic redial and incomplete packet disposal.
    QTcpServer dataServer;
    if (!dataServer.listen(QHostAddress::LocalHost, 0))
        return bad("second loopback bind");
    QStringList status;
    int manual = 0, resets = 0;
    connect(&page, &TofuPage::previewReset, &eventLoop, [&] { ++resets; });
    connect(&page, &TofuPage::manualDataSession, &eventLoop, [&] { ++manual; });
    connect(&page, &TofuPage::dataStatus, &eventLoop, [&](const QString &host, int port, const QString &msg) {
        if (host == ip && port == dataServer.serverPort())
            status << msg;
    });
    page.setHost(ip);
    page.setPort(dataServer.serverPort());
    page.setAutoReconnect(true);
    p.link->click();
    if (manual != 1 || !until([&] { return dataServer.hasPendingConnections(); }))
        return bad("manual 8089");
    auto *sender = dataServer.nextPendingConnection();
    sender->write(request(17));
    if (!until([&] { return p.parser.packets == 1; }) || status.size() != 3 ||
        !status.last().contains("协议帧") || page.hasPreview())
        return bad("heartbeat only");
    sender->write(request(5, {{"ControlType", " ImageSetting "}, {"MaxVisFL", 25}, {"ImageCode", 1},
                              {"ImageSize", 3}, {"Model", 14}, {"PipShow", 2}}));
    if (!until([&] { return p.settings.contains("MaxVisFL"); }) || !status.last().contains("业务帧"))
        return bad("normalized control type");
    auto *imageInfo = page.findChild<QLabel *>("protocolImageInfo");
    if (!imageInfo || !imageInfo->text().contains("H265") || !imageInfo->text().contains("1440P"))
        return bad("image setting report");
    sender->write(snap + snap + a.first());
    if (!until([&] { return p.shots == 2 && page.hasPreview(); }) ||
        status.count("已收到图像") != 1 || p.parser.complete() || resets != 1)
        return bad("alarm on wire");
    sender->disconnectFromHost();
    if (!until([&] { return p.retry.isActive(); }) || page.hasPreview() || !p.parser.complete() ||
        !p.settings.isEmpty() || !status.last().contains("重连") || resets != 2)
        return bad("peer closure");
    p.retry.start(10);
    if (!until([&] { return dataServer.hasPendingConnections(); }))
        return bad("redial");
    sender = dataServer.nextPendingConnection();
    sender->write(snap);
    if (!until([&] { return p.shots == 1 && page.hasPreview(); }))
        return bad("image after redial");
    sender->disconnectFromHost();
    if (!until([&] { return p.retry.isActive(); }))
        return bad("redial pending");
    page.setAutoReconnect(false);
    if (p.requested || p.retry.isActive() || !p.host->isEnabled())
        return bad("cancel pending redial");
    page.connectDevice(ip, dataServer.serverPort());
    page.setHost(other);
    if (!p.maintenance->field(5).isEmpty() || p.mode->currentIndex() >= 0 || p.arm->isEnabled() ||
        p.times->rowCount() || p.paramTable->item(4, 1)->text() != "—")
        return bad("clear old device feedback");
    if (p.requested || page.currentHost() != other)
        return bad("change host");
    page.connectDevice(ip, dataServer.serverPort());
    page.setPort(server.serverPort());
    if (p.requested || p.port->value() != server.serverPort())
        return bad("change port");
    page.setAutoReconnect(true);
    page.connectDevice(ip, dataServer.serverPort());
    p.lost("模拟断线");
    if (!p.retry.isActive())
        return bad("retry before changing source");
    demo->trigger();
    if (!until([&] { return page.hasPreview(); }) || p.requested || p.retry.isActive() ||
        p.onlineView || p.displayed.id != "101")
        return bad("source change did not cancel retry");
    qInfo() << "PASS 48M compact layout, zoom, source coordinates, frame selection and late labels";
    qInfo() << "PASS 48M UI, version / model / network binding, live frames, control feedback and IP change";
    qInfo() << "PASS 8089 alarm integrity, progress signals, disconnect, retry and profile changes";
    qInfo() << "PASS 48M dual-band timing, matching sessions, acknowledgement and cancellation";
    qInfo() << "PASS 48M: JPEG assembly, annotations, CSV, input validation, local TCP and PTZ stop";
    return 0;
}
