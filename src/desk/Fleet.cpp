#include "Fleet.h"
#include "ConsoleStyle.h"
#include <algorithm>
#include <cmath>

Fleet::Fleet(Store &s) : store(s) {
    auto *v = new QVBoxLayout(this);
    auto *tools = new QHBoxLayout;
    search = new QLineEdit;
    search->setPlaceholderText("按名称、地址或分组搜索");
    auto *create = new QPushButton("新增设备");
    auto *importer = new QPushButton("导入 JSON");
    auto *exporter = new QPushButton("导出档案");
    tools->addWidget(search, 1);
    tools->addWidget(create);
    tools->addWidget(importer);
    tools->addWidget(exporter);
    v->addLayout(tools);
    auto *split = new QSplitter;
    v->addWidget(split, 1);
    tree = new QTreeWidget;
    tree->setColumnCount(3);
    tree->setHeaderLabels({"名称 / 分组", "IPv4", "类型"});
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->setColumnWidth(1, 140);
    tree->setColumnWidth(2, 60);
    tree->setAlternatingRowColors(true);
    split->addWidget(tree);
    auto *formBox = new QWidget;
    auto *layout = new QVBoxLayout(formBox);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    name = new QLineEdit;
    group = new QLineEdit;
    host = new QLineEdit;
    primary = new QLineEdit;
    secondary = new QLineEdit;
    kind = new QComboBox;
    kind->addItems({"IPC", "NVR"});
    form->addRow("名称", name);
    form->addRow("类型", kind);
    form->addRow("分组", group);
    form->addRow("IPv4", host);
    port = new QSpinBox;
    data = new QSpinBox;
    for (auto *field : {port, data})
        field->setRange(1, 65535);
    form->addRow("控制端口", port);
    form->addRow("数据端口", data);
    primary->setPlaceholderText("rtsp://设备地址/路径");
    secondary->setPlaceholderText("选填");
    form->addRow("主码流", primary);
    form->addRow("子码流", secondary);
    located = new QCheckBox("在地图上标注");
    lat = new QDoubleSpinBox;
    lon = new QDoubleSpinBox;
    form->addRow("", located);
    for (auto *d : {lat, lon}) {
        d->setDecimals(6);
        d->setRange(-180, 180);
        connect(located, &QCheckBox::toggled, d, &QWidget::setEnabled);
    }
    form->addRow("经度", lon);
    form->addRow("纬度", lat);
    auto *hint = new QLabel("只保存本机档案，不保存设备口令。带凭据的流地址请在视频页临时使用。");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *btns = new QHBoxLayout;
    auto *save = new QPushButton("保存档案");
    auto *del = new QPushButton("移除");
    save->setProperty("primary", true);
    btns->addWidget(save);
    btns->addWidget(del);
    layout->addLayout(btns);
    auto *grid = new QGridLayout;
    layout->addLayout(grid);
    QStringList actions = {"设备控制", "48M 管理", "主码流", "子码流", "地图定位", "ONVIF"};
    for (int i = 0; i < actions.size(); i++) {
        auto *b = new QPushButton(actions[i]);
        grid->addWidget(b, i / 2, i % 2);
        connect(b, &QPushButton::clicked, this, [this, i] { route(i); });
    }
    layout->addStretch();
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(formBox);
    split->addWidget(scroll);
    split->setSizes({540, 390});
    connect(tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        auto *it = tree->currentItem();
        if (!it)
            return;
        for (const auto &p : store.profiles())
            if (p.id == it->data(0, Qt::UserRole).toInt()) {
                fill(p);
                break;
            }
    });
    connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it, int) {
        if (it->parent())
            route(0);
    });
    connect(create, &QPushButton::clicked, this, [this] {
        tree->clearSelection();
        fill({});
        name->setFocus();
    });
    connect(save, &QPushButton::clicked, this, [this] {
        const auto p = editor();
        if (!store.save(p)) {
            QMessageBox::warning(this, "保存失败", store.error);
            return;
        }
        for (const auto &u : store.profiles())
            if (u.name == p.name)
                fill(u);
        refresh();
    });
    connect(del, &QPushButton::clicked, this, [this] {
        if (id &&
            QMessageBox::question(this, "移除本机档案", "确认移除选中档案？历史事件将保留。",
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
            if (store.remove(id))
                fill({});
    });
    connect(importer, &QPushButton::clicked, this, [this] {
        QFile f(QFileDialog::getOpenFileName(this, "导入档案", {}, "JSON (*.json)"));
        if (f.fileName().isEmpty())
            return;
        if (!f.open(QIODevice::ReadOnly) || f.size() > 8 * 1024 * 1024) {
            QMessageBox::warning(this, "读取失败", "请使用小于 8 MiB 的 JSON 文件。");
            return;
        }
        if (!store.importProfiles(QJsonDocument::fromJson(f.readAll()).array()))
            QMessageBox::warning(this, "未导入任何条目", store.error);
    });
    connect(exporter, &QPushButton::clicked, this, [this] {
        auto path = QFileDialog::getSaveFileName(this, "导出全部设备档案", "devices.json", "JSON (*.json)");
        if (path.isEmpty())
            return;
        QJsonArray rows;
        for (const auto &p : store.profiles())
            rows.append(p.toJson());
        QSaveFile file(path);
        auto bytes = QJsonDocument(rows).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            QMessageBox::warning(this, "导出失败", file.errorString());
    });
    connect(search, &QLineEdit::textChanged, this, &Fleet::refresh);
    connect(&s, &Store::devicesChanged, this, &Fleet::refresh);
    fill({});
    refresh();
}
void Fleet::fill(const Profile &p) {
    id = p.id;
    name->setText(p.name);
    kind->setCurrentText(p.kind.isEmpty() ? "IPC" : p.kind);
    group->setText(p.group);
    host->setText(p.ip);
    port->setValue(p.control);
    data->setValue(p.data);
    primary->setText(p.main);
    secondary->setText(p.sub);
    located->setChecked(p.located);
    lat->setValue(p.lat);
    lon->setValue(p.lon);
    lat->setEnabled(p.located);
    lon->setEnabled(p.located);
}
Profile Fleet::editor() const {
    Profile p;
    p.id = id;
    p.ip = host->text().trimmed();
    p.name = name->text().trimmed();
    p.group = group->text().trimmed();
    p.kind = kind->currentText();
    p.control = port->value();
    p.data = data->value();
    p.main = primary->text().trimmed();
    p.sub = secondary->text().trimmed();
    p.lat = lat->value();
    p.lon = lon->value();
    p.located = located->isChecked();
    return p;
}
void Fleet::route(int action) {
    auto p = editor();
    auto issue = p.validate();
    if (!issue.isEmpty()) {
        QMessageBox::information(this, "设备档案", issue);
        return;
    }
    emit selected(p, action);
}
void Fleet::refresh() {
    QSignalBlocker guard(tree);
    tree->clear();
    QMap<QString, QTreeWidgetItem *> groups;
    for (const auto &p : store.profiles()) {
        if (!(p.group + " " + p.name + " " + p.ip).contains(search->text(), Qt::CaseInsensitive))
            continue;
        QString key = p.group.isEmpty() ? "未分组" : p.group;
        if (!groups.contains(key)) {
            auto *top = new QTreeWidgetItem(tree, QStringList{key});
            groups.insert(key, top);
            top->setFlags(top->flags() & ~Qt::ItemIsSelectable);
            top->setExpanded(true);
        }
        auto *row = new QTreeWidgetItem(groups[key], QStringList{p.name, p.ip, p.kind});
        row->setData(0, Qt::UserRole, p.id);
        if (id == p.id)
            tree->setCurrentItem(row);
    }
}

static constexpr double pi = 3.14159265358979323846;
QPointF Atlas::project(double lat, double lon) {
    return {(lon + 180) / 360, (1 - std::asinh(std::tan(lat * pi / 180)) / pi) / 2};
}
QPointF Atlas::unproject(QPointF p) {
    return {p.x() * 360 - 180, std::atan(std::sinh((1 - 2 * p.y()) * pi)) * 180 / pi};
}
namespace {
QString tileDirectory(const QString &base) {
    if (base.isEmpty() || !QDir::isAbsolutePath(base))
        return {};
    for (const auto *sub : {"MultiDevApp/maparcgis/tiles", "maparcgis/tiles", "tiles", "."}) {
        QDir dir(QDir(base).filePath(sub));
        if (!dir.exists())
            continue;
        for (int z = 0; z <= 20; ++z)
            if (QFileInfo(dir.filePath(QString::number(z))).isDir())
                return dir.canonicalPath();
    }
    return {};
}
QString localMap() {
    const auto selected = tileDirectory(QSettings().value("map/path").toString());
    if (!selected.isEmpty())
        return selected;
    QDir bin(QCoreApplication::applicationDirPath());
    // On macOS the executable lives three levels below the folder that contains the app.
    for (int i = 0; i <= 3; ++i) {
        for (const auto *sub : {"MultiDevApp/maparcgis/tiles", "maparcgis/tiles"}) {
            auto found = tileDirectory(bin.filePath(sub));
            if (!found.isEmpty())
                return found;
        }
        if (!bin.cdUp())
            break;
    }
    return {};
}
} // namespace

class TileCanvas final : public QWidget {
  public:
    QString root;
    QList<Profile> devices;
    int zoom = 3;
    QPointF center = {.5, .5}, last;
    QCache<QString, QPixmap> cache{160};
    std::function<void(Profile)> choose;
    std::function<void(QString)> info;
    int minZoom = 1, maxZoom = 20, nativeZoom = 20, homeZoom = 3;
    QPointF homeCenter{.5, .5};
    bool imagery = true;
    std::function<void()> changed;
    void view(QPointF point, int level) {
        center = point;
        zoom = qBound(minZoom, level, maxZoom);
        clamp();
        update();
        if (changed)
            changed();
    }
    void home() { view(homeCenter, homeZoom); }
    void load(const QString &path) {
        root = path;
        setProperty("tileRoot", path);
        cache.clear();
        homeCenter = {.5, .5};
        homeZoom = 3;
        minZoom = 1;
        maxZoom = nativeZoom = 20;
        if (root.isEmpty())
            return home();
        QDir base(root);
        QList<int> levels;
        for (int i = 0; i <= 20; ++i)
            if (QFileInfo(base.filePath(QString::number(i))).isDir())
                levels << i;
        if (levels.isEmpty())
            return home();
        minZoom = levels.first();
        nativeZoom = levels.last();
        maxZoom = qMin(20, nativeZoom + 4);
        const auto ini = base.absoluteFilePath("../../config/video_system.ini");
        if (base.dirName() == "tiles" && QFileInfo::exists(ini)) {
            QSettings config(ini, QSettings::IniFormat);
            auto parts = config.value("MapConfig/MapCenter").toStringList().join(',').split(',');
            bool xOk, yOk;
            double x = parts.value(0).toDouble(&xOk), y = parts.value(1).toDouble(&yOk);
            if (xOk && yOk && qAbs(x) <= 180 && qAbs(y) <= 85.05112878) {
                homeCenter = Atlas::project(y, x);
                homeZoom = config.value("MapConfig/MapZoom", nativeZoom).toInt();
                return home();
            }
        }
        // A bare XYZ directory may contain only a small, regional subset of the world.
        auto median = [](const QDir &dir, bool folders) {
            QList<int> numbers;
            for (const auto &name : dir.entryList(folders ? QDir::Dirs | QDir::NoDotAndDotDot : QDir::Files,
                                                   QDir::NoSort)) {
                bool ok;
                int value = QFileInfo(name).baseName().toInt(&ok);
                if (ok && value >= 0)
                    numbers.append(value);
            }
            std::sort(numbers.begin(), numbers.end());
            return numbers.isEmpty() ? -1 : numbers[numbers.size() / 2];
        };
        homeZoom = nativeZoom;
        QDir level(base.filePath(QString::number(nativeZoom)));
        int x = median(level, true);
        int y = median(QDir(level.filePath(QString::number(x))), false);
        if (x >= 0 && y >= 0)
            homeCenter = QPointF(x + .5, y + .5) / (1 << nativeZoom);
        home();
    }
    double scale() const { return 256. * (1 << zoom); }
    QPointF offset() const { return QPointF(width() * .5, height() * .5) - center * scale(); }
    void adjust(int dz, QPointF mouse) {
        auto focus = (mouse - offset()) / scale();
        const int level = qBound(minZoom, zoom + dz, maxZoom);
        view(focus - (mouse - QPointF(width() * .5, height() * .5)) / (256. * (1 << level)), level);
    }
    void clamp() {
        center.setX(qBound(0., center.x(), 1.));
        center.setY(qBound(0., center.y(), 1.));
    }
    void paintEvent(QPaintEvent *) override {
        QPainter g(this);
        g.fillRect(rect(), QColor("#333f4a"));
        const auto off = offset();
        const int source = imagery ? qMin(nativeZoom, zoom) : zoom;
        const int side = 256 << (zoom - source);
        const int xmin = int(std::floor(-off.x() / side)), ymin = int(std::floor(-off.y() / side));
        g.setRenderHint(QPainter::SmoothPixmapTransform, true);
        for (int x = xmin; x <= xmin + width() / side + 1; x++)
            for (int y = ymin; y <= ymin + height() / side + 1; y++) {
                if (x < 0 || y < 0 || x >= (1 << source) || y >= (1 << source))
                    continue;
                QRect tile(off.toPoint() + QPoint(x * side, y * side), QSize(side, side));
                const auto key = QString("%1/%2/%3").arg(source).arg(x).arg(y);
                if (imagery && !root.isEmpty() && !cache.contains(key)) {
                    for (const auto &ext : {".png", ".jpg", ".jpeg"}) {
                        auto path = QDir(root).filePath(key + ext);
                        if (!QFileInfo::exists(path))
                            continue;
                        QImageReader reader(path);
                        reader.setScaledSize({256, 256});
                        auto image = reader.read();
                        if (!image.isNull()) {
                            cache.insert(key, new QPixmap(QPixmap::fromImage(image)));
                            break;
                        }
                    }
                }
                if (auto *pix = imagery ? cache.object(key) : nullptr)
                    g.drawPixmap(tile, *pix);
                else {
                    g.setPen(QColor("#455464"));
                    g.drawRect(tile);
                    g.setPen(QColor("#a6bac9"));
                    g.drawText(tile.adjusted(8, 5, -8, -5), Qt::AlignTop | Qt::AlignLeft, key);
                }
            }
        g.setRenderHint(QPainter::Antialiasing);
        for (const auto &p : devices)
            if (p.located) {
                auto px = Atlas::project(p.lat, p.lon) * scale() + off;
                g.setPen(QPen(Qt::white, 2));
                g.setBrush(QColor("#ea524a"));
                g.drawEllipse(px, 8, 8);
                QRectF label(px + QPointF(12, -14),
                             QSizeF(qMin(220, fontMetrics().horizontalAdvance(p.name) + 16), 28));
                g.setPen(Qt::NoPen);
                g.setBrush(QColor("#143348"));
                g.drawRoundedRect(label, 5, 5);
                g.setPen(Qt::white);
                g.drawText(label, Qt::AlignCenter,
                           fontMetrics().elidedText(p.name, Qt::ElideRight, int(label.width()) - 8));
            }
    }
    void mousePressEvent(QMouseEvent *e) override { last = e->position(); }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (e->buttons() & Qt::LeftButton) {
            center += (last - e->position()) / scale();
            last = e->position();
            clamp();
            update();
            if (changed)
                changed();
        }
        auto pos = Atlas::unproject((e->position() - offset()) / scale());
        if (info)
            info(QString("Z%1    经度 %2    纬度 %3")
                     .arg(zoom)
                     .arg(pos.x(), 0, 'f', 6)
                     .arg(pos.y(), 0, 'f', 6));
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        for (const auto &p : devices)
            if (p.located &&
                QLineF(e->position(), Atlas::project(p.lat, p.lon) * scale() + offset()).length() < 15) {
                if (choose)
                    choose(p);
                return;
            }
        adjust(1, e->position());
    }
    void wheelEvent(QWheelEvent *e) override { adjust(e->angleDelta().y() > 0 ? 1 : -1, e->position()); }
};
Atlas::Atlas(Store &s) {
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(4, 4, 4, 4);
    row->setSpacing(5);
    auto *bar = new QVBoxLayout;
    row->addLayout(bar);
    auto nav = [bar](const QString &name, console::Symbol icon) {
        auto *b = new QToolButton;
        b->setProperty("menuSide", true);
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setFixedSize(128, 72);
        b->setText(name);
        b->setIcon(console::symbol(icon));
        b->setIconSize({32, 32});
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        bar->addWidget(b);
        return b;
    };
    auto *local = nav("离 线 地 图", console::Map);
    auto *grid = nav("坐 标 网 格", console::Target);
    bar->addStretch();
    auto *folder = new QPushButton("打开地图目录…");
    bar->addWidget(folder);
    canvas = new TileCanvas;
    canvas->setMinimumSize(280, 240);
    canvas->setMouseTracking(true);
    canvas->setObjectName("offlineMap");
    row->addWidget(canvas, 1);
    for (int delta : {1, -1}) {
        auto *b = new QPushButton(delta > 0 ? "+" : "−", canvas);
        b->setObjectName(delta > 0 ? "mapPlus" : "mapMinus");
        b->setGeometry(12, delta > 0 ? 12 : 43, 31, 31);
        b->setStyleSheet("QPushButton {background:white;color:#202020;font-size:21px;"
                         "font-weight:bold;border:1px solid #aaa;padding:0;}"
                         "QPushButton:hover {background:#ddd;}");
        connect(b, &QPushButton::clicked, this, [this, delta] {
            canvas->view(canvas->center, canvas->zoom + delta);
        });
    }
    auto *panel = new QFrame;
    panel->setObjectName("side");
    panel->setFixedWidth(230);
    row->addWidget(panel);
    auto *v = new QVBoxLayout(panel);
    v->setContentsMargins(7, 7, 7, 7);
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    v->addLayout(form);
    auto *lon = new QDoubleSpinBox, *lat = new QDoubleSpinBox;
    for (auto *field : {lon, lat}) {
        const double limit = field == lon ? 180 : 85.051128;
        field->setDecimals(6);
        field->setRange(-limit, limit);
        field->setSingleStep(.001);
        field->setButtonSymbols(QAbstractSpinBox::NoButtons);
    }
    form->addRow("目标经度", lon);
    form->addRow("目标纬度", lat);
    auto *layer = new QLabel;
    form->addRow("地图类型", layer);
    auto *level = new QSpinBox;
    level->setObjectName("mapZoom");
    form->addRow("缩放级别", level);
    auto *list = new QComboBox;
    list->setPlaceholderText("选择已定位设备");
    list->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    form->addRow("选择设备", list);
    auto *nearby = new QLineEdit;
    nearby->setReadOnly(true);
    form->addRow("最近设备", nearby);
    auto *go = new QPushButton("定位目标坐标");
    auto *display = new QPushButton("居中显示选择设备");
    auto *open = new QPushButton("查看设备参数");
    auto *feed = new QPushButton("显示选择设备视频");
    auto *find = new QPushButton("查找最近设备");
    auto *reset = new QPushButton("返回地图中心");
    auto *reload = new QPushButton("重新刷新地图");
    for (auto *b : {go, display, open, feed, find, reset, reload})
        v->addWidget(b);
    v->addStretch();
    auto *where = new QLabel;
    where->setWordWrap(true);
    where->setTextFormat(Qt::PlainText);
    v->addWidget(where);
    canvas->info = [where](const QString &text) { where->setText(text); };
    canvas->choose = [this](Profile p) { emit selected(p, 0); };
    canvas->changed = [=] {
        QSignalBlocker guard(level);
        level->setRange(canvas->minZoom, canvas->maxZoom);
        level->setValue(canvas->zoom);
        auto point = unproject(canvas->center);
        lon->setValue(point.x());
        lat->setValue(point.y());
        nearby->clear();
    };
    auto showLayer = [=](bool images) {
        canvas->imagery = images;
        layer->setText(images ? "离线卫星图" : "坐标网格");
        layer->setToolTip(canvas->root);
        (images ? local : grid)->setChecked(true);
        canvas->update();
    };
    connect(local, &QToolButton::clicked, this, [=] {
        if (canvas->root.isEmpty())
            folder->click();
        showLayer(!canvas->root.isEmpty());
    });
    connect(grid, &QToolButton::clicked, this, [showLayer] { showLayer(false); });
    connect(go, &QPushButton::clicked, this, [=] {
        canvas->view(project(lat->value(), lon->value()), level->value());
    });
    connect(level, &QSpinBox::valueChanged, this, [go] { go->click(); });
    connect(reset, &QPushButton::clicked, this, [this] { canvas->home(); });
    connect(reload, &QPushButton::clicked, this, [this, showLayer] {
        canvas->load(localMap());
        showLayer(!canvas->root.isEmpty());
    });
    auto centerDevice = [this, list] {
        int i = list->currentIndex();
        if (i >= 0 && i < canvas->devices.size())
            locate(canvas->devices[i]);
    };
    connect(list, &QComboBox::activated, this, centerDevice);
    connect(display, &QPushButton::clicked, this, centerDevice);
    auto updateButtons = [=] {
        for (auto *button : {display, open, feed})
            button->setEnabled(list->currentIndex() >= 0);
    };
    connect(list, &QComboBox::currentIndexChanged, this, updateButtons);
    auto updateList = [=, &s] {
        auto id = list->currentData();
        canvas->devices.clear();
        list->clear();
        for (const auto &p : s.profiles())
            if (p.located) {
                canvas->devices << p;
                list->addItem(p.name, p.id);
            }
        list->setCurrentIndex(list->findData(id));
        updateButtons();
        nearby->clear();
        find->setEnabled(list->count() > 0);
        canvas->update();
    };
    connect(&s, &Store::devicesChanged, this, updateList);
    updateList();
    connect(find, &QPushButton::clicked, this, [=] {
        double best = -2;
        int index = -1;
        double y = lat->value() * pi / 180;
        for (int i = 0; i < canvas->devices.size(); ++i) {
            const auto &p = canvas->devices[i];
            double other = p.lat * pi / 180;
            double score = std::sin(y) * std::sin(other) +
                           std::cos(y) * std::cos(other) * std::cos((p.lon - lon->value()) * pi / 180);
            if (score > best) {
                best = score;
                index = i;
            }
        }
        list->setCurrentIndex(index);
        nearby->setText(list->currentText());
    });
    for (auto *b : {open, feed})
        connect(b, &QPushButton::clicked, this, [this, list, b, open] {
            int i = list->currentIndex();
            if (i >= 0 && i < canvas->devices.size())
                emit selected(canvas->devices[i], b == open ? 0 : 2);
        });
    connect(folder, &QPushButton::clicked, this, [this, &s, showLayer] {
        auto dir = QFileDialog::getExistingDirectory(this, "选择安装目录、maparcgis 或 XYZ 瓦片目录");
        if (dir.isEmpty())
            return;
        const auto tiles = tileDirectory(dir);
        if (tiles.isEmpty()) {
            QMessageBox::warning(this, "离线地图", "没有找到 z/x/y 格式的本地瓦片目录。");
            return;
        }
        QSettings().setValue("map/path", tiles);
        canvas->load(tiles);
        showLayer(true);
        s.log("地图", "选择本地瓦片目录");
    });
    canvas->load(localMap());
    showLayer(!canvas->root.isEmpty());
}

void Atlas::locate(const Profile &p) {
    auto *list = findChild<QComboBox *>();
    if (list)
        list->setCurrentIndex(list->findData(p.id));
    canvas->view(project(p.lat, p.lon), 14);
}
