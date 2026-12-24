#include "TofuPage.h"
#include "Stream.h"
#include "BandSchedule.h"

#include <QtWidgets>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtConcurrent/QtConcurrentRun>
#include <QtEndian>
#include <cmath>
#include <algorithm>

using namespace tofu;

namespace {
constexpr int All = -2;
QString categoryName(int label) {
    return label < 0 ? QStringLiteral("未提供类别") : QString("类别 %1").arg(label);
}

QJsonObject pelco(int opcode, int x = 0, int y = 0) {
    QByteArray bytes = QByteArray::fromHex("ff010000000000");
    bytes[3] = char(opcode);
    bytes[4] = char(x);
    bytes[5] = char(y);
    bytes[6] = char((1 + opcode + x + y) & 255);
    QJsonObject serial{{"Data", QString::fromLatin1(bytes.toHex().toUpper())}, {"Lens", 7}};
    return {{"ControlType", "SerialControl"}, {"SerialType", "PELCO_D"}, {"SerialData", serial}};
}

class Canvas : public QGraphicsView {
  public:
    QGraphicsScene sceneData;
    QSize sourceSize;
    QImage previewImage;
    QList<Target> targets;
    QList<QPolygonF> zones;
    QPolygonF drawing;
    bool drawMode = false;
    bool displayBoxes = true;
    bool tracks = true;
    int category = All;
    qreal factor = 1;
    Canvas() {
        setScene(&sceneData);
        setBackgroundBrush(QColor("#111e29"));
        setFrameShape(QFrame::NoFrame);
        setDragMode(ScrollHandDrag);
        setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        setTransformationAnchor(AnchorUnderMouse);
        setMinimumSize(180, 140);
    }
    void setImage(const QImage &image, const QSize &size) {
        previewImage = image;
        sceneData.clear();
        targets.clear();
        if (sourceSize != size) {
            drawing.clear();
            factor = 1;
        }
        sourceSize = size;
        if (image.isNull()) {
            sourceSize = {};
            sceneData.setSceneRect(QRectF(0, 0, 1, 1));
            viewport()->update();
            return;
        }
        const QRectF area(QPointF(), size);
        sceneData.setSceneRect(area);
        auto *item = sceneData.addPixmap(QPixmap::fromImage(image));
        item->setTransformationMode(Qt::SmoothTransformation);
        item->setTransform(
            QTransform::fromScale(area.width() / image.width(), area.height() / image.height()));
        fit();
    }
    void fit() {
        if (sourceSize.isEmpty())
            return;
        fitInView(sceneData.sceneRect(), Qt::KeepAspectRatio);
        if (factor != 1)
            scale(factor, factor);
    }
    void zoom(qreal multiplier) {
        if (sourceSize.isEmpty())
            return;
        const qreal next = std::clamp(factor * multiplier, 1.0, 64.0);
        scale(next / factor, next / factor);
        factor = next;
        if (factor == 1)
            fit();
    }
    void startDrawing(bool enable) {
        drawMode = enable;
        if (enable)
            drawing.clear();
        setDragMode(enable ? NoDrag : ScrollHandDrag);
        viewport()->setCursor(enable ? Qt::CrossCursor : Qt::OpenHandCursor);
        viewport()->update();
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (!drawMode)
            return QGraphicsView::mousePressEvent(e);
        if (e->button() == Qt::RightButton) {
            if (!drawing.isEmpty())
                drawing.removeLast();
        } else if (e->button() == Qt::LeftButton && drawing.size() < 8) {
            QPoint p = mapToScene(e->pos()).toPoint();
            if (QRect(QPoint(), sourceSize).contains(p))
                drawing << p;
        }
        viewport()->update();
    }
    void mouseDoubleClickEvent(QMouseEvent *) override {
        if (drawMode)
            startDrawing(false);
        else
            zoom(factor == 1 ? 2.0 : 1.0 / factor);
    }
    void wheelEvent(QWheelEvent *e) override {
        zoom(e->angleDelta().y() > 0 ? 1.25 : 0.8);
        e->accept();
    }
    void resizeEvent(QResizeEvent *e) override {
        QGraphicsView::resizeEvent(e);
        if (factor == 1)
            fit();
    }
    void drawForeground(QPainter *p, const QRectF &) override {
        if (sourceSize.isEmpty())
            return;
        p->save();
        auto tx = p->worldTransform();
        p->resetTransform();
        p->setRenderHint(QPainter::Antialiasing);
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
        for (const auto &poly : zones)
            zone(poly, QColor("#ff855e"));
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
                const auto text = categoryName(target.label) + (target.lost      ? " · 丢失"
                                                                : target.tracked ? " · 跟踪"
                                                                                 : "");
                const auto width = p->fontMetrics().horizontalAdvance(text) + 14;
                QRectF badge(rect.left(), qMax(0., rect.top() - 23.), width, 22);
                p->fillRect(badge, QColor(10, 28, 40, 225));
                p->drawText(badge, Qt::AlignCenter, text);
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
        p.drawText(45, 57, "合成演示   /   帧 " + f.id);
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
            if (jobGeneration == galleryGeneration && current() >= 0 &&
                (jobRow == current() || (onlineView && follow->isChecked()))) {
                // Under load the live ring may have advanced since decoding started.
                // Draw metadata for the decoded JPEG, never metadata from its successor.
                displayed = job;
                const auto &selected = frames.at(current());
                if (selected.id == job.id && selected.jpeg == job.jpeg)
                    displayed = selected;
                canvas->setImage(image, job.size);
                refreshDetails();
                if (image.isNull())
                    detail->setText("无法解码图像");
            }
            if (pending)
                render();
        });
        replace(examples(), "合成演示");
        q->installEventFilter(this);
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive) {
                release();
                haltBand("工作台失焦，调度已停止");
            }
        });
    }

    TofuPage *q;
    Canvas *canvas = new Canvas;
    QLineEdit *host = new QLineEdit;
    QSpinBox *port = new QSpinBox;
    QPushButton *link = new QPushButton("连接");
    QLabel *status = new QLabel("未连接");
    QLabel *detail = new QLabel;
    QLabel *counts = new QLabel;
    QLabel *folder = new QLabel;
    QTableWidget *table = new QTableWidget(0, 3);
    QComboBox *filter = new QComboBox;
    QCheckBox *reconnect = new QCheckBox("自动重连");
    QCheckBox *autosave = new QCheckBox("自动保存");
    QCheckBox *follow = new QCheckBox("跟随最新帧");
    QSpinBox *speed = new QSpinBox;
    QPlainTextEdit *report = new QPlainTextEdit;
    QComboBox *key = new QComboBox;
    QLineEdit *value = new QLineEdit;
    QJsonObject settings;
    QString targetFolder, hostName;
    QTcpSocket socket;
    QTabWidget *tabs = new QTabWidget;
    QTimeEdit *irStart = new QTimeEdit(QTime(13, 0)), *irEnd = new QTimeEdit(QTime(14, 0));
    QPushButton *startBand = new QPushButton("启用定时切换");
    QPushButton *stopBand = new QPushButton("仅停止调度");
    QPushButton *visibleBand = new QPushButton("停止并切至可见光");
    QLabel *bandNote = new QLabel;
    QString bandHost;
    int bandEpoch = 0;
    bool dual = false;
    BandSchedule schedule;
    QTimer bandTimer, ackTimer;
    QTimer clock, retry, hold;
    QElapsedTimer lastRx, lastPulse;
    Decoder parser;
    bool requested = false, moving = false;
    bool sawMessage = false, sawPicture = false;
    QList<Frame> frames;
    QMap<QString, QJsonObject> infos;
    QMap<QString, QString> autoPaths;
    QStringList infoOrder;
    QFutureWatcher<QImage> decode;
    Frame job, displayed;
    int generation = 0;
    // Invalidate pending image decodes when a live session ends. Local galleries stay available.
    int galleryGeneration = 0, jobGeneration = 0, jobRow = -1;
    bool pending = false, decoding = false, onlineView = false;
    int activePort = 8089;
    quint64 shots = 0;

    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::Hide || event->type() == QEvent::WindowDeactivate ||
            event->type() == QEvent::FocusOut)
            release();
        if (watched == q && (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::Hide))
            haltBand("48M 页面已隐藏或失焦，调度已停止");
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
        auto *root = new QVBoxLayout(q);
        auto *header = new QHBoxLayout;
        host->setPlaceholderText("设备 IPv4");
        host->setMaxLength(32);
        host->setMaximumWidth(210);
        port->setRange(1, 65535);
        port->setValue(8089);
        header->addWidget(label("数据通道"));
        header->addWidget(host, 2);
        header->addWidget(port);
        header->addWidget(link);
        header->addWidget(reconnect);
        header->addSpacing(8);
        header->addWidget(status, 1);
        status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        status->setTextFormat(Qt::PlainText);
        root->addLayout(header);
        connect(link, &QPushButton::clicked, this, [this] {
            emit q->manualDataSession();
            if (requested)
                shutdown();
            else
                begin(host->text().trimmed(), port->value());
        });
        auto *actions = new QHBoxLayout;
        actions->addWidget(button("打开图像目录", [this] { chooseFolder(); }));
        actions->addWidget(button("导入 8089", [this] { importFile(); }));
        actions->addWidget(button("合成演示", [this] {
            emit q->manualDataSession();
            shutdown();
            replace(examples(), "合成演示");
        }));
        actions->addStretch();
        actions->addWidget(autosave);
        actions->addWidget(button("保存本帧", [this] { saveCurrent(); }));
        actions->addWidget(button("全部 CSV", [this] { exportCsv(); }));
        root->addLayout(actions);
        connect(autosave, &QCheckBox::clicked, this, [this](bool on) {
            if (!on)
                return;
            targetFolder = QFileDialog::getExistingDirectory(q, "实时图像与同帧 TXT 保存位置");
            autosave->setChecked(!targetFolder.isEmpty());
            autosave->setToolTip(targetFolder);
        });

        auto *split = new QSplitter;
        split->setChildrenCollapsible(false);
        auto *left = new QWidget;
        auto *v = new QVBoxLayout(left);
        v->setContentsMargins(0, 0, 0, 0);
        v->addWidget(canvas, 1);
        auto *tools = new QHBoxLayout;
        tools->addWidget(button("上一帧", [this] { step(-1); }));
        tools->addWidget(button("下一帧", [this] { step(1); }));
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
        tools->addWidget(boxes);
        tools->addWidget(trail);
        tools->addStretch();
        tools->addWidget(button("−", [this] { canvas->zoom(0.66); }));
        tools->addWidget(button("适配", [this] { canvas->zoom(1. / canvas->factor); }));
        tools->addWidget(button("+", [this] { canvas->zoom(1.5); }));
        v->addLayout(tools);
        detail->setTextFormat(Qt::PlainText);
        detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        v->addWidget(detail);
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
        follow->setChecked(true);
        connect(follow, &QCheckBox::clicked, this, [this](bool enabled) {
            if (enabled)
                rebuild(true);
        });
        g->addWidget(follow);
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
        g->addWidget(table, 1);
        connect(table, &QTableWidget::currentCellChanged, this, [this] {
            if (onlineView)
                follow->setChecked(false);
            render();
        });
        connect(filter, &QComboBox::currentIndexChanged, this, [this] { rebuild(false); });
        tabs->addTab(gallery, "目标");
        tabs->addTab(controls(), "控制");
        tabs->addTab(parameters(), "参数");
        tabs->addTab(bandControls(), "波段");
        refreshBand();
        split->addWidget(tabs);
        split->setStretchFactor(0, 1);
        split->setSizes({740, 306});
        root->addWidget(split, 1);
    }

    bool bandReady() const {
        return requested && onlineView && dual && !bandHost.isEmpty() && hostName == bandHost &&
               socket.state() == QAbstractSocket::ConnectedState &&
               socket.peerAddress() == QHostAddress(bandHost) && socket.peerPort() == activePort;
    }
    void refreshBand() {
        const bool enabled = schedule.active();
        const bool idle = !enabled && !schedule.pending();
        startBand->setEnabled(idle && bandReady());
        stopBand->setEnabled(enabled);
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
    void resetBand() {
        ++bandEpoch;
        bandTimer.stop();
        ackTimer.stop();
        schedule.reset();
        bandHost.clear();
        refreshBand();
    }
    void bindBand(const QString &ip, bool ready) {
        resetBand();
        if (ready && requested && onlineView && hostName == QHostAddress(ip).toString() &&
            (socket.state() == QAbstractSocket::ConnectedState ||
             socket.state() == QAbstractSocket::ConnectingState)) {
            bandHost = hostName;
            bandNote->setText("已绑定 " + bandHost + "，自动切换未启用");
        }
        refreshBand();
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
            bandNote->setText("运行中 · 约一分钟后首次检查。切离工作台或退出 48M 页会停止。");
            refreshBand();
        } else if (schedule.requestVisible())
            requestBand(2);
    }
    QWidget *bandControls() {
        auto *pane = new QWidget;
        auto *layout = new QVBoxLayout(pane);
        auto *form = new QFormLayout;
        layout->addWidget(label("双机联动  ·  红外时段"));
        for (auto *field : {irStart, irEnd})
            field->setDisplayFormat("HH:mm:ss");
        form->addRow("开始", irStart);
        form->addRow("结束", irEnd);
        layout->addLayout(form);
        auto *explain = label(
            "按本机时区计算，包含两端，支持跨午夜。每 60 秒检查一次。时段内为红外组，时段外为可见光组。");
        for (auto *item : {explain, bandNote}) {
            item->setWordWrap(true);
            item->setTextFormat(Qt::PlainText);
            layout->addWidget(item);
        }
        layout->addWidget(startBand);
        layout->addWidget(stopBand);
        layout->addWidget(visibleBand);
        layout->addStretch();
        bandTimer.setTimerType(Qt::PreciseTimer);
        ackTimer.setSingleShot(true);
        connect(startBand, &QPushButton::clicked, this, [this] { confirmBand(true); });
        connect(stopBand, &QPushButton::clicked, this, [this] { haltBand("已停止调度，不改变当前波段"); });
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
        auto *grid = new QGridLayout(container);
        auto *arm = new QCheckBox("启用云台控制");
        auto *pad = new QWidget;
        pad->setEnabled(false);
        connect(arm, &QCheckBox::toggled, pad, &QWidget::setEnabled);
        connect(&socket, &QTcpSocket::stateChanged, this, [arm](QAbstractSocket::SocketState state) {
            if (state != QAbstractSocket::ConnectedState)
                arm->setChecked(false);
        });
        auto *buttons = new QGridLayout(pad);
        buttons->setContentsMargins(0, 0, 0, 0);
        speed->setRange(0, 63);
        speed->setValue(13);
        speed->setPrefix("速度 ");
        grid->addWidget(arm, 0, 0);
        grid->addWidget(speed, 0, 1);
        auto direction = [&](QString name, int row, int col, int code) {
            auto *b = new QPushButton(name);
            b->installEventFilter(this);
            connect(b, &QPushButton::pressed, this, [this, code] {
                release();
                const int v = speed->value();
                moving = send(3, pelco(code, code < 8 ? v : 0, code < 8 ? 0 : v));
                if (moving)
                    hold.start(2000);
            });
            connect(b, &QPushButton::released, this, [this] { release(); });
            buttons->addWidget(b, row, col);
        };
        direction("上", 0, 1, 8);
        direction("下", 2, 1, 16);
        direction("左", 1, 0, 4);
        direction("右", 1, 2, 2);
        buttons->addWidget(button("停止", [this] { release(true); }), 1, 1);
        auto *zoom = new QDoubleSpinBox;
        zoom->setRange(1.0, 100.0);
        zoom->setSuffix(" ×");
        buttons->addWidget(zoom, 3, 0, 1, 2);
        auto *applyZoom = button("变倍", [this, zoom] {
            const int n = qRound(zoom->value() * 100);
            confirm(3, pelco(0x5f, n >> 8, n & 255), "按主程序的倍率编码发送给地址 01，设备支持情况待核实。");
        });
        buttons->addWidget(applyZoom, 3, 2);
        grid->addWidget(pad, 1, 0, 1, 2);
        auto *help = label("按住方向键移动，松开停止。单次最多 2 秒。仅在现场可确认安全时使用。");
        help->setWordWrap(true);
        grid->addWidget(help, 2, 0, 1, 2);
        for (int i = 0; i < 2; ++i) {
            grid->addWidget(button(i ? "开启识别" : "关闭识别",
                                   [this, i] {
                                       confirm(3, {{"ControlType", "SetWorkMode"}, {"SetWorkMode", i}},
                                               QString("工作模式设为 %1").arg(i));
                                   }),
                            3, i);
            grid->addWidget(button(i ? "开启上传" : "停止上传",
                                   [this, i] {
                                       confirm(9, {{"ControlType", "ImageUpload"}, {"Upload", i}},
                                               i ? "请求设备开启图片上传" : "请求设备停止图片上传");
                                   }),
                            4, i);
        }
        grid->addWidget(button("绘制屏蔽区",
                               [this] {
                                   canvas->startDrawing(true);
                                   note("左键选取 3–8 点，右键撤销，双击结束。");
                               }),
                        5, 0);
        grid->addWidget(button("取消绘制",
                               [this] {
                                   canvas->drawing.clear();
                                   canvas->startDrawing(false);
                               }),
                        5, 1);
        grid->addWidget(button("写入区域",
                               [this] {
                                   if (canvas->drawing.size() < 3 || !onlineView) {
                                       note("请在当前连接的图像上绘制 3–8 个点");
                                       return;
                                   }
                                   QJsonArray vertices;
                                   for (const auto &pt : canvas->drawing)
                                       vertices.append(QJsonObject{{"X", int(pt.x())}, {"Y", int(pt.y())}});
                                   QJsonObject zone{{"AreaItem", 1}, {"AreaPoint", vertices}};
                                   confirm(15,
                                           {{"ControlType", "SetIgnoreArea"},
                                            {"AreaCount", 1},
                                            {"IgnoreArea", QJsonArray{zone}}},
                                           "替换设备上的屏蔽区");
                               }),
                        6, 0);
        grid->addWidget(button("清空区域",
                               [this] {
                                   confirm(15,
                                           {{"ControlType", "SetIgnoreArea"},
                                            {"IgnoreArea", QJsonObject{{"AreaItem", 0}}}},
                                           "清空设备的屏蔽区域");
                               }),
                        6, 1);
        grid->addWidget(button("读取屏蔽区", [this] { send(14); }), 7, 0, 1, 2);
        grid->setRowStretch(8, 1);
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(container);
        scroll->setFrameShape(QFrame::NoFrame);
        return scroll;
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
        key->addItems({"Tofu6ExpectedSize", "Tofu7PixSize", "Tofu7MinFocalLength", "Tofu6PixSize",
                       "Tofu6MinFocalLength", "PtBaudRate", "PTZSerialportServerAddr", "Tofu6IPAddr",
                       "Tofu6IPAddr_IR"});
        for (QString suffix : QStringList{"", "_IR"})
            for (QString side : QStringList{"Min", "Max"})
                for (QString axis : QStringList{"X", "Y"})
                    key->addItem(side + "ZoomOffset" + axis + suffix);
        key->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        key->setMinimumContentsLength(14);
        value->setPlaceholderText("填写单项新值");
        layout->addWidget(key);
        layout->addWidget(value);
        layout->addWidget(button("确认并写入此项", [this] {
            const auto field = key->currentText(), s = value->text().trimmed();
            QJsonValue v;
            if (field.contains("Addr")) {
                QHostAddress ip;
                if (!ip.setAddress(s) || ip.protocol() != QAbstractSocket::IPv4Protocol) {
                    note("请填写 IPv4 地址");
                    return;
                }
                v = ip.toString();
            } else {
                bool ok;
                const auto n = s.toDouble(&ok);
                if (!ok || !std::isfinite(n) || qAbs(n) > 10000000 || (!field.contains("Offset") && n <= 0)) {
                    note("请核对参数值");
                    return;
                }
                if ((field == "PtBaudRate" || field == "Tofu6ExpectedSize") && std::floor(n) != n) {
                    note("此参数必须是整数");
                    return;
                }
                v = field.contains("Offset") ? std::round(n * 10) / 10 : n;
            }
            confirm(13, {{"ControlType", "48MTofu7Setting"}, {field, v}},
                    field + " = " + v.toVariant().toString());
        }));
        return pane;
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
        socket.flush();
        return true;
    }
    void release(bool force = false) {
        if (!moving && !force)
            return;
        hold.stop();
        moving = false;
        if (socket.state() == QAbstractSocket::ConnectedState)
            send(3, pelco(0));
    }
    void confirm(int type, const QJsonObject &obj, const QString &text) {
        if (!requested || socket.state() != QAbstractSocket::ConnectedState) {
            note("请先连接数据通道");
            return;
        }
        auto session = generation;
        if (QMessageBox::question(q, "确认设备操作", hostName + "\n" + text,
                                  QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Yes ||
            session != generation)
            return;
        if (send(type, obj)) {
            note("已发送，等待设备回读确认");
            QTimer::singleShot(450, this, [this, type, session] {
                if (generation == session && requested && type != 9)
                    send(type == 15 ? 14 : type == 13 ? 12 : 5);
            });
        }
    }
    void initSocket() {
        socket.setReadBufferSize(1048576);
        hold.setSingleShot(true);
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
            lastRx.start();
            lastPulse.start();
            channel("TCP 已连接 · 等待协议数据");
            const auto ticket = generation;
            for (int i = 0; i < 3; ++i)
                QTimer::singleShot(100 + i * 100, this, [this, i, ticket] {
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
            if (lastRx.elapsed() >= 11000) {
                lost("设备超时");
                return;
            }
            if (socket.state() == QAbstractSocket::ConnectedState && lastPulse.elapsed() >= 6000) {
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
        link->setText(requested ? "断开" : "连接");
    }
    void shutdown(QString reason = "未连接") {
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
        port->setValue(p);
        requested = true;
        dial();
    }
    void dial() {
        refreshControls();
        replace({}, QString("实时接收 · %1:%2").arg(hostName).arg(activePort));
        onlineView = true;
        sawPicture = sawMessage = false;
        follow->setVisible(true);
        follow->setChecked(true);
        settings = {};
        report->clear();
        value->clear();
        parser = Decoder();
        parser.picture = [this](const QString &id, const QByteArray &jpeg) { receivePicture(id, jpeg); };
        parser.snapshot = [this](const QByteArray &jpeg) {
            receivePicture("snapshot_" + QString::number(shots + 1), jpeg);
        };
        parser.message = [this](const QString &id, const QJsonObject &obj) { receiveInfo(id, obj); };
        channel("连接中…");
        lastRx.start();
        clock.start(2000);
        socket.connectToHost(QHostAddress(hostName), quint16(activePort));
    }

    void receiveInfo(const QString &id, const QJsonObject &obj) {
        if (!sawMessage && !sawPicture)
            channel("已收业务帧 · 等待图像");
        sawMessage = true;
        emit q->deviceMessage(obj);
        const auto kind = obj.value("ControlType").toString();
        if (kind == "AIInfo") {
            emit q->detection(obj);
            if (id.isEmpty())
                return;
            if (!infos.contains(id))
                infoOrder << id;
            infos[id] = obj;
            while (infoOrder.size() > 32)
                infos.remove(infoOrder.takeFirst());
            for (int i = int(frames.size()) - 1; i >= 0; --i) {
                auto &frame = frames[i];
                if (frame.id != id)
                    continue;
                attach(frame, obj);
                if (frame.hasInfo && autoPaths.contains(id)) {
                    const auto path = autoPaths.take(id);
                    if (!writeFile(path, annotations(frame)))
                        note("迟到标注保存失败");
                }
                rebuild(false);
                break;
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
            if (kind == "48MTofu7Getting" && obj.contains("ControlDoubleTofu6")) {
                bool nowDual = obj.value("ControlDoubleTofu6").toInt() == 1;
                if (dual != nowDual) {
                    dual = nowDual;
                    ++bandEpoch;
                    if (!dual) {
                        haltBand("设备已退出双机模式");
                        if (schedule.pending())
                            resetBand();
                    } else
                        bandNote->setText("已收到双机状态，定时切换未启用");
                    refreshBand();
                }
            }
            for (auto it = obj.begin(); it != obj.end(); ++it) {
                if (it.key() != "ControlType" && settings.size() < 200)
                    settings.insert(it.key(), it.value());
            }
            report->setPlainText(QString::fromUtf8(QJsonDocument(settings).toJson(QJsonDocument::Indented)));
        }
    }

    void attach(Frame &frame, const QJsonObject &obj) {
        if (parseInfo(obj, frame.targets) && inside(frame.size, frame.targets))
            frame.hasInfo = true;
        else {
            frame.hasInfo = false;
            frame.targets.clear();
            frame.note = "标注无效";
        }
    }
    void receivePicture(const QString &id, const QByteArray &jpeg) {
        Frame f;
        f.name = id + ".jpg";
        f.id = id;
        f.jpeg = jpeg;
        f.size = imageSize(jpeg);
        if (infos.contains(id))
            attach(f, infos.value(id));
        bool saveFailed = false;
        if (autosave->isChecked() && !targetFolder.isEmpty()) {
            QString base = basePath(f, targetFolder);
            if (!writeFile(base + ".jpg", jpeg) || (f.hasInfo && !writeFile(base + ".txt", annotations(f)))) {
                autosave->setChecked(false);
                saveFailed = true;
                autosave->setToolTip("自动保存失败，请检查保存路径与磁盘空间");
            } else if (!f.hasInfo)
                autoPaths[id] = base + ".txt";
        }
        const auto before = current();
        const auto prior = before < 0 ? QString() : frames.at(before).id;
        frames << f;
        qint64 bytes = 0;
        for (const auto &frame : std::as_const(frames))
            bytes += frame.jpeg.size();
        while (frames.size() > 60 || bytes > 96 * 1024 * 1024) {
            auto dropped = frames.takeFirst();
            bytes -= dropped.jpeg.size();
            autoPaths.remove(dropped.id);
        }
        rebuild(follow->isChecked(), prior);
        ++shots;
        if (!sawPicture) {
            sawPicture = true;
            channel("已收到图像");
        }
        if (saveFailed)
            note(autosave->toolTip());
        else
            note(QString("已连接 · 收到 %1 帧").arg(shots));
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
        shots = 0;
        infos.clear();
        autoPaths.clear();
        infoOrder.clear();
        frames = collection;
        onlineView = false;
        follow->setVisible(false);
        displayed = {};
        canvas->zones.clear();
        canvas->drawing.clear();
        canvas->startDrawing(false);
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
    void rebuild(bool followLive, const QString &prior = {}) {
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
        filter->addItem("全部类别", All);
        for (auto it = numbers.begin(); it != numbers.end(); ++it)
            filter->addItem(categoryName(it.key()) + QString("  ·  %1 个框").arg(it.value()), it.key());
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
            if (followLive || (prior.isEmpty() ? i == old : f.id == prior))
                selected = row;
        }
        counts->setText(QString("%1 帧   ·   %2 个框   ·   显示 %3 帧")
                            .arg(frames.size())
                            .arg(count)
                            .arg(table->rowCount()));
        if (table->rowCount())
            table->setCurrentCell(qMax(0, selected), 0);
        render();
    }
    void render() {
        const int i = current();
        if (i < 0) {
            canvas->setImage({}, {});
            detail->setText("暂无符合条件的图像");
            pending = false;
            return;
        }
        if (!onlineView)
            canvas->setImage({}, {});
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
            QString("帧 %1    %2 × %3    %4    %5")
                .arg(f.id)
                .arg(f.size.width())
                .arg(f.size.height())
                .arg(f.hasInfo ? QString("目标框 %1").arg(f.targets.size()) : "无同帧标注", f.note);
        detail->setText(description);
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
        const auto dir = QFileDialog::getExistingDirectory(q, "保存本帧原图和同帧坐标");
        if (dir.isEmpty())
            return;
        const auto base = basePath(f, dir);
        const bool jpg =
            f.path.isEmpty() ? writeFile(base + ".jpg", f.jpeg) : QFile::copy(f.path, base + ".jpg");
        if (!jpg || (f.hasInfo && !writeFile(base + ".txt", annotations(f))))
            note("部分文件保存失败");
        else
            note("已保存 " + base + ".jpg");
    }
    void exportCsv() {
        if (frames.isEmpty())
            return;
        const auto path = QFileDialog::getSaveFileName(q, "导出全部目标", "targets.csv", "CSV (*.csv)");
        if (!path.isEmpty())
            note(writeFile(path, csv(frames), false) ? "已导出 " + path : "导出失败");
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

TofuPage::TofuPage(QWidget *parent) : QWidget(parent), d(std::make_unique<Impl>(this)) {
}
TofuPage::~TofuPage() {
    QSignalBlocker block(this);
    d->shutdown();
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
        d->port->setValue(port);
}
QString TofuPage::currentHost() const {
    return d->requested ? d->hostName : d->host->text().trimmed();
}
void TofuPage::connectDevice(const QString &ip, int port) {
    d->begin(ip, port);
}
void TofuPage::setBandSession(const QString &ip, bool ready) {
    d->bindBand(ip, ready);
}
void TofuPage::bandResult(const QString &ip, int band, bool ok) {
    d->finishBand(ip, band, ok);
}
void TofuPage::stopAll() {
    d->shutdown();
}
QImage TofuPage::previewFrame(QString *frameId) const {
    if (frameId) {
        frameId->clear();
        if (!d->canvas->previewImage.isNull()) {
            const QString source = d->onlineView                 ? "设备接收"
                                   : d->displayed.path.isEmpty() ? "合成演示"
                                                                 : "本地回放";
            *frameId = d->displayed.id + " · " + source;
        }
    }
    return d->canvas->previewImage;
}
bool TofuPage::hasPreview() const {
    return !d->canvas->sourceSize.isEmpty() && !d->canvas->sceneData.items().isEmpty();
}
bool TofuPage::send8089(int type, const QJsonObject &obj) {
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
    if (p.frames.size() != 5 || !p.frames[2].targets.isEmpty())
        return bad("demo");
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
        pelco(0x5f, 0, 200)["SerialData"].toObject()["Data"].toString() != "FF01005F00C828")
        return bad("serial framing");

    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0))
        return bad("loopback bind");
    QEventLoop eventLoop;
    QByteArray received;
    int notifications = 0;
    connect(&page, &TofuPage::detection, &eventLoop, [&](const QJsonObject &) { ++notifications; });
    connect(&server, &QTcpServer::newConnection, &eventLoop, [&] {
        auto *peer = server.nextPendingConnection();
        connect(peer, &QTcpSocket::readyRead, &eventLoop, [&, peer] { received += peer->readAll(); });
        peer->write(combined + request(12, {{"ControlType", "48MTofu7Getting"}, {"Tofu6ExpectedSize", 48}}));
        QTimer::singleShot(350, &eventLoop, [&] {
            p.moving = page.send8089(3, pelco(8, 0, 13));
            QEvent lostFocus(QEvent::WindowDeactivate);
            QCoreApplication::sendEvent(&page, &lostFocus);
        });
    });
    QTimer::singleShot(850, &eventLoop, &QEventLoop::quit);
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
    p.reconnect->setChecked(true);
    p.link->click();
    if (manual != 1 || !until([&] { return dataServer.hasPendingConnections(); }))
        return bad("manual 8089");
    auto *sender = dataServer.nextPendingConnection();
    sender->write(request(17));
    if (!until([&] { return p.parser.packets == 1; }) || status.size() != 3 ||
        !status.last().contains("协议帧") || page.hasPreview())
        return bad("heartbeat only");
    sender->write(request(5, {{"ControlType", " ImageSetting "}, {"MaxVisFL", 25}}));
    if (!until([&] { return p.settings.contains("MaxVisFL"); }) || !status.last().contains("业务帧"))
        return bad("normalized control type");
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
    p.reconnect->setChecked(false);
    if (p.requested || p.retry.isActive() || !p.host->isEnabled())
        return bad("cancel pending redial");
    page.connectDevice(ip, dataServer.serverPort());
    page.setHost(other);
    if (p.requested || page.currentHost() != other)
        return bad("change host");
    page.connectDevice(ip, dataServer.serverPort());
    page.setPort(server.serverPort());
    if (p.requested || p.port->value() != server.serverPort())
        return bad("change port");
    qInfo() << "PASS 8089 alarm integrity, progress signals, disconnect, retry and profile changes";
    qInfo() << "PASS 48M dual-band timing, matching sessions, acknowledgement and cancellation";
    qInfo() << "PASS 48M: JPEG assembly, annotations, CSV, input validation, local TCP and PTZ stop";
    return 0;
}
