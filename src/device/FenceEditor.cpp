#include "FenceEditor.h"
#include "desk/Language.h"
#include <QtWidgets>
#include <QtEndian>
#include <functional>

namespace CameraWire {
namespace {
QByteArray encodeZone(const QPolygon &points) {
    QByteArray bytes(228, 0);
    if (!points.isEmpty())
        qToLittleEndian<qint32>(1, bytes.data());
    for (int i = 0; i < points.size(); ++i) {
        char *slot = bytes.data() + 4 + 12 * i;
        qToLittleEndian<qint32>(i + 1, slot);
        qToLittleEndian<qint32>(points[i].x(), slot + 4);
        qToLittleEndian<qint32>(points[i].y(), slot + 8);
    }
    return bytes;
}

bool valid(const QPolygon &points, int limit = 6) {
    const int n = points.size();
    if (n < 3 || n > limit)
        return false;
    for (int i = 0; i < n; ++i) {
        const auto &p = points[i];
        const auto a = points[(i + 1) % n] - p, b = points[(i + n - 1) % n] - p;
        if (qint64(a.x()) * b.y() == qint64(a.y()) * b.x())
            return false;
        const QLineF edge(p, points[(i + 1) % n]);
        for (int j = i + 2; j < n; ++j) {
            if (i == 0 && j == n - 1)
                continue;
            if (edge.intersects(QLineF(points[j], points[(j + 1) % n])) == QLineF::BoundedIntersection)
                return false;
        }
    }
    return true;
}

QString describe(const QPolygon &points) {
    QStringList text;
    for (auto point : points)
        text << QString("(%1, %2)").arg(point.x()).arg(point.y());
    return text.isEmpty() ? QString("无围栏") : text.join("   ");
}

class Canvas final : public QWidget {
  public:
    explicit Canvas(const QImage &image, const QPolygon &zone) : frame(image), original(zone) {
        setMinimumSize(420, 200);
        setObjectName("fenceCanvas");
        setCursor(Qt::CrossCursor);
    }
    QImage frame;
    QPolygon original, draft;
    QSize source;
    std::function<void()> changed;
    int selectionSize = -1, maxPoints = 6;
    std::function<void()> complete;
    // Exclusion zones use the last eight original-image vertices. Keep displaced
    // points only for local undo and never include them in the wire payload.
    QList<QPoint> displaced;
    QPoint hover{-1, -1};
    QPoint anchor{-1, -1}, reference{-1, -1};
    QRect selection;

    QRect target() const {
        const QSize extent = frame.size().scaled(size(), Qt::KeepAspectRatio);
        return QRect((width() - extent.width()) / 2, (height() - extent.height()) / 2,
                     extent.width(), extent.height());
    }

    bool fits() const {
        if (source.isEmpty())
            return false;
        for (auto point : original)
            if (!QRect(QPoint(0, 0), source).contains(point))
                return false;
        return true;
    }

    QPoint mapPoint(QMouseEvent *event) const {
        const QRect area = target();
        const auto p = event->position().toPoint();
        if (!fits() || !area.contains(p))
            return QPoint(-1, -1);
        return QPoint(int(qint64(p.x() - area.x()) * source.width() / area.width()),
                      int(qint64(p.y() - area.y()) * source.height() / area.height()));
    }

    void mousePressEvent(QMouseEvent *event) override {
        anchor = QPoint(-1, -1);
        const auto point = mapPoint(event);
        if (event->button() != Qt::LeftButton || point.x() < 0)
            return;
        if (selectionSize == -2) {
            reference = point;
            setFocus();
            changed();
        } else if (selectionSize >= 0) {
            anchor = point;
            const QPoint pad(selectionSize / 2, selectionSize / 2);
            selection = QRect(point - pad, QSize(selectionSize, selectionSize));
            if (!QRect(QPoint(), source).contains(selection))
                selection = {};
            changed();
        } else if ((draft.size() < maxPoints || complete) && !draft.contains(point)) {
            hover = {-1, -1};
            if (draft.size() == maxPoints)
                displaced << draft.takeFirst();
            draft << point;
            changed();
        }
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override {
        if (!complete || event->button() != Qt::LeftButton || mapPoint(event).x() < 0)
            return QWidget::mouseDoubleClickEvent(event);
        const auto point = mapPoint(event);
        // A native double click starts with MouseButtonPress. Opening the
        // original drawing mode must not leave a first, unintended vertex.
        if (draft.isEmpty() || (draft.size() == 1 && draft.first() == point)) {
            draft.clear();
            changed();
            return;
        }
        mousePressEvent(event);
        // After any rollover require explicit Apply and review of all coordinates.
        if (displaced.isEmpty() && draft.last() == point && valid(draft, maxPoints))
            complete();
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (selectionSize != -2 || reference.x() < 0)
            return QWidget::keyPressEvent(event);
        QPoint delta;
        switch (event->key()) {
        case Qt::Key_Up: delta.setY(-1); break;
        case Qt::Key_Down: delta.setY(1); break;
        case Qt::Key_Left: delta.setX(-1); break;
        case Qt::Key_Right: delta.setX(1); break;
        default: return QWidget::keyPressEvent(event);
        }
        if (QRect(QPoint(), source).contains(reference + delta)) {
            reference += delta;
            changed();
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override {
        if (complete) {
            hover = mapPoint(event);
            update();
        }
        if (selectionSize == 0 && (event->buttons() & Qt::LeftButton))
            resizeBox(mapPoint(event));
    }
    void leaveEvent(QEvent *event) override {
        hover = {-1, -1};
        update();
        QWidget::leaveEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (selectionSize == 0 && event->button() == Qt::LeftButton)
            resizeBox(mapPoint(event));
    }
    void resizeBox(QPoint end) {
        selection = end.x() < 0 || anchor.x() < 0 ? QRect() : QRect(anchor, end).normalized();
        changed();
    }

    void paintEvent(QPaintEvent *) override {
        const QRect area = target();
        QPainter paint(this);
        paint.fillRect(rect(), QColor("#1e2229"));
        paint.setRenderHint(QPainter::SmoothPixmapTransform);
        paint.drawImage(area, frame);
        if (!fits())
            return;
        paint.setRenderHint(QPainter::Antialiasing);
        auto outline = [&](const QPolygon &zone, QColor color) {
            QPolygonF scaled;
            for (auto point : zone)
                scaled << QPointF(area.x() + double(point.x()) * area.width() / source.width(),
                                  area.y() + double(point.y()) * area.height() / source.height());
            paint.setPen(QPen(color, 2));
            paint.setBrush(Qt::NoBrush);
            if (scaled.size() >= 3)
                paint.drawPolygon(scaled);
            else if (scaled.size() == 2)
                paint.drawPolyline(scaled);
            paint.setBrush(color);
            for (auto point : scaled)
                paint.drawEllipse(point, 4, 4);
        };
        if (selectionSize == -2 && reference.x() >= 0) {
            const QPointF center(area.x() + (reference.x() + .5) * area.width() / source.width(),
                                 area.y() + (reference.y() + .5) * area.height() / source.height());
            paint.setPen(QPen(QColor("#28e2e2"), 2));
            paint.drawEllipse(center, 6, 6);
            paint.drawLine(center - QPointF(14, 0), center + QPointF(14, 0));
            paint.drawLine(center - QPointF(0, 14), center + QPointF(0, 14));
        }
        outline(original, QColor("#ffc457"));
        if (complete) {
            auto preview = draft;
            if (!draft.isEmpty() && hover.x() >= 0 && !draft.contains(hover))
                preview << hover;
            outline(preview, Qt::red);
        } else
            outline(draft, QColor("#28e2e2"));
        if (!selection.isEmpty())
            outline(QPolygon(selection), QColor("#28e2e2"));
    }
};
} // namespace

bool pickReference(QWidget *parent, const QImage &snapshot, QPoint &reference) {
    QDialog dialog(parent);
    dialog.setObjectName("cameraReference");
    dialog.setWindowTitle("基准点校正");
    dialog.resize(640, 480);
    auto *body = new QVBoxLayout(&dialog);
    auto *tip = new QLabel("核对当前视频的原图宽高，再在未裁切画面上单击。方向键每次微调一个原图像素。");
    tip->setWordWrap(true);
    body->addWidget(tip);
    auto *row = new QHBoxLayout;
    body->addLayout(row);
    auto dimension = [&](const QString &title, const QString &key) {
        auto *s = new QSpinBox;
        s->setObjectName(key);
        s->setRange(0, 65535);
        s->setSpecialValueText("请填写");
        row->addWidget(new QLabel(title));
        row->addWidget(s);
        return s;
    };
    auto *w = dimension("原图宽", "referenceWidth");
    auto *h = dimension("高", "referenceHeight");
    row->addStretch();
    auto *canvas = new Canvas(snapshot, {});
    canvas->setObjectName("referenceCanvas");
    canvas->selectionSize = -2;
    canvas->setFocusPolicy(Qt::StrongFocus);
    body->addWidget(canvas, 1);
    auto *result = new QLabel;
    body->addWidget(result);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    canvas->changed = [=] {
        const auto point = canvas->reference;
        const bool valid = point.x() >= 0 && !point.isNull();
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
        result->setText(valid ? QString("原图坐标  (%1, %2)").arg(point.x()).arg(point.y())
                              : QString("请选择基准点。(0, 0) 为复位指令，须单独操作。"));
        canvas->update();
    };
    for (auto *n : {w, h})
        QObject::connect(n, &QSpinBox::valueChanged, &dialog, [=] {
            canvas->source = QSize(w->value(), h->value());
            canvas->reference = {-1, -1};
            canvas->changed();
        });
    canvas->changed();
    if (dialog.exec() != QDialog::Accepted || canvas->reference.isNull() ||
        !QRect(QPoint(), canvas->source).contains(canvas->reference))
        return false;
    reference = canvas->reference;
    return true;
}

bool pickBox(QWidget *parent, const QImage &snapshot, QList<int> &values) {
    QDialog dialog(parent);
    dialog.setObjectName("monitorSelection");
    dialog.setWindowTitle("核对跟踪区域");
    dialog.resize(640, 480);
    auto *layout = new QVBoxLayout(&dialog);
    const int side = values.at(3);
    layout->addWidget(new QLabel(side ? QString("核对原图宽高后，点选 %1 × %1 像素区域的中心。").arg(side)
                                      : QString("核对原图宽高后，拖动鼠标框选区域。")));
    auto *line = new QHBoxLayout;
    layout->addLayout(line);
    auto input = [&](const QString &title, const QString &key) {
        auto *s = new QSpinBox;
        s->setObjectName(key);
        s->setRange(0, 65535);
        s->setSpecialValueText("请填写");
        line->addWidget(new QLabel(title));
        line->addWidget(s);
        return s;
    };
    auto *w = input("原图宽", "boxWidth");
    auto *h = input("高", "boxHeight");
    line->addStretch();
    auto *canvas = new Canvas(snapshot, {});
    canvas->setObjectName("boxCanvas");
    canvas->selectionSize = side;
    layout->addWidget(canvas, 1);
    auto *status = new QLabel;
    layout->addWidget(status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    canvas->changed = [=] {
        const auto box = canvas->selection;
        const bool valid = box.width() > 1 && box.height() > 1;
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
        status->setText(!valid ? QString("仅适用于未裁切的同机视频，请在画面范围内选择。")
                     : QString("中心 (%1, %2)     范围 %3 × %4").arg(box.center().x()).arg(box.center().y())
                           .arg(box.width()).arg(box.height()));
        canvas->update();
    };
    for (auto *spin : {w, h})
        QObject::connect(spin, &QSpinBox::valueChanged, &dialog, [=] {
            canvas->source = QSize(w->value(), h->value());
            canvas->selection = {};
            canvas->changed();
        });
    canvas->changed();
    if (dialog.exec() != QDialog::Accepted || canvas->selection.isEmpty())
        return false;
    const auto box = canvas->selection;
    values = {values.first(), box.center().x(), box.center().y(), box.width(), box.height()};
    return true;
}

bool singleFence(const QByteArray &reply, QPolygon &points) {
    points.clear();
    if (reply.size() != 229 || reply.at(0) != 0)
        return false;
    const char *data = reply.constData() + 1;
    for (int i = 0; i < 6; ++i) {
        const auto *slot = data + 4 + 12 * i;
        if (!qFromLittleEndian<qint32>(slot))
            break;
        const auto x = qFromLittleEndian<qint32>(slot + 4), y = qFromLittleEndian<qint32>(slot + 8);
        if (x < 0 || y < 0 || x > 65535 || y > 65535)
            return false;
        points << QPoint(x, y);
    }
    // Exact round trip also rejects unknown flags, skipped slots and populated trailing zones.
    return (points.isEmpty() || valid(points)) && reply.mid(1) == encodeZone(points);
}

QByteArray editFence(QWidget *parent, const QString &host, const QImage &snapshot, const QPolygon &existing,
                     QString &change, bool ignore) {
    QDialog dialog(parent);
    dialog.setWindowTitle((ignore ? ui::text("绘制屏蔽区 · ") : QString("绘制围栏 · ")) + host);
    dialog.setObjectName(ignore ? "ignoreEditor" : "fenceEditor");
    dialog.resize(700, 520);
    auto *layout = new QVBoxLayout(&dialog);
    auto *tip =
        new QLabel(ignore ? "输入视频原图宽高，顺序点选 3–8 个顶点。红线为本次草稿。双击末点或点击应用。"
                            "超过 8 点将移除最早点，须点应用后核对。"
                          : "请核对主码流原始尺寸，勿使用裁切或拼接画面。黄色为设备原围栏，青色为草稿。"
                            "请顺序点选 3–6 个顶点。协议已在模拟设备验证，尚未验证实机。");
    tip->setWordWrap(true);
    layout->addWidget(tip);
    auto *line = new QHBoxLayout;
    auto dimension = [&](const QString &label, const QString &key) {
        auto *n = new QSpinBox;
        n->setRange(0, 65535);
        n->setSpecialValueText("请填写");
        n->setObjectName(key);
        line->addWidget(new QLabel(label));
        line->addWidget(n);
        return n;
    };
    auto *w = dimension(ignore ? "原图宽" : "主码流宽", "fenceWidth");
    auto *h = dimension("高", "fenceHeight");
    line->addStretch();
    layout->addLayout(line);
    auto *canvas = new Canvas(snapshot, existing);
    if (ignore) {
        canvas->maxPoints = 8;
        canvas->setMouseTracking(true);
        canvas->complete = [&dialog] { dialog.accept(); };
    }
    layout->addWidget(canvas, 1);
    auto *status = new QLabel;
    status->setWordWrap(true);
    if (ignore) {
        status->setObjectName("ignoreDraft");
        // Reserve space before the first point so the image does not jump.
        status->setMinimumHeight(status->fontMetrics().lineSpacing() * 3);
    }
    layout->addWidget(status);
    auto *bar = new QHBoxLayout;
    layout->addLayout(bar);
    auto button = [&](const QString &name, const QString &key) {
        auto *keyButton = new QPushButton(name);
        keyButton->setObjectName(key);
        keyButton->setAutoDefault(false);
        bar->addWidget(keyButton);
        return keyButton;
    };
    auto *undo = button("撤销一点", "fenceUndo");
    auto *reset = button("重新绘制", "fenceReset");
    auto *clear = ignore ? nullptr : button("清除围栏…", "fenceClear");
    bar->addStretch();
    auto *save = button(ignore ? "应用屏蔽区…" : "应用围栏…", "fenceSave");
    auto *cancel = button("取消", "fenceCancel");
    canvas->changed = [=] {
        const bool ready = canvas->fits();
        const auto &points = canvas->draft;
        status->setText(
            ignore && !ready             ? QString("请填写当前视频的原图宽高。")
            : ignore && points.isEmpty() ? QString("请在图像上点选屏蔽区顶点。")
            : ignore && points.size() < 3
                ? ui::text("草稿  %1  还需 %2 个顶点。").arg(describe(points)).arg(3 - points.size())
            : !ready ? QString("请填写能够容纳原围栏的主码流宽高。")
            : points.isEmpty()
                ? "当前区域    " + describe(existing)
                : ui::text("草稿    %1%2")
                      .arg(describe(points),
                           valid(points, canvas->maxPoints) ? "" : ui::text("    不能交叉或连续三点共线")));
        if (!canvas->displaced.isEmpty())
            status->setText(ui::text("仅保留最近 8 点，已移除 %1 点。可撤销或点击应用核对。")
                                .arg(canvas->displaced.size()) +
                            "\n" + status->text());
        undo->setEnabled(!points.isEmpty());
        reset->setEnabled(!points.isEmpty());
        save->setEnabled(ready && points != existing && valid(points, canvas->maxPoints));
        if (clear)
            clear->setEnabled(ready && !existing.isEmpty());
        canvas->update();
    };
    for (auto *input : {w, h})
        QObject::connect(input, &QSpinBox::valueChanged, &dialog, [=] {
            canvas->source = QSize(w->value(), h->value());
            canvas->draft.clear();
            canvas->displaced.clear();
            canvas->hover = {-1, -1};
            canvas->changed();
        });
    QObject::connect(undo, &QPushButton::clicked, &dialog, [=] {
        if (!canvas->draft.isEmpty())
            canvas->draft.removeLast();
        if (!canvas->displaced.isEmpty())
            canvas->draft.prepend(canvas->displaced.takeLast());
        canvas->hover = {-1, -1};
        canvas->changed();
    });
    QObject::connect(reset, &QPushButton::clicked, &dialog, [=] {
        canvas->draft.clear();
        canvas->displaced.clear();
        canvas->hover = {-1, -1};
        canvas->changed();
    });
    QObject::connect(save, &QPushButton::clicked, &dialog, &QDialog::accept);
    if (clear)
        QObject::connect(clear, &QPushButton::clicked, &dialog, [&] { dialog.done(2); });
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    canvas->changed();
    const int result = dialog.exec();
    if (!canvas->fits() || (result != 2 && result != QDialog::Accepted))
        return {};
    if (ignore) {
        const auto &points = canvas->draft;
        if (result != QDialog::Accepted || !valid(points, 8))
            return {};
        change = ui::text("原图  %1 × %2\n屏蔽区  %3").arg(w->value()).arg(h->value()).arg(describe(points));
        if (!canvas->displaced.isEmpty())
            change.prepend(ui::text("仅发送最近 8 点，已移除最早的 %1 点。").arg(canvas->displaced.size()) +
                           "\n");
        QByteArray payload = QByteArray::fromHex("0A00");
        payload.append(char(points.size()));
        for (auto point : points) {
            payload.append(char(point.x() >> 8));
            payload.append(char(point.x()));
            payload.append(char(point.y() >> 8));
            payload.append(char(point.y()));
        }
        return payload;
    }
    const QPolygon next = result == 2 ? QPolygon{} : canvas->draft;
    if (next == existing || (result != 2 && !valid(next)))
        return {};
    change = QString("主码流  %1 × %2\n原围栏  %3\n%4")
                 .arg(w->value()).arg(h->value()).arg(describe(existing),
                      next.isEmpty() ? "清除设备当前围栏" : "新围栏  " + describe(next));
    return encodeZone(next);
}
} // namespace CameraWire
