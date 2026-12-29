#include "ImageMap.h"
#include "Access.h"
#include "MapPreview.h"
#include "ConsoleStyle.h"
#include "Language.h"
#include "Operators.h"
#include <QtWidgets>
#include <algorithm>

namespace {
constexpr int maxBytes = 32 * 1024 * 1024;
struct Pin {
    QPoint pixel;
    double diameter = 0, heading = 0, angle = 0;
};

QImage decode(const QByteArray &bytes) {
    if (bytes.isEmpty() || bytes.size() > maxBytes)
        return {};
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto format = reader.format();
    if (format != "jpeg" && format != "png" && format != "bmp")
        return {};
    const auto size = reader.size();
    if (size.isEmpty() || qint64(size.width()) * size.height() > 32000000)
        return {};
    reader.setAutoTransform(true);
    return reader.read();
}

bool confirm(QWidget *parent, const QString &text) {
    QMessageBox box(QMessageBox::Question, ui::text("图片地图"), text, QMessageBox::Yes | QMessageBox::Cancel,
                    parent);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::Cancel);
    box.button(QMessageBox::Yes)->setText(ui::text("确认"));
    box.button(QMessageBox::Cancel)->setText(ui::text("取消"));
    return box.exec() == QMessageBox::Yes;
}
} // namespace

// Coordinates refer to the original image, independent of the window and screen DPI.
class ImageMapCanvas final : public QWidget {
  public:
    QImage photo;
    QMap<int, Pin> pins;
    QMap<int, Profile> profiles;
    int current = 0;
    bool placing = false, editable = false;
    double meters = 1;
    std::function<void(int)> choose, open;
    std::function<void(int, QPoint)> drop;
    std::function<void()> cancel;

    ImageMapCanvas() {
        setObjectName("imageMapCanvas");
        setMinimumSize(280, 220);
        setFocusPolicy(Qt::ClickFocus);
        setMouseTracking(true);
    }
    QRectF area() const {
        if (photo.isNull())
            return {};
        const QSizeF scaled = QSizeF(photo.size()).scaled(size(), Qt::KeepAspectRatio);
        return {QPointF((width() - scaled.width()) / 2, (height() - scaled.height()) / 2), scaled};
    }
    void resetDrag() {
        drag = 0;
        moved = false;
        setCursor(placing ? Qt::CrossCursor : Qt::ArrowCursor);
        update();
    }

  private:
    int drag = 0;
    bool moved = false;
    QPointF origin, cursorPosition, delta;
    QPointF center(int id) const {
        if (drag == id && moved)
            return cursorPosition;
        const auto r = area();
        return r.topLeft() + (QPointF(pins.value(id).pixel) + QPointF(.5, .5)) * (r.width() / photo.width());
    }
    int hit(QPointF point) const {
        if (photo.isNull() || !area().contains(point))
            return 0;
        int closest = 0;
        double distance = 14;
        for (auto it = pins.cbegin(); it != pins.cend(); ++it) {
            const auto d = QLineF(point, center(it.key())).length();
            if (d < distance || (d == distance && it.key() == current)) {
                closest = it.key();
                distance = d;
            }
        }
        return closest;
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#242931"));
        if (photo.isNull()) {
            p.setPen(QColor("#bdc9d6"));
            const auto icon = console::symbol(console::Map).pixmap(48, 48);
            p.drawPixmap(width() / 2 - 24, height() / 2 - 56, icon);
            p.drawText(rect().adjusted(12, height() / 2 + 9, -12, -8),
                       Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                       ui::text("请选择或添加本地平面图"));
            return;
        }
        const auto r = area();
        const double ratio = r.width() / photo.width();
        p.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
        p.drawImage(r, photo);
        p.setClipRect(r);
        for (auto it = pins.cbegin(); it != pins.cend(); ++it) {
            if (it->diameter <= 0 || it->angle <= 0)
                continue;
            const auto at = center(it.key());
            const double radius = qMin(it->diameter * .5 * ratio / meters, r.width() + r.height());
            p.setPen(QPen(QColor(0, 128, 216, 195), 1.2));
            p.setBrush(QColor(0, 170, 255, 64));
            p.drawPie(QRectF(at.x() - radius, at.y() - radius, radius * 2, radius * 2),
                      qRound((90 - it->heading + it->angle / 2) * 16), qRound(-it->angle * 16));
        }
        auto marker = [&](int id) {
            const auto point = center(id);
            const bool selected = id == current;
            p.setBrush(selected ? QColor("#da493e") : QColor("#1678b4"));
            p.setPen(QPen(Qt::white, 2));
            p.drawEllipse(point, 10, 10);
            p.drawPixmap(QRectF(point - QPointF(7, 7), QSizeF(14, 14)),
                         console::symbol(console::Camera).pixmap(14, 14), QRectF());
            const auto name = fontMetrics().elidedText(profiles.value(id).name, Qt::ElideRight, 174);
            const int w = fontMetrics().horizontalAdvance(name) + 16;
            QRectF label(point.x() + 14, point.y() - 12, w, 24);
            if (label.right() > r.right())
                label.moveRight(point.x() - 14);
            label.moveTop(qBound(r.top(), label.top(), qMax(r.top(), r.bottom() - label.height())));
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(18, 34, 51, 223));
            p.drawRoundedRect(label, 4, 4);
            p.setPen(Qt::white);
            p.drawText(label, Qt::AlignCenter, name);
        };
        for (auto i = pins.cbegin(); i != pins.cend(); ++i)
            if (i.key() != current)
                marker(i.key());
        if (pins.contains(current))
            marker(current);
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton || photo.isNull())
            return;
        origin = e->position();
        if (placing && editable && current && area().contains(origin)) {
            drag = current;
            delta = {};
            moved = true;
        } else {
            const auto id = hit(origin);
            if (!id || placing)
                return;
            choose(id);
            if (!editable)
                return;
            drag = id;
            delta = center(id) - origin;
        }
        cursorPosition = origin + delta;
        setCursor(Qt::ClosedHandCursor);
        update();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (!drag) {
            setCursor(placing              ? Qt::CrossCursor
                      : hit(e->position()) ? Qt::PointingHandCursor
                                           : Qt::ArrowCursor);
            return;
        }
        moved |= (e->position() - origin).manhattanLength() >= QApplication::startDragDistance();
        if (moved) {
            cursorPosition = e->position() + delta;
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton || !drag)
            return;
        const int id = drag;
        const auto at = e->position() + delta;
        const auto r = area();
        const bool apply = moved && editable && r.contains(at) && !photo.isNull();
        resetDrag();
        if (apply) {
            const auto pixel = (at - r.topLeft()) * (photo.width() / r.width());
            drop(id, {qBound(0, int(pixel.x()), photo.width() - 1),
                      qBound(0, int(pixel.y()), photo.height() - 1)});
        }
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        const auto id = hit(e->position());
        if (id && e->button() == Qt::LeftButton && !placing) {
            resetDrag();
            choose(id);
            open(id);
        }
    }
    void keyPressEvent(QKeyEvent *e) override {
        if (e->key() == Qt::Key_Escape) {
            if (placing && cancel)
                cancel();
            resetDrag();
        } else
            QWidget::keyPressEvent(e);
    }
};

ImageMap::ImageMap(Store &s, QWidget *parent) : QWidget(parent), store(s) {
    setObjectName("imageMap");
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(4, 4, 4, 4);
    row->setSpacing(5);
    canvas = new ImageMapCanvas;
    row->addWidget(canvas, 1);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setFixedWidth(254);
    auto *side = new QFrame;
    side->setObjectName("side");
    auto *panel = new QVBoxLayout(side);
    panel->setContentsMargins(8, 8, 8, 8);
    panel->setSpacing(5);
    scroll->setWidget(side);
    row->addWidget(scroll);
    auto buttons = [&] {
        auto *line = new QHBoxLayout;
        line->setSpacing(5);
        panel->addLayout(line);
        return line;
    };
    auto button = [](QHBoxLayout *layout, const QString &text, const QString &id) {
        auto *b = new QPushButton(text);
        b->setObjectName("imageMap" + id);
        layout->addWidget(b);
        return b;
    };
    auto section = [&](const QString &name) {
        auto *label = new QLabel(name);
        label->setProperty("section", true);
        panel->addWidget(label);
    };
    auto number = [](const QString &id, double max, int digits) {
        auto *field = new QDoubleSpinBox;
        field->setDecimals(digits);
        field->setRange(0, max);
        field->setButtonSymbols(QAbstractSpinBox::NoButtons);
        field->setObjectName("imageMap" + id);
        field->setKeyboardTracking(false);
        return field;
    };
    section("图片地图");
    auto *imports = buttons();
    add = button(imports, "添加底图…", "Add");
    folder = button(imports, "添加目录…", "Folder");
    maps = new QListWidget;
    maps->setObjectName("imageMapList");
    maps->setIconSize({84, 58});
    maps->setMinimumHeight(105);
    maps->setTextElideMode(Qt::ElideMiddle);
    panel->addWidget(maps, 1);
    forget = button(buttons(), "移除所选底图", "Forget");
    auto *scaleRow = new QFormLayout;
    scaleRow->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    panel->addLayout(scaleRow);
    scale = number("Scale", 1e6, 5);
    scale->setValue(1);
    scaleRow->addRow("米 / 像素", scale);
    section("设备点位");
    devices = new QComboBox;
    devices->setObjectName("imageMapDevice");
    devices->setPlaceholderText("请选择设备");
    devices->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    panel->addWidget(devices);
    auto *actions = buttons();
    place = button(actions, "标注位置", "Place");
    place->setCheckable(true);
    remove = button(actions, "移除点位", "Remove");
    video = button(buttons(), "预览视频", "Video");
    video->setProperty("primary", true);
    section("覆盖示意");
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    panel->addLayout(form);
    diameter = number("Diameter", 1e6, 2);
    heading = number("Heading", 360, 2);
    angle = number("Angle", 360, 2);
    form->addRow("直径（米）", diameter);
    form->addRow("方位角（°）", heading);
    form->addRow("视场角（°）", angle);
    status = new QLabel;
    status->setObjectName("imageMapStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setMinimumHeight(42);
    panel->addWidget(status);
    canvas->choose = [this](int id) { devices->setCurrentIndex(devices->findData(id)); };
    canvas->open = [this](int id) { preview(id); };
    canvas->cancel = [this] { place->setChecked(false); };
    canvas->drop = [this](int id, QPoint pixel) { setPoint(id, pixel); };
    connect(maps, &QListWidget::currentRowChanged, this, &ImageMap::selectMap);
    connect(devices, &QComboBox::currentIndexChanged, this, &ImageMap::showDetails);
    connect(scale, &QDoubleSpinBox::editingFinished, this, &ImageMap::changeScale);
    for (auto *spin : {diameter, heading, angle})
        connect(spin, &QDoubleSpinBox::editingFinished, this, &ImageMap::changeSector);
    connect(place, &QPushButton::toggled, this, [this](bool enabled) {
        canvas->placing = enabled;
        if (enabled)
            canvas->setFocus();
        canvas->resetDrag();
        message(enabled ? "单击底图放置设备，再点标注位置可取消。" : "拖动点位移动，双击点位预览视频。");
    });
    connect(video, &QPushButton::clicked, this, [this] { preview(canvas->current); });
    connect(add, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, ui::text("添加底图"), {},
                                                       ui::text("图片 (*.png *.jpg *.jpeg *.bmp)"));
        if (!path.isEmpty())
            importFiles({path});
    });
    connect(folder, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, ui::text("选择底图目录"));
        if (path.isEmpty())
            return;
        const QDir dir(path);
        QStringList files;
        for (const auto &name :
             dir.entryList({"*.png", "*.jpg", "*.jpeg", "*.bmp"}, QDir::Files | QDir::NoSymLinks, QDir::Name))
            files << dir.filePath(name);
        importFiles(files);
    });
    connect(forget, &QPushButton::clicked, this, [this] {
        const auto version = revision;
        if (!editable() || !mapId ||
            !confirm(this, ui::text("移除底图“%1”和图上全部点位？原始文件和设备档案会保留。")
                               .arg(maps->currentItem()->text())) ||
            revision != version || !editable())
            return;
        QSqlQuery query(store.db);
        query.prepare("DELETE FROM image_map WHERE id=?");
        query.addBindValue(mapId);
        if (!query.exec() || query.numRowsAffected() != 1)
            return message("移除底图失败。");
        loadList(0);
        message("底图和关联点位已移除。");
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const int id = canvas->current;
        const auto version = revision;
        if (!editable() || !canvas->pins.contains(id) ||
            !confirm(
                this,
                ui::text("从底图移除“%1”的点位？设备档案会保留。").arg(canvas->profiles.value(id).name)) ||
            revision != version || canvas->current != id || !editable())
            return;
        QSqlQuery query(store.db);
        query.prepare("DELETE FROM image_pin WHERE device=? AND image=?");
        query.addBindValue(id);
        query.addBindValue(mapId);
        if (!query.exec() || query.numRowsAffected() != 1)
            return message("移除点位失败。");
        refreshDevices();
        message("点位已移除。");
    });
    connect(&store, &Store::devicesChanged, this, [this] {
        if (initialized)
            refreshDevices();
    });
    updateControls();
}

bool ImageMap::editable() const {
    return initialized && Operators::allowed(store.permissions, 3) &&
           Operators::allowed(store.permissions, 6);
}

void ImageMap::message(const QString &text) {
    status->setText(ui::text(text));
}

bool ImageMap::initialize() {
    // Server tables and cascading keys are installed at workspace creation.
    if (store.serverSchema())
        return store.db.isOpen();
    const QStringList schema{
        "CREATE TABLE IF NOT EXISTS image_map(id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "name TEXT NOT NULL UNIQUE COLLATE NOCASE,photo BLOB NOT NULL,thumb BLOB NOT NULL)",
        "CREATE TABLE IF NOT EXISTS image_pin(device INTEGER PRIMARY KEY,image INTEGER NOT NULL,"
        "x INTEGER,y INTEGER,diameter REAL DEFAULT 0,heading REAL DEFAULT 0,angle REAL DEFAULT 0)",
        "CREATE TRIGGER IF NOT EXISTS image_pin_after_device AFTER DELETE ON device BEGIN "
        "DELETE FROM image_pin WHERE device=OLD.id; END",
        "CREATE TRIGGER IF NOT EXISTS image_pin_after_map AFTER DELETE ON image_map BEGIN "
        "DELETE FROM image_pin WHERE image=OLD.id; END",
        "CREATE TABLE IF NOT EXISTS image_map_state(id INTEGER PRIMARY KEY,chosen INTEGER,meters REAL)",
        "INSERT OR IGNORE INTO image_map_state VALUES(1,0,1)"};
    QSqlQuery query(store.db);
    for (const auto &statement : schema)
        if (!query.exec(statement))
            return false;
    return true;
}

void ImageMap::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (!Operators::allowed(store.permissions, 6)) {
        canvas->photo = {};
        canvas->pins.clear();
        canvas->profiles.clear();
        const QSignalBlocker guard(maps);
        maps->clear();
        devices->clear();
        showDetails();
        return;
    }
    if (!initialized)
        initialized = initialize();
    QSqlQuery query(store.db);
    if (!initialized || !query.exec("SELECT chosen,meters FROM image_map_state WHERE id=1") || !query.next())
        return message("无法读取图片地图。");
    const int chosen = query.value(0).toInt();
    const auto value = query.value(1).toDouble();
    query.finish();
    scale->setValue(value >= .00001 && value <= scale->maximum() ? value : 1);
    canvas->meters = scale->value();
    loadList(chosen);
}

void ImageMap::hideEvent(QHideEvent *event) {
    ++revision;
    place->setChecked(false);
    canvas->resetDrag();
    QWidget::hideEvent(event);
}

void ImageMap::importFiles(const QStringList &paths) {
    if (!editable())
        return;
    int first = 0, added = 0;
    for (const auto &path : paths) {
        QFile file(path);
        if (!QFileInfo(path).isFile() || file.size() > maxBytes || !file.open(QIODevice::ReadOnly))
            continue;
        const auto data = file.read(maxBytes + 1);
        const auto photo = decode(data);
        if (photo.isNull())
            continue;
        QBuffer thumb;
        thumb.open(QIODevice::WriteOnly);
        if (!photo.scaled(168, 116, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&thumb, "PNG"))
            continue;
        QSqlQuery query(store.db);
        query.prepare(
            store.postgres()
                ? "INSERT INTO image_map(name,photo,thumb) VALUES(?,?,?) ON CONFLICT DO NOTHING RETURNING id"
            : store.mysql() ? "INSERT INTO image_map(name,photo,thumb) VALUES(?,?,?)"
                            : "INSERT OR IGNORE INTO image_map(name,photo,thumb) VALUES(?,?,?)");
        query.addBindValue(QFileInfo(path).fileName());
        query.addBindValue(data);
        query.addBindValue(thumb.data());
        if (!query.exec() || (!store.postgres() && query.numRowsAffected() != 1))
            continue;
        const auto inserted = store.insertId(query);
        query.finish();
        if (inserted <= 0)
            continue;
        ++added;
        if (!first)
            first = int(inserted);
    }
    if (first)
        loadList(first);
    status->setText(ui::text("已添加 %1 张底图，跳过 %2 张。").arg(added).arg(paths.size() - added));
}

void ImageMap::loadList(int chosen) {
    const QSignalBlocker guard(maps);
    maps->clear();
    QSqlQuery query(store.db);
    query.exec("SELECT id,name,thumb FROM image_map ORDER BY id");
    int row = 0;
    while (query.next()) {
        auto *item = new QListWidgetItem(QIcon(QPixmap::fromImage(decode(query.value(2).toByteArray()))),
                                         query.value(1).toString(), maps);
        item->setData(Qt::UserRole, query.value(0));
        if (query.value(0).toInt() == chosen)
            row = maps->count() - 1;
    }
    maps->setCurrentRow(maps->count() ? row : -1);
    selectMap();
}

void ImageMap::selectMap() {
    mapId = maps->currentItem() ? maps->currentItem()->data(Qt::UserRole).toInt() : 0;
    canvas->photo = {};
    QSqlQuery query(store.db);
    if (mapId) {
        query.prepare("SELECT photo FROM image_map WHERE id=?");
        query.addBindValue(mapId);
        if (query.exec() && query.next())
            canvas->photo = decode(query.value(0).toByteArray());
        query.finish();
    }
    query.prepare("UPDATE image_map_state SET chosen=? WHERE id=1");
    query.addBindValue(mapId);
    query.exec();
    refreshDevices();
    if (canvas->photo.isNull())
        message(mapId ? "底图不可读，请移除后重新添加。" : "添加本地图片或选择底图目录。");
    else
        message("拖动点位移动，双击点位预览视频。");
}

void ImageMap::refreshDevices() {
    ++revision;
    const QSignalBlocker guard(devices);
    const int chosen = canvas->current;
    devices->clear();
    canvas->profiles.clear();
    canvas->pins.clear();
    for (const auto &p : store.profiles()) {
        if (!p.enabled || !p.validate().isEmpty())
            continue;
        canvas->profiles.insert(p.id, p);
        devices->addItem(p.name, p.id);
    }
    QSqlQuery query(store.db);
    query.prepare("SELECT device,x,y,diameter,heading,angle FROM image_pin WHERE image=?");
    query.addBindValue(mapId);
    if (query.exec()) {
        while (query.next()) {
            const int id = query.value(0).toInt();
            const QPoint pixel(query.value(1).toInt(), query.value(2).toInt());
            if (canvas->profiles.contains(id) && canvas->photo.rect().contains(pixel))
                canvas->pins.insert(id, {pixel, query.value(3).toDouble(), query.value(4).toDouble(),
                                         query.value(5).toDouble()});
        }
    }
    devices->setCurrentIndex(devices->count() ? qMax(0, devices->findData(chosen)) : -1);
    showDetails();
}

void ImageMap::showDetails() {
    place->setChecked(false);
    canvas->resetDrag();
    canvas->current = devices->currentData().toInt();
    const auto pin = canvas->pins.value(canvas->current);
    diameter->setValue(pin.diameter);
    heading->setValue(pin.heading);
    angle->setValue(pin.angle);
    updateControls();
}

void ImageMap::updateControls() {
    const bool pinned = canvas->pins.contains(canvas->current);
    canvas->editable = editable();
    add->setEnabled(editable());
    folder->setEnabled(editable());
    forget->setEnabled(editable() && mapId);
    scale->setEnabled(editable());
    place->setEnabled(editable() && canvas->current && !canvas->photo.isNull());
    remove->setEnabled(editable() && pinned);
    video->setEnabled(pinned && Operators::allowed(store.permissions, 0) &&
                      Operators::allowed(store.permissions, 6));
    for (auto *field : {diameter, heading, angle})
        field->setEnabled(editable() && pinned);
}

void ImageMap::preview(int id) {
    if (!canvas->pins.contains(id) || !Operators::allowed(store.permissions, 0) ||
        !Operators::allowed(store.permissions, 6))
        return;
    const auto snapshot = canvas->profiles.value(id);
    for (const auto &p : store.profiles()) {
        if (p.id != id || !p.enabled || p.toJson() != snapshot.toJson())
            continue;
#ifdef Q_OS_WIN
        maps::showPreview(this, store, p);
#else
        const int mode = QSettings().value("desktop/stream", 0).toInt();
        const bool sub = mode == 2 || (mode != 1 && Access::from(store, p).sub);
        emit selected(p, sub ? 3 : 2);
#endif
        return;
    }
    refreshDevices();
    message("设备档案已改变，请重新选择。");
}

void ImageMap::setPoint(int id, QPoint pixel) {
    place->setChecked(false);
    if (!editable() || !mapId || !id || id != canvas->current || !canvas->photo.rect().contains(pixel))
        return;
    const auto version = revision;
    QSqlQuery query(store.db);
    query.prepare("SELECT image FROM image_pin WHERE device=?");
    query.addBindValue(id);
    if (!query.exec())
        return message("读取点位失败。");
    const int old = query.next() ? query.value(0).toInt() : 0;
    query.finish();
    if (old && old != mapId &&
        (!confirm(this,
                  ui::text("“%1”已在其他底图上。移到当前底图？").arg(canvas->profiles.value(id).name)) ||
         version != revision || id != canvas->current || !editable()))
        return;
    const auto snapshot = canvas->profiles.value(id);
    const auto profiles = store.profiles();
    if (std::none_of(profiles.cbegin(), profiles.cend(), [&](const Profile &p) {
            return p.id == id && p.enabled && p.toJson() == snapshot.toJson();
        })) {
        refreshDevices();
        return message("设备档案已改变，请重新选择。");
    }
    if (old) {
        query.prepare("UPDATE image_pin SET image=?,x=?,y=? WHERE device=? AND image=? "
                      "AND EXISTS(SELECT 1 FROM image_map WHERE id=?)");
        for (int value : {mapId, pixel.x(), pixel.y(), id, old, mapId})
            query.addBindValue(value);
    } else {
        query.prepare(
            "INSERT INTO image_pin(device,image,x,y) SELECT ?,?,?,? WHERE "
            "EXISTS(SELECT 1 FROM device WHERE id=?) AND EXISTS(SELECT 1 FROM image_map WHERE id=?)");
        for (int value : {id, mapId, pixel.x(), pixel.y(), id, mapId})
            query.addBindValue(value);
    }
    if (!query.exec() || query.numRowsAffected() != 1)
        return message("保存点位失败。");
    refreshDevices();
    message("点位已保存。拖动可移动，双击可预览。");
}

void ImageMap::changeScale() {
    const double value = scale->value() > 0 ? scale->value() : 1;
    scale->setValue(value);
    if (value == canvas->meters)
        return;
    QSqlQuery query(store.db);
    query.prepare("UPDATE image_map_state SET meters=? WHERE id=1");
    query.addBindValue(value);
    if (!editable() || !query.exec() || query.numRowsAffected() != 1) {
        scale->setValue(canvas->meters);
        return message("比例尺保存失败。");
    }
    canvas->meters = value;
    canvas->update();
}

void ImageMap::changeSector() {
    auto it = canvas->pins.find(canvas->current);
    if (it == canvas->pins.end() ||
        (it->diameter == diameter->value() && it->heading == heading->value() && it->angle == angle->value()))
        return;
    QSqlQuery query(store.db);
    query.prepare("UPDATE image_pin SET diameter=?,heading=?,angle=? WHERE device=? AND image=?");
    query.addBindValue(diameter->value());
    query.addBindValue(heading->value());
    query.addBindValue(angle->value());
    query.addBindValue(canvas->current);
    query.addBindValue(mapId);
    if (!editable() || !query.exec() || query.numRowsAffected() != 1) {
        showDetails();
        return message("覆盖参数保存失败。");
    }
    it->diameter = diameter->value();
    it->heading = heading->value();
    it->angle = angle->value();
    canvas->update();
}
