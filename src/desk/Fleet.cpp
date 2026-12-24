#include "Fleet.h"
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
class TileCanvas final : public QWidget {
  public:
    QString root;
    QList<Profile> devices;
    int zoom = 3;
    QPointF center = {.5, .5}, last;
    QCache<QString, QPixmap> cache{160};
    std::function<void(Profile)> choose;
    std::function<void(QString)> info;
    double scale() const { return 256. * (1 << zoom); }
    QPointF offset() const { return QPointF(width() * .5, height() * .5) - center * scale(); }
    void adjust(int dz, QPointF mouse) {
        auto focus = (mouse - offset()) / scale();
        zoom = qBound(1, zoom + dz, 20);
        center = focus - (mouse - QPointF(rect().center())) / scale();
        clamp();
        update();
    }
    void clamp() {
        center.setX(qBound(0., center.x(), 1.));
        center.setY(qBound(0., center.y(), 1.));
    }
    void paintEvent(QPaintEvent *) override {
        QPainter g(this);
        g.fillRect(rect(), QColor("#eaf0f3"));
        const auto off = offset();
        const int xmin = int(std::floor(-off.x() / 256)), ymin = int(std::floor(-off.y() / 256));
        for (int x = xmin; x <= xmin + width() / 256 + 1; x++)
            for (int y = ymin; y <= ymin + height() / 256 + 1; y++) {
                if (x < 0 || y < 0 || x >= (1 << zoom) || y >= (1 << zoom))
                    continue;
                QRect tile(off.toPoint() + QPoint(x * 256, y * 256), QSize(256, 256));
                const auto key = QString("%1/%2/%3").arg(zoom).arg(x).arg(y);
                if (!root.isEmpty() && !cache.contains(key)) {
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
                if (auto *pix = cache.object(key))
                    g.drawPixmap(tile, *pix);
                else {
                    g.setPen(QColor("#cad9df"));
                    g.drawRect(tile);
                    g.setPen(QColor("#849da6"));
                    g.drawText(tile.adjusted(8, 5, -8, -5), Qt::AlignTop | Qt::AlignLeft, key);
                }
            }
        g.setRenderHint(QPainter::Antialiasing);
        for (const auto &p : devices)
            if (p.located) {
                auto px = Atlas::project(p.lat, p.lon) * scale() + off;
                g.setPen(QPen(Qt::white, 2));
                g.setBrush(QColor("#008478"));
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
    auto *v = new QVBoxLayout(this);
    auto *h = new QHBoxLayout;
    v->addLayout(h);
    auto *folder = new QPushButton("打开离线瓦片…");
    auto *list = new QComboBox;
    auto *minus = new QPushButton("缩小");
    auto *plus = new QPushButton("放大");
    auto *open = new QPushButton("查看设备");
    auto *feed = new QPushButton("主码流");
    h->addWidget(folder);
    h->addWidget(list, 1);
    h->addWidget(open);
    h->addWidget(feed);
    h->addWidget(minus);
    h->addWidget(plus);
    auto *note = new QLabel(
        "选择 XYZ 瓦片根目录（z/x/y.jpg 或 .png）。无图区域显示坐标网格。双击圆点可进入设备控制。");
    note->setWordWrap(true);
    v->addWidget(note);
    canvas = new TileCanvas;
    canvas->setMouseTracking(true);
    v->addWidget(canvas, 1);
    canvas->root = QSettings().value("map/path").toString();
    auto *where = new QLabel("在设备档案中填写坐标后，可在此定位。");
    v->addWidget(where);
    canvas->info = [where](const QString &text) { where->setText(text); };
    canvas->choose = [this](Profile p) { emit selected(p, 0); };
    connect(list, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i < 0 || i >= canvas->devices.size())
            return;
        auto p = canvas->devices[i];
        canvas->center = project(p.lat, p.lon);
        canvas->zoom = 14;
        canvas->update();
    });
    auto updateList = [this, list, &s] {
        canvas->devices.clear();
        list->clear();
        for (const auto &p : s.profiles())
            if (p.located) {
                canvas->devices << p;
                list->addItem(p.name);
            }
        if (canvas->devices.isEmpty())
            list->setPlaceholderText("无已定位设备");
        canvas->update();
    };
    connect(&s, &Store::devicesChanged, this, updateList);
    updateList();
    for (auto *b : {open, feed})
        connect(b, &QPushButton::clicked, this, [this, list, b, open] {
            int i = list->currentIndex();
            if (i >= 0 && i < canvas->devices.size())
                emit selected(canvas->devices[i], b == open ? 0 : 2);
        });
    for (auto *b : {minus, plus})
        connect(b, &QPushButton::clicked, this,
                [this, b, plus] { canvas->adjust(b == plus ? 1 : -1, canvas->rect().center()); });
    connect(folder, &QPushButton::clicked, this, [this, &s] {
        auto dir = QFileDialog::getExistingDirectory(this, "选择 z/x/y 离线瓦片根目录");
        if (dir.isEmpty())
            return;
        canvas->root = dir;
        canvas->cache.clear();
        canvas->update();
        QSettings().setValue("map/path", dir);
        s.log("地图", "选择本地瓦片目录");
    });
}

void Atlas::locate(const Profile &p) {
    auto *list = findChild<QComboBox *>();
    for (int i = 0; i < canvas->devices.size(); ++i)
        if (canvas->devices[i].id == p.id && list)
            list->setCurrentIndex(i);
    canvas->center = project(p.lat, p.lon);
    canvas->zoom = 14;
    canvas->update();
}
