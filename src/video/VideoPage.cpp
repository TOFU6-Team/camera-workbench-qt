#include "desk/Language.h"
#include "desk/ClientDefaults.h"
#include "VideoPage.h"
#include "MediaReview.h"
#include "VideoChannel.h"
#include "VideoDrop.h"
#include "SoundButton.h"

#include <QtWidgets>
#include <functional>
#include <limits>

using media::Channel;
using media::Source;

namespace {
struct Cell {
    int row, col, span = 1;
};

// Keep the main picture, edge order and channel numbers of the original monitor.
QList<Cell> cells(int count) {
    if (count == 6)
        return {{0, 0, 2}, {0, 2}, {1, 2}, {2, 2}, {2, 1}, {2, 0}};
    if (count == 8)
        return {{0, 0, 3}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 2}, {3, 1}, {3, 0}};
    if (count == 13)
        return {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 0}, {2, 0}, {1, 1, 2},
                {1, 3}, {2, 3}, {3, 0}, {3, 1}, {3, 2}, {3, 3}};
    const int edge = qRound(qSqrt(count));
    QList<Cell> result;
    for (int i = 0; i < count; ++i)
        result.append({i / edge, i % edge});
    return result;
}

int gridSide(int n) {
    return n == 1 ? 1 : n == 4 ? 2 : n == 6 || n == 9 ? 3 : n == 25 ? 5 : n == 36 ? 6 : n == 64 ? 8 : 4;
}

// Both pages use the top navigation. A hidden full-width player must not constrain the live view.
class VideoTabs final : public QTabWidget {
  public:
    QSize minimumSizeHint() const override {
        if (currentIndex() != 1)
            return QSize(394, 255);
#ifdef Q_OS_WIN
        // The sidebar scrolls independently. Keep space for the four 74 px rail buttons.
        return QSize(660, 320);
#else
        return QSize(660, 460);
#endif
    }
    QSize sizeHint() const override { return QSize(740, 560); }

  protected:
    void keyPressEvent(QKeyEvent *event) override {
        // QTabWidget cycles even hidden tabs with Ctrl+Tab. Only the window navigation changes pages.
        QWidget::keyPressEvent(event);
    }
};

enum Icon {
    Camera = -1, Record = -2, Full = -3, Stop = -4, Connect = -5, Patrol = -6, AlarmPicture = -7,
    ChannelAudio = -8, CloseChannel = -9, PreviewRate = -10, Lightning = -11
};

class GlyphButton final : public QToolButton {
  public:
    GlyphButton(int glyph, const QString &name, QWidget *parent) : QToolButton(parent), glyph(glyph) {
        setObjectName(glyph > 0 ? QString("videoLayout%1").arg(glyph) : QString());
        setAccessibleName(ui::text(name));
        setToolTip(ui::text(name));
        setAutoRaise(true);
        setCursor(Qt::PointingHandCursor);
#ifdef Q_OS_WIN
        setFixedHeight(22);
#else
        setFixedHeight(32);
#endif
        setMinimumWidth(20);
        setMaximumWidth(30);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        setFocusPolicy(Qt::StrongFocus);
    }

    int id() const { return glyph; }
    QSize sizeHint() const override { return {28, minimumHeight()}; }
    void setIndicatorColor(const QColor &color) {
        if (indicatorColor != color) {
            indicatorColor = color;
            update();
        }
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        if (underMouse() || hasFocus())
            p.fillRect(rect().adjusted(1, 1, -1, -1), QColor("#555e6c"));
        QColor ink = !isEnabled()                     ? QColor("#858c96")
                     : indicatorColor.isValid()       ? indicatorColor
                     : glyph == Record && isChecked() ? QColor("#ff827a")
                     : glyph == Lightning && isChecked() ? QColor("#ff81b0")
                     : isChecked()                    ? QColor("#77d0ef")
                                                      : QColor("#eef1f5");
        const auto scale = qMin(1., (qMin(width(), height()) - 2) / 20.);
        p.translate(width() / 2. - scale * 10, height() / 2. - scale * 10);
        p.scale(scale, scale);
        p.setPen(QPen(ink, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (glyph > 0) {
            const double step = 21.0 / gridSide(glyph);
            if (glyph > 16) {
                QFont label = font();
                label.setPixelSize(12);
                label.setBold(true);
                p.setFont(label);
                p.drawRect(QRectF(1, 1, 18, 18));
                p.drawText(QRectF(0, 0, 20, 20), Qt::AlignCenter, QString::number(glyph));
            } else if (glyph == 1) {
                p.drawRect(QRectF(1, 1, 18, 18));
                p.fillRect(QRectF(4, 4, 12, 12), ink);
            } else {
                for (const auto &c : cells(glyph)) {
                    const QRectF r(c.col * step, c.row * step, step * c.span - 1, step * c.span - 1);
                    if (c.span == 3)
                        p.drawRect(r.adjusted(1, 1, -1, -1));
                    else
                        p.fillRect(r, ink);
                }
            }
            return;
        }
        p.setRenderHint(QPainter::Antialiasing);
        switch (glyph) {
        case Lightning:
            p.setBrush(ink);
            p.drawPolygon(QPolygonF{{10, 2}, {15, 2}, {11, 8}, {16, 8}, {7, 18}, {9, 11}, {5, 11}});
            break;
        case PreviewRate:
            p.drawLine(2, 17, 18, 17);
            p.drawLine(3, 15, 3, 10);
            p.drawLine(8, 15, 8, 6);
            p.drawLine(13, 15, 13, 9);
            p.drawLine(18, 15, 18, 3);
            break;
        case ChannelAudio:
            p.drawPolygon(QPolygonF{{2, 7}, {6, 7}, {11, 3}, {11, 17}, {6, 13}, {2, 13}});
            if (isChecked()) {
                p.drawArc(QRectF(9, 5, 7, 10), -60 * 16, 120 * 16);
                p.drawArc(QRectF(10, 2, 9, 16), -60 * 16, 120 * 16);
            } else {
                p.drawLine(14, 8, 19, 13);
                p.drawLine(14, 13, 19, 8);
            }
            break;
        case CloseChannel:
            p.drawLine(4, 4, 16, 16);
            p.drawLine(4, 16, 16, 4);
            break;
        case AlarmPicture:
            p.drawRoundedRect(QRectF(1.5, 3, 17, 14), 2, 2);
            p.drawPolyline(QPolygonF{{2, 14}, {7, 9}, {12, 14}, {14, 12}, {18, 16}});
            p.setBrush(QColor("#efad72"));
            p.setPen(Qt::NoPen);
            p.drawEllipse(QPointF(14, 7.5), 2.1, 2.1);
            break;
        case Camera:
            p.drawPolyline(
                QPolygonF{{1, 17}, {1, 5}, {5, 5}, {7, 2}, {13, 2}, {15, 5}, {19, 5}, {19, 17}, {1, 17}});
            p.drawEllipse(QPointF(10, 10.5), 4, 4);
            break;
        case Record:
            p.drawEllipse(QPointF(10, 10), 8.5, 8.5);
            p.setBrush(ink);
            if (isChecked())
                p.drawRect(QRectF(7, 7, 6, 6));
            else
                p.drawEllipse(QPointF(10, 10), 3.7, 3.7);
            break;
        case Stop:
            p.drawRoundedRect(QRectF(2, 2, 16, 16), 2, 2);
            p.fillRect(QRectF(6, 6, 8, 8), ink);
            break;
        case Full:
            for (int i = 0; i < 4; ++i) {
                const int a = isChecked() ? 6 : 1;
                const int b = 7 - a;
                p.drawLine(a, a, a, b);
                p.drawLine(a, a, b, a);
                p.translate(20, 0);
                p.rotate(90);
            }
            break;
        case Patrol:
            p.drawArc(QRectF(1, 1, 18, 18), 110 * 16, 290 * 16);
            p.drawPolyline(QPolygonF{{13, 4}, {17, 4}, {18, 0}});
            p.setBrush(ink);
            if (isChecked()) {
                p.drawRect(QRectF(7, 7, 1, 6));
                p.drawRect(QRectF(12, 7, 1, 6));
            } else
                p.drawPolygon(QPolygonF{{8, 6}, {14, 10}, {8, 14}});
            break;
        case Connect:
            p.drawRect(QRectF(1, 2, 18, 13));
            p.drawPolygon(QPolygonF{{8, 6}, {13, 8.5}, {8, 11}});
            p.drawLine(10, 15, 10, 18);
            p.drawLine(6, 18, 14, 18);
            break;
        }
    }

  private:
    const int glyph;
    QColor indicatorColor;
};

class Tile final : public QWidget {
  public:
    explicit Tile(int n, QWidget *parent) : QWidget(parent), number(n) {
        assign(n);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        setMinimumSize(24, 18);
        setCursor(Qt::PointingHandCursor);
        setAcceptDrops(true);
        setFocusPolicy(Qt::ClickFocus);
        setToolTip("单击选择，双击放大或还原，右键打开菜单。拖到另一格换位，拖出监控区可停止。空格可接收设备"
                   "或本地视频。");
        reconnect.setSingleShot(true);
        resume.setSingleShot(true);
        queued.setSingleShot(true);
        queued.setTimerType(Qt::PreciseTimer);
        acquisition.setTimerType(Qt::PreciseTimer);
        expiry.setSingleShot(true);
        connect(&expiry, &QTimer::timeout, this, &Tile::clearResults);
        connect(&channel, &Channel::frame, this, [this](const QImage &image) {
            lastImage.start();
#ifdef Q_OS_WIN
            if (rateTimer.isActive())
                frameBytes += channel.previewFrameBytes();
#endif
            if (picture.isNull()) {
                began = QDateTime::currentMSecsSinceEpoch();
                failures = 0;
            }
            if (picture.size() != image.size())
                clearResults();
            picture = image;
            update();
        });
        connect(&channel, &Channel::status, this, [this](const QString &text, bool problem) {
            caption = text == "已停止" ? QString() : ui::text(text);
            warning = problem;
            if (!channel.ready())
                picture = {};
            update();
        });
        connect(&channel, &Channel::ended, this, [this] {
#ifdef Q_OS_WIN
            resetOverlay();
#endif
            picture = {};
            clearResults();
            update();
        });
#ifdef Q_OS_WIN
        connect(&rateTimer, &QTimer::timeout, this, [this] {
            const auto elapsed = rateElapsed.restart();
            if (elapsed > 0)
                setRate(QString::number(double(frameBytes) / elapsed, 'f', 1) + " kB/s");
            frameBytes = 0;
        });
#endif
    }

    int index() const { return number - 1; }
    QColor captureColor() const {
        if (!acquisition.isActive())
            return {};
        return blinking ? QColor("#ffb454") : QColor("#70edb4");
    }
#ifdef Q_OS_WIN
    QColor captureIconColor() const {
        // The TVMS camera glyph alternates between orange and its normal
        // light ink. The separate badge keeps its own high-contrast colors.
        return acquisition.isActive() && !blinking ? QColor("#ff9900") : QColor();
    }
#endif
    void assign(int n) {
        number = n;
        setObjectName(QString("videoTile%1").arg(n));
        setAccessibleName(ui::text("通道 %1").arg(n));
        channel.setChannelNumber(n);
        retrySource.channel = n;
        clearResults();
        began = QDateTime::currentMSecsSinceEpoch();
        update();
    }

    void clearPause() {
        resume.stop();
        pausedSource = {};
        caption.clear();
        update();
    }
    void stop(Source pending = {}) {
        cancelDrag();
#ifdef Q_OS_WIN
        resetOverlay();
#endif
        acquisition.stop();
        indicator.stop();
        resume.stop();
        pausedSource = pending;
        QScopedValueRollback<bool> guard(stopping, true);
        ++generation;
        reconnect.stop();
        queued.stop();
        queuedSource = {};
        retrySource = {};
        failures = 0;
        channel.stop();
        picture = {};
        caption = paused() ? ui::text("编码切换中，点停止可取消恢复") : QString();
        clearResults();
        update();
    }

    void enqueue(const Source &source, int delay, bool retry) {
        ++generation;
        input = source.mode;
        queuedSource = source;
        autoRetry = retry;
        caption = ui::text("等待批量预览，点停止可取消");
        warning = false;
        queued.start(delay);
        update();
    }
    bool paused() const { return !pausedSource.location.isEmpty(); }
    bool idle() const {
        return !starting && !queued.isActive() && !paused() && !channel.active() && !channel.recording() &&
               !reconnect.isActive() && retrySource.location.isEmpty() && picture.isNull();
    }

    void clearResults() {
        expiry.stop();
        if (!overlay.isEmpty()) {
            overlay = {};
            update();
        }
    }

    void scheduleRetry(int seconds) {
        reconnect.start(seconds * 1000);
        caption = ui::text("已断开，%1 秒后重连").arg(seconds);
        update();
    }

    void setSelected(bool on) {
        if (selected == on)
            return;
        selected = on;
        clearResults();
        if (on)
            began = QDateTime::currentMSecsSinceEpoch();
    }

    void showResults(const QJsonObject &result) {
        clearResults();
        if (!selected || !channel.ready() || picture.isNull() || result["origin"].toString() != "local" ||
            result["width"].toInt() != picture.width() || result["height"].toInt() != picture.height())
            return;
        const auto stamp = QDateTime::fromString(result["sampled_at"].toString(), Qt::ISODateWithMs);
        if (stamp.isValid() &&
            (stamp.toMSecsSinceEpoch() < began || stamp.msecsTo(QDateTime::currentDateTimeUtc()) > 1000))
            return;
        overlay = result;
        expiry.start(400);
        update();
    }

    QImage previewFrame() const { return picture; }
#ifdef Q_OS_WIN
    bool lightning = false;
    bool showingRate() const { return rateTimer.isActive(); }
    void toggleRate() {
        if (showingRate()) {
            rateTimer.stop();
            rateLabel->hide();
            return;
        }
        if (!rateLabel) {
            rateLabel = new QLabel(this);
            rateLabel->setObjectName("videoPreviewRate");
            rateLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
            rateLabel->setStyleSheet("background:rgba(0,0,0,175);color:white;padding:1px 4px;");
        }
        frameBytes = 0;
        rateElapsed.start();
        setRate("… kB/s");
        rateTimer.start(1000);
    }
#endif
    Channel channel;
    Source::Mode input = Source::Tcp;
    Source retrySource, pausedSource, queuedSource;
    QElapsedTimer lastImage;
    QTimer queued;
    QTimer reconnect, resume, acquisition, indicator;
    bool blinking = false;
    int lastCaptured = 0, border = 2;
    bool firstCollection = false;
    int failures = 0;
    bool autoRetry = true;
    bool starting = false, stopping = false;
    quint64 generation = 0;
    qint64 pendingProfile = 0;
    int pendingStream = -1;
    std::function<void()> select, maximize;
    std::function<bool()> beginDrag;
    std::function<Tile *(QPoint)> atPoint;
    std::function<void(QPoint)> drop;
    std::function<bool(QDropEvent *, bool)> external;

  protected:
#ifdef Q_OS_WIN
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        if (showingRate())
            setRate(rateLabel->text());
    }
#endif
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), picture.isNull() ? QColor("#43484f") : QColor("#090a0d"));
        if (!picture.isNull()) {
            const QSize fit = picture.size().scaled(size(), Qt::KeepAspectRatio);
            QRect target(QPoint(), fit);
            target.moveCenter(rect().center());
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(target, picture);
            QString label = ui::text("通道 %1").arg(number);
            if (channel.source().mode == Source::Demo)
                label += ui::text("    合成源");
            if (channel.recording())
                label += (channel.automatic() ? ui::text("    告警  ") : QStringLiteral("    REC  ")) +
                         media::clockText(channel.recordingMs());
            if (width() < 90 || height() < 45)
                label = QString::number(number);
            badge(painter, QPoint(5, 5), label, channel.recording() ? QColor("#ff9285") : QColor("#eff6fc"));
            if (!overlay.isEmpty())
                drawOverlay(painter, target);
        } else {
            painter.setPen(QColor("#fafafa"));
            QFont font = painter.font();
#ifdef Q_OS_WIN
            // The Windows grid uses the short channel label even for a
            // full-size empty tile. Leave the accessible name unabridged.
            const auto text = ui::english() ? QString("Ch %1").arg(number) : ui::text("通道 %1").arg(number);
            font.setPixelSize(qBound(11, qMin(width(), height()) / 8, 14));
#else
            const auto text = ui::text("通道 %1").arg(number);
            font.setPixelSize(qBound(11, qMin(width(), height()) / 8, 21));
#endif
            painter.setFont(font);
            painter.drawText(rect(), Qt::AlignCenter, width() < 60 ? QString::number(number) : text);
            if (!caption.isEmpty() && height() >= 95) {
                font.setPixelSize(12);
                painter.setFont(font);
                painter.setPen(warning ? QColor("#ffc38c") : QColor("#c8dcf0"));
                painter.drawText(QRect(5, height() / 2 + 16, width() - 10, 24), Qt::AlignCenter,
                                 painter.fontMetrics().elidedText(caption, Qt::ElideRight, width() - 12));
            }
        }
        if (const auto light = captureColor(); light.isValid()) {
            if (width() >= 120 && height() >= 60)
                badge(painter, QPoint(5, height() - painter.fontMetrics().height() - 12),
                      ui::text("采集 · %1 秒").arg(acquisition.interval() / 1000), light);
            else
                painter.fillRect(width() - 12, 5, 7, 7, light);
        }
        if (highlighted || (selected && border > 0)) {
            const int line = highlighted ? 2 : border;
            const qreal pad = line / 2.;
            painter.setPen(QPen(QColor(highlighted ? "#67dfb3" : "#65b8e2"), line));
            painter.drawRect(QRectF(rect()).adjusted(pad, pad, -pad, -pad));
        }
    }
    void mousePressEvent(QMouseEvent *event) override {
        cancelDrag();
        select();
        if (event->button() != Qt::LeftButton || idle() || !isVisible())
            return;
        pressed = true;
        origin = event->globalPosition().toPoint();
        pressGeneration = generation;
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if (!pressed)
            return;
        if (!(event->buttons() & Qt::LeftButton) || pressGeneration != generation)
            return cancelDrag();
        const QPoint point = event->globalPosition().toPoint();
        if (!dragging) {
            if (QLineF(origin, point).length() < 10)
                return;
            if (!beginDrag() || !pressed)
                return cancelDrag();
            dragging = true;
            setCursor(Qt::ClosedHandCursor);
        }
        highlight(atPoint(point));
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        const bool commit = dragging && pressGeneration == generation && event->button() == Qt::LeftButton;
        cancelDrag();
        if (commit)
            drop(event->globalPosition().toPoint());
    }
    bool event(QEvent *event) override {
        if (pressed) {
            if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::UngrabMouse ||
                event->type() == QEvent::Hide)
                cancelDrag();
            if ((event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) &&
                static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
                if (event->type() == QEvent::KeyPress)
                    cancelDrag();
                event->accept();
                return true;
            }
        }
        return QWidget::event(event);
    }
    void dragEnterEvent(QDragEnterEvent *event) override {
        pendingProfile = 0;
        if (external(event, false)) {
            event->setDropAction(Qt::CopyAction);
            event->accept();
            highlighted = true;
            update();
        }
    }
    void dragLeaveEvent(QDragLeaveEvent *) override {
        pendingProfile = 0;
        highlighted = false;
        update();
    }
    void dropEvent(QDropEvent *event) override {
        highlighted = false;
        update();
        if (external(event, true)) {
            event->setDropAction(Qt::CopyAction);
            event->accept();
        }
    }
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        cancelDrag();
        if (event->button() == Qt::LeftButton) {
            select();
            maximize();
        }
    }

  private:
    void highlight(Tile *next) {
        if (hover == next)
            return;
        if (hover) {
            hover->highlighted = false;
            hover->update();
        }
        hover = next;
        if (hover) {
            hover->highlighted = true;
            hover->update();
        }
    }
    void cancelDrag() {
        highlight(nullptr);
        if (dragging)
            setCursor(Qt::PointingHandCursor);
        dragging = pressed = false;
    }
    QPointer<Tile> hover;
    QPoint origin;
    quint64 pressGeneration = 0;
    bool pressed = false, dragging = false, highlighted = false, selected = false;
    void badge(QPainter &p, QPoint point, const QString &text, const QColor &color) {
        const auto font = p.fontMetrics();
        const int w = qMin(width() - 8, font.horizontalAdvance(text) + 12), h = font.height() + 6;
        point.setX(qBound(4, point.x(), width() - w - 4));
        point.setY(qBound(3, point.y(), qMax(3, height() - h - 3)));
        const QRect box(point, QSize(w, h));
        p.fillRect(box, QColor(5, 16, 26, 205));
        p.setPen(color);
        p.drawText(box, Qt::AlignCenter, font.elidedText(text, Qt::ElideRight, w - 8));
    }

    void drawOverlay(QPainter &p, const QRect &target) {
        p.save();
        p.setClipRect(target);
        p.setRenderHint(QPainter::Antialiasing);
        const double sx = double(target.width()) / picture.width();
        const double sy = double(target.height()) / picture.height();
        const auto results = overlay["detections"].toArray();
        for (const auto &value : results) {
            const auto result = value.toObject();
            const auto points = result["points"].toArray();
            if (points.size() != 4)
                continue;
            QPolygonF rect;
            for (const auto &point : points) {
                const auto xy = point.toArray();
                if (xy.size() == 2)
                    rect << QPointF(target.left() + xy[0].toDouble() * sx,
                                    target.top() + xy[1].toDouble() * sy);
            }
            if (rect.size() != 4)
                continue;
            const QColor ink =
                QColor::fromHsv((quint64(result["class_id"].toInt()) * 47 + 164) % 360, 165, 246);
            p.setPen(QPen(ink, 2));
            p.drawPolygon(rect);
            const QString label = result["label"].toString() + " " +
                                  QString::number(qRound(result["score"].toDouble() * 100)) + "%";
            badge(p, rect.boundingRect().topLeft().toPoint() - QPoint(0, p.fontMetrics().height() + 6), label,
                  ink);
        }
        p.restore();
        badge(p, QPoint(5, height() - p.fontMetrics().height() - 11),
              QString("本机分析  ·  %1").arg(results.size()), QColor("#82e0fc"));
    }
    int number;
    bool warning = false;
    QString caption;
    QImage picture;
    qint64 began = 0;
    QTimer expiry;
    QJsonObject overlay;
#ifdef Q_OS_WIN
    QTimer rateTimer;
    QElapsedTimer rateElapsed;
    qint64 frameBytes = 0;
    QLabel *rateLabel = nullptr;

    void resetOverlay() {
        lightning = false;
        if (showingRate())
            toggleRate();
    }
    void setRate(const QString &text) {
        rateLabel->setText(text);
        rateLabel->adjustSize();
        rateLabel->move(width() - rateLabel->width() - 5, height() - rateLabel->height() - 5);
        rateLabel->setVisible(width() >= rateLabel->width() + 10 && height() >= rateLabel->height() + 40);
    }
#endif
};

#ifdef Q_OS_WIN
// Only the video under the pointer owns the strip. It never participates in
// the tile layout or appears in snapshots, which read the decoded frame.
class FlowPanel final : public QFrame {
  public:
    explicit FlowPanel(QWidget *parent) : QFrame(parent) {
        setObjectName("flowPanel");
        setAttribute(Qt::WA_NoMousePropagation);
        setStyleSheet("#flowPanel {background:rgba(25,30,38,225); border-radius:4px;}");
        hide();
        dismiss.setSingleShot(true);
        connect(&dismiss, &QTimer::timeout, this, [this] {
            if (!underMouse())
                hide();
        });
    }
    void watch(Tile *tile) {
        tile->setMouseTracking(true);
        tile->installEventFilter(this);
        connect(&tile->channel, &Channel::ended, this, [this, tile] {
            if (target == tile)
                hide();
        });
    }
    GlyphButton *add(int icon, const char *id, const QString &label) {
        auto *button = new GlyphButton(icon, label, this);
        button->setObjectName(id);
        button->setFocusPolicy(Qt::NoFocus);
        buttons.append(button);
        return button;
    }
    QList<GlyphButton *> buttons;
    Tile *target = nullptr;
    std::function<void()> refresh;

  private:
    void display(Tile *tile) {
        const int n = buttons.size();
        const int columns = tile->width() >= n * 20 + 12 ? n : (n + 1) / 2;
        const int rows = columns == n ? 1 : 2;
        const int side = qMin(24, (tile->width() - 12) / columns);
        if (side < 20 || tile->height() < rows * side + 24)
            return hide();
        if (target != tile) {
            target = tile;
            setParent(tile);
        }
        const int width = columns * side + 4;
        setGeometry(tile->width() - width - 4, 4, width, rows * side + 4);
        for (int i = 0; i < n; ++i) {
            buttons[i]->setFixedSize(side, side);
            buttons[i]->move(2 + side * (i % columns), 2 + side * (i / columns));
        }
        refresh();
        show();
        raise();
        dismiss.start(2200);
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        auto *tile = static_cast<Tile *>(watched);
        const auto type = event->type();
        if (type == QEvent::Enter || type == QEvent::MouseMove) {
            if ((type != QEvent::MouseMove || !static_cast<QMouseEvent *>(event)->buttons()) &&
                !QApplication::activeModalWidget() && !QApplication::activePopupWidget() &&
                tile->isVisible() && !tile->idle()) {
                if (tile != target || !isVisible())
                    display(tile);
                else
                    dismiss.start(2200);
            }
        } else if (tile == target && isVisible()) {
            if (type == QEvent::Resize)
                display(tile);
            else if (type == QEvent::Leave || type == QEvent::Hide || type == QEvent::WindowDeactivate ||
                     type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick)
                hide();
        }
        return false;
    }
    QTimer dismiss;
};
#endif

QString defaultFolder() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    return QDir(dir).filePath("TOFU6");
}
} // namespace

struct VideoPage::Impl {
    explicit Impl(VideoPage *parent) : page(parent) {
        auto *box = new QVBoxLayout(page);
        box->setContentsMargins(0, 0, 0, 0);
        tabs = new VideoTabs;
        tabs->setDocumentMode(true);
        tabs->setObjectName("videoTabs");
        tabs->setStyleSheet("QTabWidget#videoTabs::pane { border:none; margin:0; padding:0; }");
        box->addWidget(tabs);
        auto *monitor = new QWidget;
        monitor->setObjectName("videoMonitor");
        monitor->setStyleSheet("QWidget#videoMonitor { background:#2d323a; }");
        auto *area = new QVBoxLayout(monitor);
        area->setContentsMargins(2, 2, 2, 0);
        area->setSpacing(2);
        grid = new QGridLayout;
#ifdef Q_OS_WIN
        grid->setSpacing(2);
#else
        grid->setSpacing(3);
#endif
        area->addLayout(grid, 1);
        auto *strip = new QWidget;
        strip->setObjectName("videoStrip");
        strip->setStyleSheet("QWidget#videoStrip{background:#42474f;}");
        auto *tools = new QHBoxLayout(strip);
#ifdef Q_OS_WIN
        tools->setContentsMargins(2, 1, 2, 1);
#else
        tools->setContentsMargins(2, 3, 2, 3);
#endif
        tools->setSpacing(0);
        area->addWidget(strip);
        tabs->addTab(monitor, "视频监看");
        review = new media::Review;
        review->recording = [this](const QString &file) {
            for (auto *tile : tiles) {
                const auto writing = tile->channel.writingFile();
                if (!writing.isEmpty() && QFileInfo(writing) == QFileInfo(file))
                    return true;
            }
            return false;
        };
        QObject::connect(review, &media::Review::showStatistics, page, &VideoPage::showStatistics);
        review->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        tabs->addTab(review, "本地回放");
        tabs->tabBar()->hide();
        folder = QSettings().value("video/folder", defaultFolder()).toString();
        review->setFolder(folder, true);
        QObject::connect(tabs, &QTabWidget::currentChanged, page, [this](int index) {
            tabs->updateGeometry();
            if (index == 1) {
                finishPatrol();
                sound->dismiss();
                settings->reject();
                for (auto *tile : tiles) {
                    stopAcquisition(tile);
                    tile->clearResults();
                }
                review->refresh();
            } else
                review->stop();
            applyVolume();
        });

        settings = new QDialog(page);
        settings->setWindowTitle("视频接入与录像设置");
        settings->setMinimumWidth(460);
        auto *options = new QVBoxLayout(settings);
        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        options->addLayout(form);
        split = new QComboBox;
        split->setObjectName("videoSplit");
        for (int count : VideoPage::layoutsAvailable) {
            const bool enabled =
                QSettings().value("desktop/layout" + QString::number(count), count <= 16).toBool();
            if (enabled)
                split->addItem(QString("%1 画面").arg(count), count);
            auto *btn = new GlyphButton(count, QString("%1 画面").arg(count), strip);
            btn->setCheckable(true);
            btn->setVisible(enabled);
            tools->addWidget(btn);
            layouts.append(btn);
            QObject::connect(btn, &QToolButton::clicked, page,
                             [this, count] { showGroup(count, count == 1 ? first : 0); });
        }
        if (!split->count())
            enableLayout(4, true);
        const int initial = split->findData(QSettings().value("video/layout", 4).toInt());
        split->setCurrentIndex(initial < 0 ? split->findData(fallbackLayout()) : initial);
        if (count() != 1)
            previousSplit = count();
        selector = new QComboBox;
        selector->setObjectName("videoSelector");
        for (int i = 1; i <= VideoPage::ChannelCount; ++i)
            selector->addItem(ui::text("通道 %1").arg(i));
        QSettings saved;
        if (count() == 1) {
            previousSplit = saved.value("video/previousSplit", 4).toInt();
            if (previousSplit == 1 || split->findData(previousSplit) < 0)
                previousSplit = fallbackLayout();
        }
        first =
            qBound(1, saved.value("video/first", 1).toInt(), VideoPage::ChannelCount - previousSplit + 1) - 1;
        zoom = count() != 1 && saved.value("video/zoom", false).toBool();
        selector->setCurrentIndex(
            qBound(1, saved.value("video/channel", 1).toInt(), VideoPage::ChannelCount) - 1);
        if (count() > 1 && !zoom && !inGroup())
            selector->setCurrentIndex(first);
        auto *layoutControls = new QHBoxLayout;
        layoutControls->addWidget(selector);
        layoutControls->addWidget(split);
        form->addRow("当前通道", layoutControls);
        mode = new QComboBox;
        mode->setObjectName("videoMode");
        mode->addItems({"RTSP / TCP", "RTSP / UDP", "HTTP(S)", "合成源", "本地视频"});
        form->addRow("视频源", mode);
        hardware = new QComboBox;
        hardware->setObjectName("videoHardware");
        hardware->setToolTip(
            "下次预览或回放时生效。列出 FFmpeg 支持的接口，硬件是否可用取决于本机设备与驱动。");
        hardware->addItem("软件解码", "none");
        hardware->addItem("自动选择", "auto");
        for (const auto &id :
             {"qsv", "cuda", "dxva2", "d3d11va", "videotoolbox", "vaapi", "vdpau", "d3d12va", "vulkan"})
            hardware->addItem(id, id);
        hardware->setCurrentIndex(qMax(0, hardware->findData(media::selectedDecoder())));
        QObject::connect(hardware, &QComboBox::currentIndexChanged, page,
                         [this] { QSettings().setValue("video/hardware", hardware->currentData()); });
        auto *decoderOptions = new QHBoxLayout;
        decoderOptions->addWidget(hardware, 1);
        auto *direct = new QCheckBox(ui::english() ? "Direct RGB" : "RGB 直传");
        direct->setObjectName("videoDirectPreview");
        direct->setChecked(saved.value("video/directPreview", false).toBool());
        direct->setToolTip(ui::english()
                               ? "On next live preview, skip JPEG conversion. Uses more pipe bandwidth. "
                                 "Audio and playback keep the compatible path."
                               : "下次预览跳过 JPEG 转换，会增加进程间传输量。启用音频和回放时使用兼容模式。");
        QObject::connect(direct, &QCheckBox::toggled, page,
                         [](bool on) { QSettings().setValue("video/directPreview", on); });
        decoderOptions->addWidget(direct);
        form->addRow("硬件解码", decoderOptions);
        auto *pictureOptions = new QHBoxLayout;
        imageFlag = new QComboBox;
        imageFlag->setObjectName("videoImageFlag");
        imageFlag->addItems({"速度优先", "质量优先", "均衡处理", "最快速度"});
        imageFlag->setCurrentIndex(media::selectedImageFlag());
        imageFlag->setToolTip(
            "下次预览或回放时生效。最快速度减少 RTSP 实时预览的等待，回放保留原有节奏，录像保留原始码流。");
        QObject::connect(imageFlag, &QComboBox::currentIndexChanged, page,
                         [](int i) { QSettings().setValue("video/imageFlag", i); });
        pictureOptions->addWidget(imageFlag, 1);
        pictureOptions->addWidget(new QLabel("选中边框"));
        auto *border = new QComboBox;
        border->setObjectName("videoBorder");
        for (int px = 0; px <= 5; ++px)
            border->addItem(ui::text("%1 像素").arg(px), px);
        border->setCurrentIndex(qBound(0, saved.value("video/border", 2).toInt(), 5));
        QObject::connect(border, &QComboBox::currentIndexChanged, page, [this](int px) {
            QSettings().setValue("video/border", px);
            for (auto *tile : tiles) {
                tile->border = px;
                tile->update();
            }
        });
        pictureOptions->addWidget(border);
        form->addRow("图像处理", pictureOptions);
        auto *networkOptions = new QHBoxLayout;
        transport = new QComboBox;
        transport->setObjectName("videoTransport");
        transport->addItems({"TCP", "UDP"});
        transport->setCurrentIndex(saved.value("video/transport", "TCP").toString() == "UDP" ? 1 : 0);
        transport->setToolTip("用于下次 RTSP 自动接入和手动预览默认值。当前连接保持原协议。");
        mode->setCurrentIndex(int(defaultRtsp()));
        QObject::connect(transport, &QComboBox::currentTextChanged, page, [this](const QString &value) {
            QSettings().setValue("video/transport", value);
            for (auto *tile : tiles)
                if (tile->idle() && (tile->input == Source::Tcp || tile->input == Source::Udp))
                    tile->input = defaultRtsp();
            mode->setCurrentIndex(int(tiles[selected()]->input));
        });
        networkOptions->addWidget(transport, 1);
        networkOptions->addWidget(new QLabel("网络超时"));
        checkTime = new QComboBox;
        checkTime->setObjectName("videoCheckTime");
        for (const int ms : {500, 1000, 3000, 5000, 8000, 10000, 15000, 30000})
            checkTime->addItem(QString("%1 秒").arg(ms / 1000.), ms);
        const int index = checkTime->findData(saved.value("video/checkTime", 3000).toInt());
        checkTime->setCurrentIndex(index < 0 ? 2 : index);
        checkTime->setToolTip(
            "下次监控预览时传给 FFmpeg 的网络超时。实际等待时间还受协议和 FFmpeg 版本影响。");
        QObject::connect(checkTime, &QComboBox::currentIndexChanged, page,
                         [this] { QSettings().setValue("video/checkTime", checkTime->currentData()); });
        networkOptions->addWidget(checkTime);
        form->addRow("RTSP 默认", networkOptions);
        location = new QLineEdit;
        location->setObjectName("videoLocation");
        location->setPlaceholderText("输入完整视频地址，连接后清空");
        location->setEchoMode(QLineEdit::Password);
        location->setClearButtonEnabled(true);
        form->addRow("视频地址", location);
        auto *bar = new QHBoxLayout;
        start = new QPushButton("预览");
        start->setObjectName("videoStart");
        authorized = new QPushButton("带账号预览");
        authorized->setObjectName("videoAuth");
        authorized->setToolTip("临时输入 RTSP 账号和密码，替换地址内原有的认证信息");
        stop = new QPushButton("停止");
        stop->setObjectName("videoStop");
        retry = new QCheckBox("断线重连");
        retry->setObjectName("videoRetry");
        retry->setChecked(true);
        retry->setToolTip("本通道断线后自动重试。取消勾选可立即取消待执行的重连。");
        bar->addWidget(start);
        bar->addWidget(authorized);
        bar->addWidget(stop);
        bar->addWidget(retry);
        options->addLayout(bar);
        auto *timing = new QHBoxLayout;
        auto *period = new QComboBox;
        period->setObjectName("videoCheckInterval");
        for (int sec : {0, 5, 8, 10, 30, 60})
            period->addItem(sec ? ui::text("%1 秒").arg(sec) : ui::english() ? "Off" : "关闭", sec);
        int savedPeriod = period->findData(saved.value("video/checkInterval", 10).toInt());
        period->setCurrentIndex(savedPeriod < 0 ? 3 : savedPeriod);
        period->setToolTip("检查已出图的网络摄像机。10 秒没有新画面且允许重连时，尝试重新连接。录像中跳过。");
        auto applyPeriod = [this, period] {
            inspector.stop();
            const int seconds = period->currentData().toInt();
            if (seconds)
                inspector.start(seconds * 1000);
        };
        inspector.setTimerType(Qt::PreciseTimer);
        QObject::connect(&inspector, &QTimer::timeout, page, [this] { inspectStreams(); });
        QObject::connect(period, &QComboBox::currentIndexChanged, page, [period, applyPeriod] {
            QSettings().setValue("video/checkInterval", period->currentData());
            applyPeriod();
        });
        applyPeriod();
        openGap = new QComboBox;
        openGap->setObjectName("videoOpenInterval");
        for (int ms : {0, 100, 300, 500, 1000, 2000, 3000, 5000})
            openGap->addItem(ms ? ui::text("%1 秒").arg(ms / 1000.) : ui::english() ? "0 s" : "同时", ms);
        const int savedGap = openGap->findData(saved.value("video/openInterval", 2000).toInt());
        openGap->setCurrentIndex(savedGap < 0 ? 5 : savedGap);
        QObject::connect(openGap, &QComboBox::currentIndexChanged, page,
                         [this] { QSettings().setValue("video/openInterval", openGap->currentData()); });
        auto *batch = new QPushButton("批量预览…");
        batch->setObjectName("videoBatch");
        QObject::connect(batch, &QPushButton::clicked, page, [this] { batchPreview(); });
        timing->addWidget(new QLabel("巡检周期"));
        timing->addWidget(period, 1);
        timing->addWidget(new QLabel("开流间隔"));
        timing->addWidget(openGap, 1);
        timing->addWidget(batch);
        options->addLayout(timing);

        auto *policies = new QHBoxLayout;
        options->addLayout(policies);
        autoRecord = new QCheckBox("自动录像");
        autoRecord->setObjectName("videoAutoRecord");
        autoRecord->setToolTip(
            "立即录制全部已就绪的通道和新接入的通道，优先于告警短录。每路使用额外的取流连接。");
        autoRecord->setChecked(QSettings().value("video/saveVideoAuto", false).toBool());
        segment = new QComboBox;
        segment->setObjectName("videoSegment");
        for (int minutes : {2, 3, 5, 10})
            segment->addItem(QString("%1 分钟").arg(minutes), minutes);
        int interval = segment->findData(QSettings().value("video/saveVideoInterval", 3).toInt());
        segment->setCurrentIndex(interval < 0 ? 1 : interval);
        segment->setToolTip("在指定时间后的首个关键帧切换分段");
        policies->addWidget(autoRecord);
        policies->addWidget(segment);
        policies->addStretch();
        auto *patrolLabel = new QLabel("轮巡间隔");
        patrolSeconds = new QSpinBox;
        patrolSeconds->setObjectName("videoPatrolSeconds");
        patrolSeconds->setRange(1, 3600);
        patrolSeconds->setSuffix(" 秒");
        patrolSeconds->setValue(QSettings().value("video/patrolSeconds", 10).toInt());
        policies->addWidget(patrolLabel);
        policies->addWidget(patrolSeconds);
        audioDefault = new QCheckBox("新视频源默认接收音频");
        audioDefault->setObjectName("videoAudioDefault");
        audioDefault->setChecked(QSettings().value("video/playAudio", false).toBool());
        audioDefault->setToolTip("已有单独音频偏好的地址沿用该偏好。静音仅影响播放，启用后录像可包含声音。");
        auto *audioRow = new QHBoxLayout;
        audioRow->addWidget(audioDefault);
#ifdef Q_OS_WIN
        // frmVideoPanelTool::initSound hides btnSound. Keep the monitor mixer available by opt-in.
        auto *showSound = new QCheckBox(ui::english() ? "Show volume button" : "显示音量按钮");
        showSound->setObjectName("videoShowSoundButton");
        showSound->setChecked(saved.value("video/showSoundButton", false).toBool());
        showSound->setToolTip(ui::english()
                                  ? "Only changes the monitor toolbar. Volume, mute and channel audio stay the same."
                                  : "只控制监控工具栏按钮的显示，不改变音量、静音或本路音频。");
        audioRow->addWidget(showSound);
#endif
        audioRow->addStretch();
        auto *cycleHint = new QLabel(ui::text("轮巡会切换当前通道和关联设备"));
        cycleHint->setWordWrap(ui::english());
        audioRow->addWidget(cycleHint);
        options->addLayout(audioRow);

        auto *events = new QHBoxLayout;
        options->addLayout(events);
        alarmPhoto = new QCheckBox("告警抓图");
        alarmMovie = new QCheckBox("告警短录");
        seconds = new QSpinBox;
        alarmPhoto->setObjectName("videoAlarmPhoto");
        alarmMovie->setObjectName("videoAlarmMovie");
        seconds->setObjectName("videoAlarmSeconds");
        seconds->setRange(5, 300);
        seconds->setValue(clientDefaults::alarmSeconds);
        seconds->setSuffix(" 秒");
        seconds->setEnabled(false);
        alarmPhoto->setToolTip("私有协议抓取同 IP 预览帧，JSON 协议保存设备原图。可在基本设置中切换。");
#ifdef Q_OS_WIN
        alarmMovie->setToolTip("告警短录按设定时长结束，期间重复告警不会延长录像。");
#else
        alarmMovie->setToolTip("重复告警延长自动录像，不改变手动录像的停止时间");
#endif
        allPhotos = new QPushButton("全部抓图");
        events->addWidget(alarmPhoto);
        events->addWidget(alarmMovie);
        events->addWidget(seconds);
        events->addStretch();
        events->addWidget(allPhotos);
        auto *commands = new QHBoxLayout;
        options->addLayout(commands);
        auto *choose = new QPushButton("保存目录…");
        choose->setObjectName("videoChooseFolder");
        auto *browse = new QPushButton("打开目录");
        auto *pick = new QPushButton("选择 FFmpeg…");
        auto *stopButton = new QPushButton("全部停止");
        stopButton->setObjectName("videoStopAll");
        browse->setObjectName("videoMediaBrowse");
        pick->setObjectName("videoPick");
        allPhotos->setObjectName("videoAllPhotos");
        for (auto *button : {choose, browse, pick, stopButton})
            commands->addWidget(button);
        summary = new QLabel;
        note = new QLabel("选择视频源后点预览。告警抓图和录像只与同一 IP 的预览联动。");
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        options->addWidget(note);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        buttons->button(QDialogButtonBox::Close)->setText("关闭");
        buttons->button(QDialogButtonBox::Close)->setObjectName("videoCloseSettings");
        QObject::connect(buttons, &QDialogButtonBox::rejected, settings, &QDialog::reject);
        QObject::connect(settings, &QDialog::finished, location, &QLineEdit::clear);
        auto *footer = new QHBoxLayout;
        footer->addWidget(summary);
        footer->addWidget(buttons);
        options->addLayout(footer);
        for (auto *button : settings->findChildren<QPushButton *>())
            button->setAutoDefault(false);

        tools->addStretch();
        patrol = new GlyphButton(Patrol, "轮巡已接入通道", strip);
        patrol->setObjectName("videoPatrol");
        patrol->setCheckable(true);
        tools->addWidget(patrol);
        sound = new media::SoundButton("video", strip);
#ifdef Q_OS_WIN
        sound->setFixedHeight(patrol->minimumHeight());
        sound->setVisible(showSound->isChecked());
        QObject::connect(showSound, &QCheckBox::toggled, page, [this](bool on) {
            if (!on)
                sound->dismiss();
            sound->setVisible(on);
            QSettings().setValue("video/showSoundButton", on);
        });
#endif
        tools->addWidget(sound);
        // frmVideoPanelTool::initIcon hides this control. Only its dedicated start/stop
        // events change the colour. It is independent of snapshots and the alarm list.
        alarmIndicator = new QPushButton(strip);
        alarmIndicator->setObjectName("btnAlarm");
        alarmIndicator->hide();
        tools->addWidget(alarmIndicator);
        alarmBlink = new QTimer(alarmIndicator);
        alarmBlink->setInterval(500);
        QObject::connect(alarmBlink, &QTimer::timeout, page, [this] { doAlarm(); });
        QObject::connect(sound, &media::SoundButton::levelChanged, page, [this] { applyVolume(); });
        QObject::connect(sound, &media::SoundButton::channelToggled, page,
                         [this](bool on) { changeAudio(on); });
        auto *configure = new GlyphButton(Connect, "视频接入与录像设置", strip);
        configure->setObjectName("videoConfigure");
        auto *end = new GlyphButton(Stop, "停止当前通道", strip);
        end->setObjectName("videoEnd");
        stopGlyph = end;
        photo = new GlyphButton(Camera, "抓图", strip);
        photo->setObjectName("videoSnapshot");
        rec = new GlyphButton(Record, "录像", strip);
        rec->setObjectName("videoRecord");
        rec->setCheckable(true);
        full = new GlyphButton(Full, "全屏监控", strip);
        full->setObjectName("videoFull");
        full->setCheckable(true);
        auto *latest = new GlyphButton(AlarmPicture, "显示报警图", strip);
        latest->setObjectName("btnShowAlarmImage");
        QObject::connect(latest, &QToolButton::clicked, page, &VideoPage::showAlarmImage);
        for (auto *btn : {configure, end, latest, photo, rec, full})
            tools->addWidget(btn);
        QObject::connect(configure, &QToolButton::clicked, page, [this] { showSettings(); });
        QObject::connect(end, &QToolButton::clicked, page, &VideoPage::stopCurrent);
        QObject::connect(full, &QToolButton::clicked, page, &VideoPage::fullscreenRequested);

#ifdef Q_OS_WIN
        flow = new FlowPanel(monitor);
        flowMarker = flow->add(Lightning, "btnCalcEnergy",
                               ui::english() ? "Local marker only. No energy calculation."
                                             : "仅切换本地闪电标记，不计算能量");
        // The bottom strip owns btnShowAlarmImage (global). This entry is per channel.
        flowAlarm = flow->add(AlarmPicture, "btnFlowAlarmImage", "显示报警图");
        flowPhoto = flow->add(Camera, "btnFlowSnap", "抓图");
        flowRecord = flow->add(Record, "btnFlowVideo", "录像");
        flowRate = flow->add(PreviewRate, "btnVideoRate",
                             ui::english() ? "Local preview data rate (kB/s)" : "本地预览画面数据量（kB/s）");
        flowSound = flow->add(ChannelAudio, "btnFlowSound", "接收本路音频");
        flowClose = flow->add(CloseChannel, "btnFlowClose", "停止当前通道");
        flowRecord->setCheckable(true);
        flowMarker->setCheckable(true);
        flowRate->setCheckable(true);
        flowSound->setCheckable(true);
        flow->refresh = [this] { syncFlow(); };
        for (auto *button : flow->buttons) {
            QObject::connect(button, &QAbstractButton::pressed, page, [this, button] {
                auto *tile = flow->target;
                if (!tile || !flow->isVisible())
                    return;
                press = {button, tile, tile->index(), selected(), tile->generation,
                         tile->channel.recording(), tile->channel.source().audio};
            });
            QObject::connect(button, &QAbstractButton::clicked, page, [this, button] {
                const auto before = press;
                press = {};
                if (before.button == button)
                    activateFlow(before);
                if (flow->isVisible())
                    syncFlow();
            });
        }
#endif
        for (int i = 0; i < VideoPage::ChannelCount; ++i) {
            auto *tile = new Tile(i + 1, monitor);
#ifdef Q_OS_WIN
            flow->watch(tile);
#endif
            tiles.append(tile);
            tile->input = defaultRtsp();
            QObject::connect(&tile->queued, &QTimer::timeout, tile, [this, tile] {
                const auto source = tile->queuedSource;
                tile->queuedSource = {};
                if (stoppingAll || !tile->idle() || source.channel != tile->index() + 1)
                    return;
                if (tile->autoRetry && source.mode != Source::Demo)
                    tile->retrySource = source;
                if (!tile->channel.start(source, media::tool("ffmpeg", preferred)))
                    tile->retrySource = {};
                if (tile == tiles[selected()])
                    selectedChanged();
                update();
            });
            tile->border = border->currentIndex();
            QObject::connect(&tile->resume, &QTimer::timeout, tile, [this, tile] { resumePreview(tile); });
            QObject::connect(&tile->indicator, &QTimer::timeout, tile, [this, tile] {
                tile->blinking = !tile->blinking;
                updateCaptureIndicator(tile);
            });
            QObject::connect(&tile->acquisition, &QTimer::timeout, tile, [this, tile] {
                if (!tile->isVisible() || !tile->channel.ready()) {
                    stopAcquisition(tile);
                    return;
                }
                if (tile->channel.frameCount() == tile->lastCaptured)
                    return;
                tile->lastCaptured = tile->channel.frameCount();
                const auto file = tile->channel.collect(directory("photo"));
                if (file.isEmpty())
                    stopAcquisition(tile);
                else if (tile->firstCollection) {
                    tile->firstCollection = false;
                    emit page->tipRequested(ui::text("采集数据已保存到文件夹") + '\n' +
                                            QDir::toNativeSeparators(QFileInfo(file).absolutePath()));
                }
            });
            tile->select = [this, tile] {
                finishPatrol();
                selector->setCurrentIndex(tile->index());
            };
            tile->beginDrag = [this, tile] {
                if (!canMove(tile))
                    return false;
                emit page->pollSwitching();
                return canMove(tile);
            };
            tile->atPoint = [this](QPoint p) { return tileAt(p); };
            tile->drop = [this, tile](QPoint p) { dropTile(tile, p); };
            tile->external = [this, tile](QDropEvent *event, bool commit) {
                return externalDrop(tile, event, commit);
            };
            tile->maximize = [this] {
                finishPatrol();
                if (count() == 1) {
                    showGroup(previousSplit, first);
                    return;
                }
                zoom = !zoom;
                if (!zoom && !inGroup())
                    selector->setCurrentIndex(first);
                arrange();
            };
            tile->setContextMenuPolicy(Qt::CustomContextMenu);
            QObject::connect(tile, &QWidget::customContextMenuRequested, page, [this, tile](QPoint p) {
                tile->select();
                QMenu menu(tile);
                if (count() > 1 || previousSplit > 1)
                    menu.addAction(zoom || count() == 1 ? "恢复分屏" : "放大画面", page, tile->maximize);
                menu.addAction("视频接入与录像设置…", page, [this] { showSettings(); });
                menu.addAction("停止当前通道", stop, &QPushButton::click)->setEnabled(stop->isEnabled());
                auto *audio = menu.addAction(current().source().audio ? "停止接收本路音频" : "接收本路音频",
                                             page, [this] { changeAudio(!current().source().audio); });
                audio->setObjectName("videoSourceAudio");
                audio->setEnabled(canChangeAudio());
                menu.addSeparator();
                menu.addAction("抓图", photo, &QToolButton::click)->setEnabled(photo->isEnabled());
                const bool running = tile->acquisition.isActive();
                const auto generation = tile->generation;
                auto *collect = menu.addAction(
                    running ? "停止数据采集" : "数据采集…", page, [this, tile, generation, running] {
                        if (tile->generation != generation || tile != tiles[selected()])
                            return;
                        if (running == tile->acquisition.isActive())
                            page->toggleAcquisition();
                    });
                collect->setObjectName("videoAcquisition");
                collect->setEnabled(running || tile->channel.ready());
                menu.addAction(rec->toolTip(), rec, &QToolButton::click)->setEnabled(rec->isEnabled());
                menu.addAction(full->toolTip(), full, &QToolButton::click);
                menu.addSeparator();
                menu.addAction("全部抓图", allPhotos, &QPushButton::click)
                    ->setEnabled(allPhotos->isEnabled());
                menu.addAction("全部停止", page, &VideoPage::stopAll);
                menu.addSeparator();
                for (int index = 0; index < split->count(); ++index) {
                    const int n = split->itemData(index).toInt();
                    if (n == 1)
                        continue;
                    auto *group = menu.addMenu(ui::text("切换到%1画面").arg(n));
                    const int limit = (n == 4 || n == 6) ? 36 : VideoPage::ChannelCount;
                    auto add = [this, group, n](int base) {
                        const auto text = ui::text("通道%1–通道%2").arg(base + 1).arg(base + n);
                        auto *entry = group->addAction(text, page, [this, n, base] { showGroup(n, base); });
                        entry->setObjectName(QString("videoGroup%1From%2").arg(n).arg(base + 1));
                        entry->setCheckable(true);
                        entry->setChecked(count() == n && first == base && !zoom);
                    };
                    for (int base = 0; base + n <= limit; base += n)
                        add(base);
                    if (n == 25 || n == 36)
                        add(VideoPage::ChannelCount - n);
                    if (n == 13)
                        add(51); // The original last 13-tile page is channels 52–64.
                }
                menu.exec(tile->mapToGlobal(p));
            });
            QObject::connect(&tile->channel, &Channel::status, page,
                             [this, tile](const QString &s, bool err) {
                                 const int i = tile->index();
                                 const QString text = QString("通道 %1    %2").arg(i + 1).arg(s);
                                 if (err || i == selected())
                                     note->setText(text);
                                 emit page->activity(text, i + 1);
                                 update();
                             });
            QObject::connect(&tile->channel, &Channel::frame, page, [this, tile] {
                const int i = tile->index();
                if (tile->channel.frameCount() == 1) {
                    beginContinuous(tile);
                    if (i == selected())
                        selectedChanged();
                }
            });
            QObject::connect(&tile->channel, &Channel::ended, page, [this, tile] {
                const int i = tile->index();
                stopAcquisition(tile);
                if (!tile->retrySource.location.isEmpty() && tile->channel.retryAllowed()) {
                    const int delay = qMin(30, 3 << qMin(4, tile->failures++));
                    tile->scheduleRetry(delay);
                    emit page->activity(QString("通道 %1 断开，%2 秒后重连").arg(i + 1).arg(delay), i + 1);
                } else
                    tile->retrySource = {};
                if (!tile->stopping && i == selected())
                    selectedChanged();
                update();
            });
            QObject::connect(&tile->reconnect, &QTimer::timeout, tile, [this, tile] {
                if (stoppingAll || tile->retrySource.location.isEmpty())
                    return;
                if (tile->channel.recording() || tile->channel.active()) {
                    tile->reconnect.start(500);
                    return;
                }
                if (!tile->channel.start(tile->retrySource, media::tool("ffmpeg", preferred)))
                    tile->retrySource = {};
                update();
            });
            QObject::connect(&tile->channel, &Channel::saved, page, [this, tile](const QString &file) {
                const int i = tile->index();
                note->setText(ui::text("已保存    ") + QDir::toNativeSeparators(file));
                emit page->activity(
                    QString("通道 %1 已保存%2").arg(i + 1).arg(file.endsWith(".jpg") ? "截图" : "录像"),
                    i + 1);
                update();
            });
        }
        QObject::connect(split, &QComboBox::currentIndexChanged, page, [this] {
            if (!changingGroup)
                showGroup(count(), count() == 1 ? first : 0);
        });
        QObject::connect(selector, &QComboBox::currentIndexChanged, page, [this] {
            if (!advancing)
                finishPatrol();
            location->clear();
            if (count() != 1 && !inGroup())
                zoom = true;
            mode->setCurrentIndex(int(tiles[selected()]->input));
            retry->setChecked(tiles[selected()]->autoRetry);
            arrange();
            selectedChanged();
        });
        QObject::connect(retry, &QCheckBox::clicked, page, [this](bool enabled) {
            auto *tile = tiles[selected()];
            tile->autoRetry = enabled;
            if (!enabled) {
                tile->retrySource = {};
                if (tile->reconnect.isActive())
                    page->stopCurrent();
            } else if (tile->channel.active() && tile->input != Source::Demo && tile->input != Source::Local)
                tile->retrySource = tile->channel.source();
            update();
        });
        QObject::connect(mode, &QComboBox::currentIndexChanged, page, [this](int idx) {
            tiles[selected()]->input = static_cast<Source::Mode>(idx);
            location->setPlaceholderText(ui::text(idx == Source::Local
                                                       ? "输入本地视频绝对路径，或直接拖入空闲画面"
                                                       : "输入完整视频地址，连接后清空"));
            update();
        });
        QObject::connect(location, &QLineEdit::returnPressed, start, &QPushButton::click);
        QObject::connect(start, &QPushButton::clicked, page, [this] {
            const auto input = tiles[selected()]->input;
            const Source src{input, input == Source::Demo ? QString() : location->text().trimmed(),
                             selected() + 1};
            launch(src, retry->isChecked());
        });
        QObject::connect(authorized, &QPushButton::clicked, page, [this] {
            const Source src{tiles[selected()]->input, location->text().trimmed(), selected() + 1};
            if (!src.valid() || (src.mode != Source::Tcp && src.mode != Source::Udp)) {
                note->setText("请先输入完整的 RTSP 地址，或从设备档案、ONVIF 选择码流");
                return;
            }
            QDialog prompt(page);
            prompt.setWindowTitle("本次 RTSP 预览");
            auto *form = new QFormLayout(&prompt);
            const auto url = QUrl(src.location);
            form->addRow("设备", new QLabel(url.host() + ":" + QString::number(url.port(554))));
            auto *user = new QLineEdit;
            auto *password = new QLineEdit;
            user->setObjectName("videoAuthUser");
            password->setObjectName("videoAuthPassword");
            password->setEchoMode(QLineEdit::Password);
            form->addRow("账号", user);
            form->addRow("密码", password);
            form->addRow(new QLabel("直接输入原始字符。本次账号将替换地址中的认证信息，不写入档案。"));
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
            auto *submit = buttons->button(QDialogButtonBox::Ok);
            submit->setText("开始预览");
            submit->setEnabled(false);
            QObject::connect(user, &QLineEdit::textChanged, submit, [submit](const QString &text) {
                submit->setEnabled(!text.isEmpty() && !text.contains(':'));
            });
            QObject::connect(buttons, &QDialogButtonBox::accepted, &prompt, &QDialog::accept);
            QObject::connect(buttons, &QDialogButtonBox::rejected, &prompt, &QDialog::reject);
            form->addRow(buttons);
            if (prompt.exec() != QDialog::Accepted)
                return;
            if (src.channel != selected() + 1 || src.location != location->text().trimmed() ||
                src.mode != tiles[selected()]->input) {
                note->setText("视频源已变化，请重新确认账号");
                return;
            }
            auto input = src.withCredentials(user->text(), password->text());
            password->clear();
            user->clear();
            launch(input, retry->isChecked());
        });
        QObject::connect(stop, &QPushButton::clicked, page, &VideoPage::stopCurrent);
        QObject::connect(autoRecord, &QCheckBox::toggled, page, [this](bool on) {
            QSettings().setValue("video/saveVideoAuto", on);
            for (auto *tile : tiles) {
                if (on)
                    beginContinuous(tile);
                else if (tile->channel.continuous())
                    tile->channel.stopRecording();
            }
            update();
        });
        QObject::connect(segment, &QComboBox::currentIndexChanged, page,
                         [this] { QSettings().setValue("video/saveVideoInterval", segment->currentData()); });
        QObject::connect(audioDefault, &QCheckBox::clicked, page,
                         [](bool enabled) { QSettings().setValue("video/playAudio", enabled); });
        patrolTimer.setTimerType(Qt::PreciseTimer);
        QObject::connect(patrolSeconds, &QSpinBox::valueChanged, page, [this](int seconds) {
            QSettings().setValue("video/patrolSeconds", seconds);
            patrolTimer.setInterval(seconds * 1000);
        });
        QObject::connect(&patrolTimer, &QTimer::timeout, page, [this] {
            if (QApplication::mouseButtons() == Qt::NoButton && !QApplication::activeModalWidget() &&
                !QApplication::activePopupWidget() && page->isVisible())
                advance();
        });
        QObject::connect(patrol, &QToolButton::clicked, page, [this](bool on) {
            if (!on) {
                finishPatrol();
                return;
            }
            beforeZoom = zoom;
            zoom = true;
            patrolTimer.start(patrolSeconds->value() * 1000);
            if (!current().ready())
                advance();
            else
                arrange();
        });
        QObject::connect(alarmMovie, &QCheckBox::toggled, page, [this](bool enabled) {
            seconds->setEnabled(enabled);
            if (!enabled)
                for (auto *tile : tiles)
                    tile->channel.cancelAlarm();
            update();
        });
        QObject::connect(allPhotos, &QPushButton::clicked, page, [this] {
            int total = 0, captured = 0;
            for (auto *tile : tiles) {
                if (!tile->channel.ready())
                    continue;
                ++total;
                if (!tile->channel.snapshot(directory("photo")).isEmpty())
                    ++captured;
            }
            note->setText(ui::text("全部抓图    已保存 %1 / %2 张").arg(captured).arg(total));
            if (captured)
                emit page->tipRequested(note->text() + '\n' + QDir::toNativeSeparators(directory("photo")));
        });
        QObject::connect(photo, &QToolButton::clicked, page, [this] {
            const auto file = current().snapshot(directory("photo"));
            if (!file.isEmpty())
                emit page->tipRequested(ui::text("截图已保存到文件") + '\n' + QDir::toNativeSeparators(file));
        });
        QObject::connect(rec, &QToolButton::clicked, page, [this] {
            if (current().recording()) {
                current().stopRecording();
            } else if (manualRecordingAllowed() && current().record(directory("video"))) {
                note->setText("正在录制。实时源会使用第二条视频连接。");
                emit page->activity(QString("通道 %1 开始录像").arg(selected() + 1), selected() + 1);
            }
            update();
        });
        QObject::connect(choose, &QPushButton::clicked, page, [this] {
            auto path = QFileDialog::getExistingDirectory(page, "选择抓图及录像目录", folder);
            if (path.isEmpty())
                return;
            folder = path;
            QSettings().setValue("video/folder", folder);
            review->setFolder(folder, true);
            note->setText(ui::text("保存目录    ") + QDir::toNativeSeparators(folder));
        });
        QObject::connect(browse, &QPushButton::clicked, page, [this] {
            if (QDir().mkpath(folder))
                QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
            else
                note->setText("无法打开保存目录");
        });
        QObject::connect(pick, &QPushButton::clicked, page, [this] {
            const QString file = QFileDialog::getOpenFileName(page, "选择可信的 FFmpeg 可执行文件");
            if (file.isEmpty())
                return;
            const QFileInfo info(file);
            if (!info.isFile() || !info.isExecutable()) {
                note->setText("文件没有执行权限");
                return;
            }
            preferred = file;
            probeHardware();
            review->setTool(file);
            note->setText("本次运行将使用所选 FFmpeg");
        });
        QObject::connect(stopButton, &QPushButton::clicked, page, &VideoPage::stopAll);
        auto *timer = new QTimer(page);
        QObject::connect(timer, &QTimer::timeout, page, [this] {
            update();
            // Recorder and FFmpeg shutdown may outlive the immediate source invalidation.
            if (awaitingIdle && tiles[selected()]->idle())
                selectedChanged();
        });
        timer->start(300);
        arrange();
        applyVolume();
        if (media::tool("ffmpeg").isEmpty())
            note->setText("未找到 FFmpeg，安装后重启或选择本机 FFmpeg。图片仍可浏览。");
    }

    QString directory(const QString &key) const {
        const auto custom = QSettings().value("media/" + key).toString().trimmed();
        return custom.isEmpty() ? folder : custom;
    }

    int selected() const { return selector->currentIndex(); }
    int count() const { return split->currentData().toInt(); }
    Channel &current() const { return tiles[selected()]->channel; }

    Source::Mode defaultRtsp() const { return transport->currentIndex() == 1 ? Source::Udp : Source::Tcp; }
    void inspectStreams() {
        if (stoppingAll)
            return;
        for (auto *tile : tiles)
            if (tile->queued.isActive())
                return;
        for (auto *tile : tiles) {
            if (!tile->autoRetry || tile->retrySource.location.isEmpty() || !tile->channel.ready() ||
                tile->channel.recording() || tile->starting || tile->stopping || tile->paused() ||
                !tile->lastImage.isValid() || tile->lastImage.elapsed() < 10000)
                continue;
            // Channel::ended uses the existing retry policy, preserving cancellation and credentials.
            tile->channel.stop();
            emit page->activity(
                QString("通道 %1 巡检发现 10 秒没有新画面，已请求重连").arg(tile->index() + 1),
                tile->index() + 1);
        }
    }
    void batchPreview() {
        QList<Tile *> free;
        for (auto *tile : tiles)
            if (tile->isVisible() && tile->idle())
                free.append(tile);
        if (free.size() < 2) {
            fail("批量预览需要至少两个可见的空闲通道，请切换分屏或先停止部分通道");
            return;
        }
        QDialog dialog(settings);
        dialog.setWindowTitle("批量预览");
        dialog.setObjectName("videoBatchDialog");
        auto *body = new QVBoxLayout(&dialog);
        auto *demo = new QCheckBox("使用合成源");
        demo->setObjectName("videoBatchDemo");
        auto *retryBatch = new QCheckBox("断线重连");
        retryBatch->setObjectName("videoBatchRetry");
        retryBatch->setChecked(true);
        auto *line = new QHBoxLayout;
        line->addWidget(demo);
        line->addWidget(retryBatch);
        line->addStretch();
        line->addWidget(new QLabel("通道数"));
        auto *number = new QSpinBox;
        number->setObjectName("videoBatchCount");
        number->setRange(2, int(free.size()));
        line->addWidget(number);
        body->addLayout(line);
        body->addWidget(new QLabel(
            ui::text("按下列顺序启动预览，间隔 %1。地址仅供本次使用。").arg(openGap->currentText())));
        auto *fields = new QTableWidget(int(free.size()), 2);
        fields->setHorizontalHeaderLabels({"通道", "RTSP 或 HTTP(S) 视频地址"});
        fields->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        fields->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        fields->verticalHeader()->hide();
        fields->setMinimumWidth(380);
        fields->setEditTriggers(QAbstractItemView::NoEditTriggers);
        QList<QLineEdit *> addresses;
        QList<quint64> revisions;
        for (int row = 0; row < free.size(); ++row) {
            auto *input = new QLineEdit;
            input->setEchoMode(QLineEdit::Password);
            input->setObjectName(QString("videoBatchAddress%1").arg(row + 1));
            input->setPlaceholderText("输入完整视频地址");
            addresses.append(input);
            revisions.append(free[row]->generation);
            fields->setItem(row, 0, new QTableWidgetItem(QString::number(free[row]->index() + 1)));
            fields->setCellWidget(row, 1, input);
            fields->setRowHidden(row, row >= number->value());
        }
        body->addWidget(fields);
        QObject::connect(number, &QSpinBox::valueChanged, &dialog, [fields](int count) {
            for (int row = 0; row < fields->rowCount(); ++row)
                fields->setRowHidden(row, row >= count);
        });
        QObject::connect(demo, &QCheckBox::toggled, &dialog, [addresses, retryBatch](bool on) {
            retryBatch->setEnabled(!on);
            for (auto *input : addresses)
                input->setEnabled(!on);
        });
        auto *notice = new QLabel;
        notice->setWordWrap(true);
        if (autoRecord->isChecked())
            notice->setText("自动录像已启用，所有新通道都将录制。");
        body->addWidget(notice);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto *run = buttons->button(QDialogButtonBox::Ok);
        run->setText("开始预览");
        run->setObjectName("videoBatchStart");
        buttons->button(QDialogButtonBox::Cancel)->setText("取消");
        buttons->button(QDialogButtonBox::Cancel)->setObjectName("videoBatchCancel");
        body->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
            if (media::tool("ffmpeg", preferred).isEmpty())
                return notice->setText("找不到 FFmpeg，请先在视频设置中选择可执行文件。");
            QList<Source> sources;
            for (int i = 0; i < number->value(); ++i) {
                auto *tile = free[i];
                if (stoppingAll || !tile->isVisible() || !tile->idle() || tile->generation != revisions[i])
                    return notice->setText("通道状态已变化，请取消并重新选择。");
                const auto url = demo->isChecked() ? QString() : addresses[i]->text().trimmed();
                const auto scheme = QUrl(url).scheme();
                Source source{demo->isChecked()
                                  ? Source::Demo
                                  : (scheme == "http" || scheme == "https" ? Source::Http : defaultRtsp()),
                              url, tile->index() + 1};
                if (!source.valid())
                    return notice->setText(
                        ui::text("通道 %1 的地址无效，未启动任何预览。").arg(source.channel));
                applySourceOptions(source, false);
                sources.append(source);
            }
            const int delay = openGap->currentData().toInt();
            for (int i = 0; i < sources.size(); ++i)
                free[i]->enqueue(sources[i], i * delay, retryBatch->isChecked());
            dialog.accept();
        });
        if (dialog.exec() == QDialog::Accepted) {
            mode->setCurrentIndex(int(tiles[selected()]->input));
            retry->setChecked(tiles[selected()]->autoRetry);
            settings->accept();
            update();
        }
    }
    void resumePreview(Tile *tile) {
        if (!tile->paused() || stoppingAll)
            return;
        // A previous FFmpeg process may still be draining its final recording bytes.
        if (tile->stopping || tile->channel.active() || tile->channel.recording()) {
            tile->resume.start(100);
            return;
        }
        const Source source = tile->pausedSource;
        tile->clearPause();
        if (tile->autoRetry)
            tile->retrySource = source;
        if (!tile->channel.start(source, media::tool("ffmpeg", preferred)))
            tile->retrySource = {};
        if (tile == tiles[selected()])
            selectedChanged();
        update();
    }
    void updateCaptureIndicator(Tile *tile) {
        tile->update();
#ifdef Q_OS_WIN
        // The shared toolbar can hover over a different channel from the selected one.
        if (flow->target == tile)
            flowPhoto->setIndicatorColor(tile->captureIconColor());
#endif
    }
    void stopAcquisition(Tile *tile) {
        if (!tile->acquisition.isActive())
            return;
        tile->acquisition.stop();
        tile->indicator.stop();
        updateCaptureIndicator(tile);
        emit page->activity(QString("通道 %1 已停止数据采集").arg(tile->index() + 1), tile->index() + 1);
    }
    void startAcquisition(Tile *tile, const std::function<bool()> &prepare) {
        if (!tile->channel.ready() || !tile->isVisible() || tile->acquisition.isActive())
            return;
        const auto generation = tile->generation;
        QDialog prompt(page);
        prompt.setObjectName("videoAcquisitionDialog");
        prompt.setWindowTitle(ui::text("通道 %1 数据采集").arg(tile->index() + 1));
        auto *form = new QFormLayout(&prompt);
        auto *interval = new QSpinBox;
        interval->setObjectName("videoAcquisitionSeconds");
        interval->setRange(1, std::numeric_limits<int>::max() / 1000);
        interval->setValue(QSettings().value("video/acquisitionInterval", 1).toInt());
        interval->setSuffix(" 秒");
        form->addRow("采集间隔", interval);
        auto *path = new QLabel(QDir::toNativeSeparators(directory("photo")));
        path->setTextFormat(Qt::PlainText);
        path->setWordWrap(true);
        path->setMaximumWidth(340);
        form->addRow("图片目录", path);
        QCheckBox *setup = nullptr;
        if (prepare) {
            setup = new QCheckBox("同步设置设备（将清除围栏和屏蔽区）");
            setup->setObjectName("videoAcquisitionPrepare");
            form->addRow(setup);
            form->addRow(new QLabel("不勾选时仅在本机采集。右键可停止采集。"));
        } else
            form->addRow(new QLabel("仅在本机定时保存当前视频帧。右键可停止采集。"));
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setObjectName("videoAcquisitionStart");
        buttons->button(QDialogButtonBox::Ok)->setText("开始采集");
        buttons->button(QDialogButtonBox::Cancel)->setObjectName("videoAcquisitionCancel");
        buttons->button(QDialogButtonBox::Cancel)->setText("取消");
        QObject::connect(buttons, &QDialogButtonBox::accepted, &prompt, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &prompt, &QDialog::reject);
        form->addRow(buttons);
        if (prompt.exec() != QDialog::Accepted || tile->generation != generation ||
            tile != tiles[selected()] || !tile->channel.ready() || !tile->isVisible())
            return;
        if (setup && setup->isChecked() &&
            (!prepare() || tile->generation != generation || tile != tiles[selected()] ||
             !tile->isVisible() || !tile->channel.ready() || tile->acquisition.isActive()))
            return;
        const int sec = interval->value();
        QSettings().setValue("video/acquisitionInterval", sec);
        tile->lastCaptured = tile->channel.frameCount();
        tile->firstCollection = true;
        tile->blinking = false;
        tile->indicator.start(1200);
        tile->acquisition.start(sec * 1000);
        updateCaptureIndicator(tile);
        emit page->activity(
            QString("通道 %1 已开始数据采集，每 %2 秒保存一帧").arg(tile->index() + 1).arg(sec),
            tile->index() + 1);
    }
    bool canUseTile(Tile *tile) const {
        return !stoppingAll && !tile->paused() && !tile->queued.isActive() && !settings->isVisible() &&
               !QApplication::activeModalWidget() && tabs->currentIndex() == 0 && tile->isVisible() &&
               !tile->starting && !tile->stopping;
    }
    bool canDrop(Tile *tile) const { return canUseTile(tile) && (!allowDrag || allowDrag()); }
    bool canMove(Tile *tile) const { return canDrop(tile) && tile == tiles[selected()] && !tile->idle(); }
#ifdef Q_OS_WIN
    struct FlowPress {
        GlyphButton *button = nullptr;
        Tile *tile = nullptr;
        int index = -1, selection = -1;
        quint64 generation = 0;
        bool recording = false, audio = false;
    } press;
    FlowPanel *flow = nullptr;
    GlyphButton *flowMarker, *flowAlarm, *flowPhoto, *flowRecord, *flowRate, *flowSound, *flowClose;

    void syncFlow() {
        auto *tile = flow->target;
        if (!tile || tile->idle() || !tile->isVisible())
            return flow->hide();
        auto &input = tile->channel;
        // Only a channel switch, teardown or audio reconnect needs to touch
        // the linked device. Keep current-channel tools aligned with the strip.
        const bool canSwitch = canDrop(tile);
        const bool allowed = canSwitch || (tile == tiles[selected()] && canUseTile(tile));
        flowMarker->setEnabled(allowed && input.ready());
        flowMarker->setChecked(tile->lightning);
        flowRate->setEnabled(allowed && input.ready());
        flowRate->setChecked(tile->showingRate());
        flowAlarm->setEnabled(allowed);
        flowPhoto->setEnabled(allowed && input.ready());
        flowPhoto->setIndicatorColor(tile->captureIconColor());
        flowRecord->setEnabled(allowed && canRecord(input));
        flowRecord->setChecked(input.recording());
        flowRecord->setToolTip(recordTip(input));
        flowRecord->setAccessibleName(flowRecord->toolTip());
        flowSound->setEnabled(canSwitch && canChangeAudio(input));
        flowSound->setChecked(input.source().audio);
        flowSound->setToolTip(ui::text(input.source().audio ? "停止接收本路音频" : "接收本路音频"));
        flowSound->setAccessibleName(flowSound->toolTip());
        flowClose->setEnabled(canSwitch);
    }
    void activateFlow(const FlowPress &before) {
        auto *tile = before.tile;
        const bool switching = before.index != before.selection;
        const bool needsGuard = switching || before.button == flowSound || before.button == flowClose;
        const auto valid = [&] {
            return tile->generation == before.generation && tile->index() == before.index &&
                   (needsGuard ? canDrop(tile) : canUseTile(tile)) && !tile->idle() &&
                   tile->channel.recording() == before.recording &&
                   tile->channel.source().audio == before.audio;
        };
        // A press must not follow a source replacement, layout swap or patrol
        // switch. Selection itself may synchronously invoke workbench handlers.
        if (!flow->isVisible() || flow->target != tile || before.selection != selected() || !valid())
            return;
        if (switching)
            tile->select();
        if (tiles[selected()] != tile || !valid())
            return;
        if (before.button == flowMarker && tile->channel.ready())
            tile->lightning = !tile->lightning;
        else if (before.button == flowRate && tile->channel.ready())
            tile->toggleRate();
        else if (before.button == flowAlarm) {
            flow->hide();
            emit page->showChannelAlarmImage(before.index + 1);
        } else if (before.button == flowPhoto)
            photo->click();
        else if (before.button == flowRecord && canRecord(tile->channel))
            rec->click();
        else if (before.button == flowSound && canChangeAudio())
            changeAudio(!before.audio);
        else if (before.button == flowClose && stopGlyph->isEnabled()) {
            flow->hide();
            confirmStop(tile, false);
        }
    }
#endif
    void confirmStop(Tile *tile, bool dragged) {
        const int from = tile->index();
        const auto generation = tile->generation;
        const auto recording = tile->channel.recording();
        const auto text = ui::english()
                              ? QString("Stop channel %1 and disconnect its linked controls?%2")
                                    .arg(from + 1)
                                    .arg(recording ? " Recording will also stop." : "")
                              : QString("停止通道 %1 并断开关联控制？%2")
                                    .arg(from + 1)
                                    .arg(recording ? "正在进行的录像也将结束。" : "");
        if (QMessageBox::question(page, ui::text(dragged ? "拖出监控区" : "停止当前通道"), text,
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes ||
            !canMove(tile) || tile->generation != generation || tile->index() != from ||
            (!recording && tile->channel.recording()))
            return;
        emit page->dragStopped(from + 1);
        if (tile == tiles[selected()] && tile->generation == generation)
            page->stopCurrent();
    }
    Tile *tileAt(QPoint p) const {
        for (auto *tile : tiles)
            if (tile->isVisible() && tile->rect().contains(tile->mapFromGlobal(p)))
                return tile;
        return nullptr;
    }
    void dropTile(Tile *tile, QPoint p) {
        if (!canMove(tile))
            return;
        const int from = tile->index();
        auto *other = tileAt(p);
        if (!other) {
            // The gutters between pictures should never be interpreted as a request to stop.
            if (grid->geometry().contains(tile->parentWidget()->mapFromGlobal(p)))
                return;
            confirmStop(tile, true);
            return;
        }
        if (other == tile || !canDrop(other))
            return;
        const int to = other->index();
        // Move live widgets and their decoder/recorder together. No reconnection, no file truncation.
        tiles.swapItemsAt(from, to);
        tile->assign(to + 1);
        other->assign(from + 1);
        emit page->channelsSwapped(from + 1, to + 1);
        selector->setCurrentIndex(to);
    }
    static bool localMovie(const QString &file) {
        const auto path = QDir::fromNativeSeparators(file);
        if (path.startsWith("//") || !QDir::isAbsolutePath(path))
            return false;
        const QFileInfo info(path);
        static const QStringList formats{"mp4", "m4v", "mov",  "mkv",  "avi",
                                         "flv", "ts",  "h264", "h265", "webm"};
        return formats.contains(info.suffix().toLower()) && !info.isSymLink() && info.isFile() &&
               info.isReadable();
    }
    bool externalDrop(Tile *tile, QDropEvent *event, bool commit) {
        if (!event->possibleActions().testFlag(Qt::CopyAction) || !canDrop(tile) || !tile->idle())
            return false;
        const auto *mime = event->mimeData();
        if (event->source()) {
            int stream = -1;
            const auto id = media::droppedProfile(page, event->source(), mime, &stream);
            if (!id || (commit && (id != tile->pendingProfile || stream != tile->pendingStream)))
                return false;
            if (!commit) {
                tile->pendingProfile = id;
                tile->pendingStream = stream;
            } else
                emit page->deviceDropped(tile->index() + 1, id, stream);
            return true;
        }
        if (!mime->hasUrls() || mime->urls().size() != 1)
            return false;
        const auto url = mime->urls().constFirst();
        if (!url.isLocalFile() || !url.authority().isEmpty() || url.hasQuery() || url.hasFragment() ||
            !localMovie(url.toLocalFile()) || review->recording(url.toLocalFile()))
            return false;
        if (!commit)
            return true;
        tile->select();
        return canDrop(tile) && tile->idle() &&
               launch({Source::Local, url.toLocalFile(), tile->index() + 1}, false);
    }

    bool manualRecordingAllowed() const {
#ifdef Q_OS_WIN
        // The live toolbar and the tile menu share the same recording action (manual §§5.1, 5.3).
        return !autoRecord->isChecked() && !alarmMovie->isChecked();
#else
        return true;
#endif
    }

    void beginContinuous(Tile *tile) {
        if (!autoRecord->isChecked() || !tile->channel.ready() || tile->channel.recording() ||
            tile->channel.source().mode == Source::Local)
            return;
        const int seconds = segment->currentData().toInt() * 60;
        if (tile->channel.record(directory("video"), false, seconds))
            emit page->activity(QString("通道 %1 开始自动录像，每 %2 分钟分段")
                                    .arg(tile->channel.source().channel)
                                    .arg(seconds / 60),
                                tile->index() + 1);
        update();
    }

    void applyVolume() {
        const int level = tabs->currentIndex() == 0 && page->isVisible() ? sound->level() : 0;
        for (auto *tile : tiles)
            tile->channel.setSound(level);
    }

    bool canRecord(const Channel &channel) const {
        return channel.source().mode != Source::Local && !channel.continuous() &&
               (channel.recording() || (channel.ready() && manualRecordingAllowed()));
    }
    QString recordTip(const Channel &channel) const {
        return ui::text(channel.continuous()  ? "自动录像中，请在视频设置中关闭"
                        : channel.automatic() ? "结束短录"
                        : channel.recording() ? "结束录像"
                        : !manualRecordingAllowed() ? "请先关闭告警短录和自动录像，再开始手动录像"
                        : ui::english()       ? "Record"
                                              : "录像");
    }
    static bool canChangeAudio(const Channel &channel) {
        return channel.ready() && channel.source().mode != Source::Demo && !channel.recording();
    }
    bool canChangeAudio() const { return canChangeAudio(current()); }
    QString audioKey(const Source &source) const {
        const auto identity =
            QUrl(source.location).toEncoded(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
        return "video/audioSources/" +
               QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex());
    }
    void changeAudio(bool enabled) {
        if (!canChangeAudio())
            return;
        finishPatrol();
        Source source = current().source();
        source.audio = enabled;
        if (launch(source, tiles[selected()]->autoRetry, true) && source.mode != Source::Local)
            QSettings().setValue(audioKey(source), enabled);
        update();
    }

    void advance() {
        for (int step = 1; step < tiles.size(); ++step) {
            const int next = (selected() + step) % tiles.size();
            if (!tiles[next]->channel.ready())
                continue;
            emit page->pollSwitching();
            if (!patrolTimer.isActive() || !tiles[next]->channel.ready())
                return;
            QScopedValueRollback<bool> guard(advancing, true);
            selector->setCurrentIndex(next);
            return;
        }
        finishPatrol();
    }
    void finishPatrol() {
        if (!patrolTimer.isActive())
            return;
        patrolTimer.stop();
        patrol->setChecked(false);
        zoom = beforeZoom;
        if (!zoom && count() > 1 && !inGroup())
            first = qMin((selected() / count()) * count(), int(tiles.size()) - count());
        arrange();
    }

    void stopHardwareProbe() {
        if (!hardwareProbe)
            return;
        auto *process = hardwareProbe.data();
        hardwareProbe.clear();
        // QObject children are normally destroyed after Impl and the decoder
        // combo. A late QProcess::finished must not touch either of them.
        QObject::disconnect(process, nullptr, page, nullptr);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(500);
        }
        process->deleteLater();
    }

    void probeHardware() {
        const auto program = media::tool("ffmpeg", preferred);
        if (program.isEmpty() || probed == program)
            return;
        stopHardwareProbe();
        probed = program;
        auto *process = new QProcess(page);
        hardwareProbe = process;
        process->setObjectName("videoHardwareProbe");
        process->setProcessEnvironment(media::toolEnvironment());
        process->setStandardErrorFile(QProcess::nullDevice());
        QObject::connect(process, &QProcess::finished, page, [this, process, program](int code) {
            process->deleteLater();
            if (process != hardwareProbe || probed != program)
                return;
            hardwareProbe.clear();
            if (code || process->exitStatus() != QProcess::NormalExit) {
                probed.clear();
                return;
            }
            const auto names = QString::fromLatin1(process->readAllStandardOutput())
                                   .split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
            auto *model = qobject_cast<QStandardItemModel *>(hardware->model());
            if (!model)
                return;
            for (int i = 2; i < hardware->count(); ++i) {
                const bool present = names.contains(hardware->itemData(i).toString());
                model->item(i)->setEnabled(present);
                if (!present && i == hardware->currentIndex()) {
                    hardware->setCurrentIndex(0);
                    note->setText("所选 FFmpeg 不含原先的硬件接口，已切换到软件解码");
                }
            }
        });
        QObject::connect(process, &QProcess::errorOccurred, page, [this, process](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart && hardwareProbe == process) {
                probed.clear();
                hardwareProbe.clear();
                process->deleteLater();
            }
        });
        QTimer::singleShot(3500, process, [process] {
            if (process->state() != QProcess::NotRunning)
                process->kill();
        });
        process->start(program, {"-hide_banner", "-hwaccels"});
    }

    void showSettings() {
        finishPatrol();
        probeHardware();
        settings->show();
        settings->raise();
        settings->activateWindow();
        location->setFocus();
    }
    bool fail(const QString &message) {
        note->setText(message);
        emit page->activity(message);
        return false;
    }
    void selectedChanged() {
        awaitingIdle = !tiles[selected()]->idle();
        emit page->selectedSourceChanged(selected() + 1, page->selectedHost());
    }
    void applySourceOptions(Source &source, bool explicitAudio) {
        source.hardware = media::selectedDecoder();
        source.imageFlag = imageFlag->currentIndex();
        source.directPreview = QSettings().value("video/directPreview", false).toBool();
        source.networkTimeoutMs = checkTime->currentData().toInt();
        if (!explicitAudio && source.mode == Source::Local)
            source.audio = audioDefault->isChecked();
        if (!explicitAudio &&
            (source.mode == Source::Tcp || source.mode == Source::Udp || source.mode == Source::Http))
            source.audio = QSettings().value(audioKey(source), audioDefault->isChecked()).toBool();
    }
    bool launch(Source source, bool autoRetry, bool explicitAudio = false) {
        finishPatrol();
        if (source.mode == Source::Local) {
            if (!localMovie(source.location))
                return fail("请选择本地视频文件");
            autoRetry = false;
        }
        applySourceOptions(source, explicitAudio);
        if (stoppingAll || source.channel != selected() + 1 || !source.valid())
            return fail("视频地址无效，请核对当前通道、协议及完整地址");
        const auto program = media::tool("ffmpeg", preferred);
        if (program.isEmpty())
            return fail("未找到 FFmpeg，请先选择可执行文件");
        auto *tile = tiles[selected()];
        if (tile->starting || tile->stopping)
            return false;
        if (tile->channel.recording())
            return fail("通道正在录像，请先结束录像再切换视频源");
        QScopedValueRollback<bool> guard(tile->starting, true);
        tile->stop();
        const auto generation = tile->generation;
        selectedChanged();
        tile->channel.waitForStop(0);
        // Direct slots can synchronously stop or retarget the channel during invalidation.
        if (tile->generation != generation || tile != tiles[selected()])
            return false;
        tile->input = source.mode;
        tile->autoRetry = autoRetry;
        mode->setCurrentIndex(int(source.mode));
        retry->setChecked(autoRetry);
        if (autoRetry && source.mode != Source::Demo)
            tile->retrySource = source;
        const bool launched = tile->channel.start(source, program);
        if (launched) {
            location->clear();
            if (settings->isVisible())
                settings->accept();
        } else {
            tile->retrySource = {};
        }
        update();
        return launched;
    }

    bool inGroup() const { return selected() >= first && selected() < first + count(); }

    int fallbackLayout(int omit = 0) const {
        if (omit != 4 && split->findData(4) >= 0)
            return 4;
        for (int i = 0; i < split->count(); ++i) {
            const int value = split->itemData(i).toInt();
            if (value > 1 && value != omit)
                return value;
        }
        return 1;
    }

    void enableLayout(int n, bool enabled) {
        const auto &valid = VideoPage::layoutsAvailable;
        if (std::find(std::begin(valid), std::end(valid), n) == std::end(valid))
            return;
        const int row = split->findData(n);
        if (enabled == (row >= 0) || (!enabled && split->count() == 1))
            return;
        QSettings().setValue("desktop/layout" + QString::number(n), enabled);
        if (!enabled && previousSplit == n)
            previousSplit = fallbackLayout(n);
        if (!enabled && count() == n)
            showGroup(fallbackLayout(n), 0);
        if (enabled && previousSplit == 1 && n != 1)
            previousSplit = n;
        QScopedValueRollback<bool> guard(changingGroup, true);
        if (enabled) {
            int pos = 0;
            while (pos < split->count() && split->itemData(pos).toInt() < n)
                ++pos;
            split->insertItem(pos, ui::text("%1 画面").arg(n), n);
        } else
            split->removeItem(row);
        for (auto *button : layouts)
            if (button->id() == n)
                button->setVisible(enabled);
    }

    void showGroup(int n, int base) {
        if (split->findData(n) < 0)
            return;
        finishPatrol();
        // Keep the basic settings split selector in sync without re-entering this slot.
        QScopedValueRollback<bool> guard(changingGroup, true);
        split->setCurrentIndex(split->findData(n));
        zoom = false;
        first = qBound(0, base, VideoPage::ChannelCount - n);
        if (n != 1)
            previousSplit = n;

        if (n != 1 && !inGroup())
            selector->setCurrentIndex(first);
        else
            arrange();
    }

    void arrange() {
        while (auto *item = grid->takeAt(0))
            delete item;
        const int n = zoom ? 1 : count();
        for (int i = 0; i < VideoPage::ChannelCount; ++i) {
            if (n == 1 ? i != selected() : i < first || i >= first + n) {
                stopAcquisition(tiles[i]);
                tiles[i]->hide();
            }
            tiles[i]->setSelected(i == selected());
        }
        if (!patrolTimer.isActive()) {
            // Layout only. Launching any sources remains the responsibility of explicit access policies.
            QSettings saved;
            saved.setValue("video/layout", count());
            saved.setValue("video/first", first + 1);
            saved.setValue("video/channel", selected() + 1);
            saved.setValue("video/zoom", zoom);
            saved.setValue("video/previousSplit", previousSplit);
        }
        const int side = gridSide(n);
        for (int row = 0; row < 8; ++row) {
            grid->setRowStretch(row, row < side ? 1 : 0);
            grid->setColumnStretch(row, row < side ? 1 : 0);
        }
        int idx = first;
        for (const auto &cell : cells(n)) {
            auto *tile = tiles[n == 1 ? selected() : idx++];
            grid->addWidget(tile, cell.row, cell.col, cell.span, cell.span);
            tile->show();
        }
        for (int i = 0; i < layouts.size(); ++i)
            layouts[i]->setChecked(layouts[i]->id() == n);
        update();
    }

    void update() {
        const bool paused = tiles[selected()]->paused() || tiles[selected()]->queued.isActive();
        const bool busy =
            paused || current().active() || current().recording() || tiles[selected()]->reconnect.isActive();
        start->setEnabled(!busy);
        authorized->setEnabled(!busy &&
                               (mode->currentIndex() == Source::Tcp || mode->currentIndex() == Source::Udp));
        mode->setEnabled(!busy);
        retry->setEnabled(!paused && mode->currentIndex() != Source::Demo &&
                          mode->currentIndex() != Source::Local);
        location->setEnabled(!busy && mode->currentIndex() != Source::Demo);
        stop->setEnabled(busy);
        stopGlyph->setEnabled(busy);
        photo->setEnabled(current().ready());
        rec->setEnabled(canRecord(current()));
        rec->setChecked(current().recording());
        rec->setToolTip(recordTip(current()));
        sound->setChannel(canChangeAudio(), current().source().audio && busy, current().recording());
        sound->setInfo(!current().ready()                        ? "请先接入视频"
                       : current().source().mode == Source::Demo ? "合成源没有音轨"
                       : !current().audioAvailable()             ? "音频输出不可用"
                       : current().recording()                   ? "请结束录像后再切换音轨"
                       : !current().source().audio               ? "本路未接收音频"
                       : current().audioBytes()                  ? "已接收本路音频"
                                                                 : "尚未收到音频");
        int playing = 0, recording = 0, ready = 0;
        for (auto *tile : tiles) {
            if (tile->channel.active())
                ++playing;
            if (tile->channel.ready())
                ++ready;
            if (tile->channel.recording()) {
                ++recording;
                tile->update();
            }
        }
        autoRecord->setEnabled(autoRecord->isChecked() || recording == 0);
        segment->setEnabled(!autoRecord->isChecked());
        alarmMovie->setEnabled(!autoRecord->isChecked());
        seconds->setEnabled(alarmMovie->isChecked() && !autoRecord->isChecked());
        allPhotos->setEnabled(ready > 0);
        if (ready < 2)
            finishPatrol();
        patrol->setEnabled(ready >= 2);
        patrol->setToolTip(
            ready < 2 ? ui::text("至少接入两路视频后可轮巡")
            : patrolTimer.isActive()
                ? ui::text("停止轮巡")
                : ui::text("轮巡已接入通道，每 %1 秒切换当前通道和关联设备").arg(patrolSeconds->value()));
        summary->setText(ui::text("预览 %1  ·  录像 %2").arg(playing).arg(recording));
#ifdef Q_OS_WIN
        if (flow && flow->isVisible())
            syncFlow();
#endif
    }

    void doAlarm() {
        alarmIndicator->setStyleSheet(alarmColour ? "QPushButton{color:tomato;}"
                                                  : "QPushButton{color:palette(text);}");
        alarmColour = !alarmColour;
    }

    VideoPage *page;
    media::Review *review;
    QList<Tile *> tiles;
    QGridLayout *grid;
    QTabWidget *tabs;
    QDialog *settings;
    QComboBox *split, *selector, *mode;
    QLineEdit *location;
    QPushButton *alarmIndicator;
    QTimer *alarmBlink;
    bool alarmColour = true;
    QPushButton *start, *authorized, *stop, *allPhotos;
    GlyphButton *photo, *rec, *full, *stopGlyph, *patrol;
    media::SoundButton *sound;
    QCheckBox *autoRecord, *audioDefault;
    QComboBox *segment, *hardware, *imageFlag, *checkTime, *transport;
    QString probed;
    QPointer<QProcess> hardwareProbe;
    QSpinBox *patrolSeconds;
    QTimer patrolTimer, inspector;
    QComboBox *openGap;
    bool advancing = false, beforeZoom = false;
    QList<GlyphButton *> layouts;
    QCheckBox *alarmPhoto, *alarmMovie, *retry;
    QSpinBox *seconds;
    QLabel *note, *summary;
    QString folder, preferred;
    int first = 0, previousSplit = 4;
    bool zoom = false, awaitingIdle = false, stoppingAll = false, changingGroup = false;
    std::function<bool()> allowDrag;
};

VideoPage::VideoPage(QWidget *parent) : QWidget(parent), d(std::make_unique<Impl>(this)) {
}
VideoPage::~VideoPage() {
    QSignalBlocker block(this);
    d->stopHardwareProbe();
    stopAll();
}

void VideoPage::closeEvent(QCloseEvent *event) {
    stopAll();
    QWidget::closeEvent(event);
}

void VideoPage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    d->applyVolume();
}

void VideoPage::hideEvent(QHideEvent *event) {
    d->finishPatrol();
    d->sound->dismiss();
    for (auto *tile : d->tiles)
        tile->channel.setSound(0);
    for (auto *tile : d->tiles) {
        d->stopAcquisition(tile);
        tile->clearResults();
    }
    if (d->settings->isVisible())
        d->settings->reject();
    QWidget::hideEvent(event);
}

QImage VideoPage::previewFrame(int channel) const {
    if (channel == 0)
        return d->review->previewFrame();
    if (channel < 1 || channel > d->tiles.size())
        return {};
    const auto *tile = d->tiles.at(channel - 1);
    return tile->channel.ready() ? tile->previewFrame() : QImage();
}

void VideoPage::setPlayback(bool on) {
    d->tabs->setCurrentIndex(on ? 1 : 0);
}

void VideoPage::setFullScreenMode(bool on) {
    d->full->setChecked(on);
    d->full->setToolTip(ui::text(on ? "退出全屏 (Esc)" : "全屏监控"));
}

void VideoPage::setLayoutEnabled(int count, bool enabled) {
    d->enableLayout(count, enabled);
}

bool VideoPage::replaceable() const {
    auto *tile = d->tiles[d->selected()];
    return !tile->channel.recording() && !tile->starting && !tile->stopping && !tile->paused();
}

quint64 VideoPage::selectedGeneration() const {
    return d->tiles[d->selected()]->generation;
}

void VideoPage::selectChannel(int channel) {
    if (channel >= 1 && channel <= d->tiles.size())
        d->selector->setCurrentIndex(channel - 1);
}

int VideoPage::selectedChannel() const {
    return d->selected() + 1;
}

bool VideoPage::channelIdle(int channel) const {
    return channel >= 1 && channel <= d->tiles.size() && d->tiles[channel - 1]->idle();
}

QString VideoPage::selectedHost() const {
    const auto &channel = d->current();
    if (!channel.ready())
        return {};
    const auto &source = channel.source();
    const auto host = QUrl(source.location, QUrl::StrictMode).host();
    return source.matchesIPv4(host) ? host : QString();
}

void VideoPage::setDetections(int channel, const QJsonObject &result) {
    if (channel < 1 || channel > d->tiles.size())
        return;
    auto *tile = d->tiles[channel - 1];
    if (result.isEmpty() || !tile->isVisible())
        tile->clearResults();
    else
        tile->showResults(result);
}

bool VideoPage::playStream(const QString &url, const QString &user, const QString &password, bool retry) {
    const auto scheme = QUrl(url.trimmed()).scheme();
    Source source{scheme == "http" || scheme == "https" ? Source::Http : d->defaultRtsp(), url.trimmed(),
                  selectedChannel()};
    if (!user.isEmpty() || !password.isEmpty())
        source = source.withCredentials(user, password);
    setPlayback(false);
    if (!d->launch(source, retry))
        return false;
    // A second view can be intentional. Notify only for the same stream, without displaying credentials.
    for (const auto *tile : d->tiles) {
        if (tile->index() + 1 != source.channel && tile->channel.active() &&
            QUrl(tile->channel.source().location).matches(QUrl(source.location), QUrl::RemoveUserInfo)) {
            emit tipRequested(ui::text("同一码流已在通道 %1 接入").arg(tile->index() + 1), true);
            break;
        }
    }
    return true;
}

bool VideoPage::toggleAcquisition(std::function<bool()> prepare) {
    auto *tile = d->tiles[d->selected()];
    if (tile->acquisition.isActive())
        d->stopAcquisition(tile);
    else if (tile->channel.ready() && tile->isVisible())
        d->startAcquisition(tile, prepare);
    else
        return false;
    return true;
}

void VideoPage::stopAcquisition() {
    d->stopAcquisition(d->tiles[d->selected()]);
}

void VideoPage::stopCurrent() {
    d->tiles[d->selected()]->stop();
    d->selectedChanged();
    d->location->clear();
    d->update();
}

void VideoPage::setDragGuard(std::function<bool()> allow) {
    d->allowDrag = std::move(allow);
}

void VideoPage::pauseEncoding(const QString &ip) {
    bool selected = false;
    for (auto *tile : std::as_const(d->tiles)) {
        if (tile->queued.isActive() && tile->queuedSource.matchesIPv4(ip)) {
            selected |= tile == d->tiles[d->selected()];
            tile->stop();
            continue;
        }
        if (tile->paused() || tile->stopping ||
            (!tile->channel.source().matchesIPv4(ip) && !tile->retrySource.matchesIPv4(ip)))
            continue;
        selected |= tile == d->tiles[d->selected()];
        // Cancel pending retries, but remember only a stream which has already received frames.
        tile->stop(tile->channel.ready() ? tile->channel.source() : Source{});
    }
    if (selected)
        d->selectedChanged();
    d->update();
}

void VideoPage::resumeEncoding(const QString &ip) {
    for (auto *tile : std::as_const(d->tiles))
        if (tile->pausedSource.matchesIPv4(ip))
            d->resumePreview(tile);
}

void VideoPage::clearEncoding(const QString &ip) {
    bool selected = false;
    for (auto *tile : std::as_const(d->tiles)) {
        if (!tile->pausedSource.matchesIPv4(ip))
            continue;
        selected |= tile == d->tiles[d->selected()];
        tile->clearPause();
    }
    if (selected)
        d->selectedChanged();
    d->update();
}

void VideoPage::stopHost(const QString &ip) {
    // Connection changes must also cancel retries after the active source has been cleared.
    bool changed = false;
    for (auto *tile : std::as_const(d->tiles)) {
        if (!tile->channel.source().matchesIPv4(ip) && !tile->retrySource.matchesIPv4(ip) &&
            !tile->pausedSource.matchesIPv4(ip) && !tile->queuedSource.matchesIPv4(ip))
            continue;
        changed |= tile == d->tiles[d->selected()];
        tile->stop();
    }
    if (changed) {
        d->location->clear();
        d->selectedChanged();
    }
    d->update();
}

void VideoPage::openSource(const QString &url) {
    d->tabs->setCurrentIndex(0);
    if (!channelIdle(selectedChannel())) {
        int free = 0;
        while (free < ChannelCount && !channelIdle(free + 1))
            ++free;
        if (free == ChannelCount) {
            d->note->setText("所有通道均在使用");
            return;
        }
        d->selector->setCurrentIndex(free);
    }
    const QString scheme = QUrl(url).scheme();
    d->mode->setCurrentIndex(scheme == "http" || scheme == "https" ? Source::Http : d->defaultRtsp());
    d->location->setText(url);
    d->note->setText("已填入视频源，点击预览开始连接");
    d->showSettings();
}

QImage VideoPage::alarmFrame(const QString &ip, int *channel) const {
    if (channel)
        *channel = 0;
    if (ip.isEmpty())
        return {};
    for (int i = 0; i < d->tiles.size(); ++i) {
        auto *tile = d->tiles.at(i);
        if (!tile->channel.ready() || !tile->channel.source().matchesIPv4(ip))
            continue;
        const auto frame = tile->previewFrame();
        if (frame.isNull())
            continue;
        if (channel)
            *channel = i + 1;
        return frame;
    }
    return {};
}

QString VideoPage::saveAlarmUpload(int channel, const QByteArray &jpeg) {
    return media::Channel::saveAlarmFrame(d->directory("alarmPhoto"), channel, jpeg);
}

void VideoPage::startAlarm() {
    d->alarmBlink->start();
    d->doAlarm();
}

void VideoPage::stopAlarm() {
    d->alarmBlink->stop();
    d->alarmIndicator->setStyleSheet("QPushButton:hover{color:palette(dark);}"
                                     "QPushButton:pressed{color:palette(highlight);}");
}

void VideoPage::alarm(const QString &ip, bool capturePreview) {
    const bool capture = capturePreview && d->alarmPhoto->isChecked();
    const int seconds = d->alarmMovie->isChecked() && !d->autoRecord->isChecked() ? d->seconds->value() : 0;
    if (!capture && !seconds)
        return;
    const QSettings settings;
    const int photoGap = settings.value("desktop/alarmPhotoGap", clientDefaults::photoGap).toInt();
    const int movieGap = settings.value("desktop/alarmMovieGap", 3).toInt();
    for (int i = 0; i < d->tiles.size(); ++i) {
        auto &channel = d->tiles.at(i)->channel;
        if (!channel.ready() || !channel.source().matchesIPv4(ip))
            continue;
        const auto action = channel.react(d->directory("alarmPhoto"), capture, seconds,
                                          d->directory("alarmVideo"), photoGap, movieGap);
        if (action.started) {
            const QString text = QString("通道 %1 已启动告警短录，%2 秒后结束").arg(i + 1).arg(seconds);
            d->note->setText(text);
            emit activity(text, i + 1);
        }
        if (!action.photo.isEmpty())
            emit activity(QString("通道 %1 已执行告警抓图").arg(i + 1), i + 1);
    }
    d->update();
}

void VideoPage::stopAll() {
    if (d->stoppingAll)
        return;
    QScopedValueRollback<bool> guard(d->stoppingAll, true);
    d->finishPatrol();
    for (auto *tile : d->tiles)
        tile->stop();
    d->selectedChanged();
    QElapsedTimer time;
    time.start();
    d->review->clearMedia();
    for (auto *tile : d->tiles)
        tile->channel.waitForStop(qMax(0, 1800 - int(time.elapsed())));
    d->location->clear();
    d->update();
    if (d->awaitingIdle && channelIdle(selectedChannel()))
        d->selectedChanged();
}
