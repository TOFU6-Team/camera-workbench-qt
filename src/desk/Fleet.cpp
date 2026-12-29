#include "Fleet.h"
#include "FleetCsv.h"
#include "Access.h"
#include "Language.h"
#include "MapPreview.h"
#include "Operators.h"
#include "TableOutput.h"
#include "WorldLayer.h"
#include "ConsoleStyle.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr qint64 profileFileLimit = 8 * 1024 * 1024;

QString profilePath(QWidget *parent, const QString &kind, bool importing, bool &csv) {
    const QString title = ui::text(importing ? "导入档案" : "导出当前筛选的设备档案");
    QFileDialog picker(parent, title);
    const bool singleKind = !FleetCsv::columns(kind).isEmpty();
    if (singleKind)
        picker.setOption(QFileDialog::DontUseNativeDialog);
    picker.setObjectName(importing ? "fleetImportPicker" : "fleetExportPicker");
    picker.setFileMode(importing ? QFileDialog::ExistingFile : QFileDialog::AnyFile);
    picker.setAcceptMode(importing ? QFileDialog::AcceptOpen : QFileDialog::AcceptSave);
    picker.setLabelText(QFileDialog::LookIn, ui::text("查找位置"));
    picker.setLabelText(QFileDialog::FileName, ui::text("文件名"));
    picker.setLabelText(QFileDialog::FileType, ui::text("文件类型"));
    picker.setLabelText(QFileDialog::Accept, ui::text(importing ? "打开" : "保存"));
    picker.setLabelText(QFileDialog::Reject, ui::text("取消"));
    const auto csvFilter = ui::text("原版 %1 CSV (*.csv)").arg(kind);
    QStringList filters{"JSON (*.json)"};
    if (singleKind) {
        filters << csvFilter;
        // Show the limitations before a CSV is read, even when the user skipped the tooltip.
        if (auto *grid = qobject_cast<QGridLayout *>(picker.layout())) {
            auto *notice = new QLabel(csvFilter + "\n" + FleetCsv::describe(kind));
            notice->setObjectName("fleetCsvNotice");
            notice->setTextFormat(Qt::PlainText);
            notice->setWordWrap(true);
            grid->addWidget(notice, grid->rowCount(), 0, 1, grid->columnCount());
        }
    }
    picker.setNameFilters(filters);
    if (!importing) {
        picker.setDefaultSuffix("json");
        picker.selectFile("devices");
        auto suffix = [&picker, csvFilter](const QString &filter) {
            picker.setDefaultSuffix(filter == csvFilter ? "csv" : "json");
        };
        QObject::connect(&picker, &QFileDialog::filterSelected, &picker, suffix);
        // Qt does not emit filterSelected for all changes in its widget-based picker.
        if (singleKind)
            for (auto *combo : picker.findChildren<QComboBox *>())
                if (combo->findText(csvFilter) >= 0)
                    QObject::connect(combo, &QComboBox::currentTextChanged, &picker, suffix);
    }
    if (picker.exec() != QDialog::Accepted)
        return {};
    const QString path = picker.selectedFiles().value(0);
    if (path.isEmpty())
        return {};
    csv = filters.size() == 2 && picker.selectedNameFilter() == csvFilter;
    if (!path.endsWith(csv ? ".csv" : ".json", Qt::CaseInsensitive)) {
        QMessageBox::warning(parent, title, ui::text("文件扩展名与所选格式不符，请重新选择。"));
        return {};
    }
    return path;
}

bool confirmProfileCsv(QWidget *parent, const QString &kind, bool importing, int count,
                       bool *replace = nullptr) {
    const auto summary = count == 1 ? ui::text(importing ? "文件含 1 条 %1 档案，当前搜索词不限制导入。"
                                                         : "将导出当前筛选的 1 条 %1 档案。")
                                    : ui::text(importing ? "文件含 %1 条 %2 档案，当前搜索词不限制导入。"
                                                         : "将导出当前筛选的 %1 条 %2 档案。")
                                          .arg(count);
    QMessageBox box(QMessageBox::Question, ui::text(importing ? "导入档案" : "导出档案"),
                    summary.arg(kind) + "\n\n" + FleetCsv::describe(kind),
                    QMessageBox::Yes | QMessageBox::Cancel, parent);
    box.setTextFormat(Qt::PlainText);
    box.setObjectName(importing ? "fleetCsvImportConfirm" : "fleetCsvExportConfirm");
    box.button(QMessageBox::Yes)->setText(ui::text(importing ? "追加" : "导出"));
    QPushButton *replaceButton = nullptr;
    if (replace) {
        replaceButton = box.addButton(ui::text("整类替换…"), QMessageBox::DestructiveRole);
        replaceButton->setObjectName("fleetCsvReplace");
    }
    box.button(QMessageBox::Cancel)->setText(ui::text("取消"));
    box.setDefaultButton(QMessageBox::Cancel);
    const int result = box.exec();
    if (replaceButton && box.clickedButton() == replaceButton) {
        *replace = true;
        return true;
    }
    return result == QMessageBox::Yes;
}

bool sameProfiles(const QList<Profile> &before, const QList<Profile> &after) {
    return before.size() == after.size() &&
           std::equal(before.cbegin(), before.cend(), after.cbegin(), [](const Profile &a, const Profile &b) {
               return a.id == b.id && a.toJson() == b.toJson();
           });
}

bool reviewCameras(QWidget *parent, QJsonArray &batch, const QList<bool> &fromDevice) {
    QDialog review(parent);
    review.setObjectName("searchImportReview");
    review.setWindowTitle(ui::text("核对摄像机档案"));
    auto *layout = new QVBoxLayout(&review);
    auto *note =
        new QLabel(batch.size() == 1 ? ui::text("将添加 1 条本机档案，跳过已有地址。设备类型可逐行修改。"
                                                "原版模板未经验证，子码流始终使用模板。添加后不会自动连接。")
                                     : ui::text("将添加 %1 条本机档案，跳过已有地址。设备类型可逐行修改。"
                                                "原版模板未经验证，子码流始终使用模板。添加后不会自动连接。")
                                           .arg(batch.size()));
    note->setWordWrap(true);
    layout->addWidget(note);
    auto *table = new QTableWidget(batch.size(), 6);
    table->setObjectName("searchImportRows");
    table->setHorizontalHeaderLabels({ui::text("设备地址"), ui::text("设备类型"), ui::text("产品代号"),
                                      ui::text("主码流来源"), ui::text("主码流"), ui::text("子码流")});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    for (int i = 0; i < batch.size(); ++i) {
        const auto profile = Profile::fromJson(batch.at(i).toObject());
        auto *choice = new QComboBox;
        choice->setObjectName("searchImportType");
        choice->addItem("AI-Camera", "AI-Camera");
        choice->addItem("Littro-IPC", "Littro-IPC");
        choice->addItem(ui::text("未指定"), QString());
        table->setCellWidget(i, 1, choice);
        auto cell = [&](int column, const QString &value) {
            auto *item = new QTableWidgetItem(value);
            item->setToolTip(value.toHtmlEscaped());
            table->setItem(i, column, item);
        };
        cell(0, profile.ip);
        cell(2, profile.model);
        cell(3, ui::text(fromDevice.at(i) ? "设备上报" : "原版模板"));
        cell(4, profile.main);
        cell(5, profile.sub);
    }
    table->resizeColumnsToContents();
    for (int i = 0; i < table->columnCount(); ++i)
        table->setColumnWidth(i, qBound(i == 1 ? 140 : 80, table->columnWidth(i) + 12, 365));
    table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table);
    auto *confirm = new QDialogButtonBox(QDialogButtonBox::Yes | QDialogButtonBox::No);
    auto *yes = confirm->button(QDialogButtonBox::Yes);
    yes->setObjectName("searchImportConfirm");
    yes->setText(ui::text("确认添加"));
    yes->setAutoDefault(false);
    auto *no = confirm->button(QDialogButtonBox::No);
    no->setObjectName("searchImportCancel");
    no->setText(ui::text("取消"));
    no->setDefault(true);
    QObject::connect(confirm, &QDialogButtonBox::accepted, &review, &QDialog::accept);
    QObject::connect(confirm, &QDialogButtonBox::rejected, &review, &QDialog::reject);
    layout->addWidget(confirm);
    review.resize(qMin(1060, parent->width()), qBound(250, 168 + table->rowCount() * 38, 540));
    if (review.exec() != QDialog::Accepted)
        return false;
    for (int i = 0; i < batch.size(); ++i) {
        auto profile = Profile::fromJson(batch.at(i).toObject());
        profile.ipcType = static_cast<QComboBox *>(table->cellWidget(i, 1))->currentData().toString();
        batch.replace(i, profile.toJson());
    }
    return true;
}

// Cell edits belong to the current form. Only its Save button writes a profile.
class ProfileDelegate final : public QStyledItemDelegate {
  public:
    using Field = std::function<QWidget *(const QModelIndex &)>;
    ProfileDelegate(QWidget *parent, Field lookup) : QStyledItemDelegate(parent), field(std::move(lookup)) {}

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &index) const override {
        auto *source = field(index);
        if (!source)
            return nullptr;
        QWidget *editor;
        if (auto *types = qobject_cast<QComboBox *>(source)) {
            auto *choice = new QComboBox(parent);
            for (int i = 0; i < types->count(); ++i)
                choice->addItem(types->itemText(i));
            editor = choice;
        } else
            editor = new QLineEdit(parent);
        editor->setObjectName("fleetCellEditor");
        active = editor;
        return editor;
    }
    void finish() {
        if (!active || !active->isVisible())
            return;
        auto current = active;
        active.clear();
        emit commitData(current);
        if (current)
            emit closeEditor(current);
    }
    void setEditorData(QWidget *editor, const QModelIndex &index) const override {
        auto *source = field(index);
        if (auto *types = qobject_cast<QComboBox *>(source))
            static_cast<QComboBox *>(editor)->setCurrentIndex(types->currentIndex());
        else if (auto *text = qobject_cast<QLineEdit *>(source)) {
            auto *line = static_cast<QLineEdit *>(editor);
            line->setText(text->text());
            line->selectAll();
        }
    }
    void setModelData(QWidget *editor, QAbstractItemModel *, const QModelIndex &index) const override {
        auto *source = field(index);
        if (auto *types = qobject_cast<QComboBox *>(source))
            types->setCurrentIndex(static_cast<QComboBox *>(editor)->currentIndex());
        else if (auto *text = qobject_cast<QLineEdit *>(source))
            text->setText(static_cast<QLineEdit *>(editor)->text());
    }
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override {
        QStyledItemDelegate::initStyleOption(option, index);
        auto *source = field(index);
        if (auto *text = qobject_cast<QLineEdit *>(source))
            option->text = text->text();
        else if (auto *types = qobject_cast<QComboBox *>(source); types && option->text != ui::text("停用"))
            option->text = types->currentText();
    }
  private:
    Field field;
    mutable QPointer<QWidget> active;
};
} // namespace

Fleet::Fleet(Store &s, quint16 discoveryFixture) : store(s) {
    auto *v = new QVBoxLayout(this);
    auto *tools = new QHBoxLayout;
    search = new QLineEdit;
    search->setObjectName("fleetSearch");
    filter = new QComboBox;
    filter->setObjectName("fleetFilter");
    filter->addItem("全部", QStringLiteral(""));
    filter->addItem("摄像机 IPC", "IPC");
    filter->addItem("录像机 NVR", "NVR");
    filter->addItem("广域光电搜索器", "GSS");
    search->setPlaceholderText("按名称、地址或分组搜索");
    auto *create = new QPushButton("新增设备");
    auto *importer = new QPushButton("导入档案");
    auto *exporter = new QPushButton("导出档案");
    auto describeFiles = [this, importer, exporter] {
        const auto type = filter->currentData().toString();
        const auto formats =
            FleetCsv::columns(type).isEmpty()
                ? ui::text("全部类型仅支持 JSON。选择设备类别后可以使用原版 CSV。")
                : ui::text("可选 JSON 或原版 %1 CSV。").arg(type) + "\n" + FleetCsv::describe(type);
        importer->setToolTip(formats);
        exporter->setToolTip(ui::text("仅导出当前筛选的设备，包含地址和坐标。") + "\n" + formats);
    };
    connect(filter, &QComboBox::currentIndexChanged, this, describeFiles);
    describeFiles();
    create->setObjectName("fleetNew");
    importer->setObjectName("fleetImport");
    exporter->setObjectName("fleetExport");
    tools->addWidget(filter);
    tools->addWidget(search, 1);
    tools->addWidget(create);
    tools->addWidget(importer);
    tools->addWidget(exporter);
    auto *bulk = new QHBoxLayout;
    auto button = [this, bulk](QString title, QString key, auto fn) {
        auto *b = new QPushButton(title);
        b->setObjectName(key);
        bulk->addWidget(b);
        connect(b, &QPushButton::clicked, this, fn);
    };
    button("撤销编辑", "fleetUndo", [this] { resetEditor(); });
    // A modal file picker or confirmation runs a nested event loop. Never carry the
    // decision over to a different filter, account or database.
    const auto captureScope = [this] {
        return [this, type = filter->currentData(), keyword = search->text(), account = store.operatorName,
                connection = store.db.connectionName()] {
            return Operators::allowed(store.permissions, 3) && store.operatorName == account &&
                   store.db.connectionName() == connection && filter->currentData() == type &&
                   search->text() == keyword;
        };
    };
    button("清空筛选结果", "fleetClear", [this, captureScope] {
        const auto inScope = captureScope();
        if (!inScope())
            return;
        const auto entries = visibleRecords();
        if (entries.isEmpty()) {
            hint->setText(ui::text("当前筛选没有设备。"));
            return;
        }
        if (!canDiscard() || !inScope())
            return;
        const auto prompt =
            entries.size() == 1
                ? ui::text("移除当前筛选下的 1 条「%1」档案和对应启动配置？历史告警和媒体保留。")
                : ui::text("移除当前筛选下的 %1 条「%2」档案和对应启动配置？历史告警和媒体保留。")
                      .arg(entries.size());
        if (QMessageBox::question(this, ui::text("移除本机设备"), prompt.arg(filter->currentText()),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes ||
            !inScope())
            return;
        if (!store.removeBatch(entries))
            QMessageBox::warning(this, "移除失败", store.error);
        else
            resetEditor();
    });
    bulk->addStretch();
    auto importResults = [this](const QList<QUrl> &entries, QWidget *source = nullptr) {
        if (entries.isEmpty())
            return false;
        QSet<QString> seen;
        for (const auto &p : store.profiles())
            seen << p.ip << p.name;
        QJsonArray batch;
        QList<bool> fromDevice;
        QStringList hosts;
        for (const auto &url : entries) {
            if (seen.contains(url.host()))
                continue;
            Profile p;
            p.ip = p.name = url.host();
            p.kind = filter->currentData().toString();
            if (p.kind.isEmpty())
                p.kind = "IPC";
            const auto equipment = discovery::reported(source, url);
            if (!equipment.kind().isEmpty() && equipment.kind() != p.kind)
                continue;
            p.vendor = equipment.vendor;
            p.model = equipment.model;
            p.group = "ONVIF";
            p.onvifEndpoint = url.toString(QUrl::FullyEncoded);
            if (p.kind == "IPC") {
                const bool reported = !equipment.reportedMain.isEmpty();
                p.main = reported ? equipment.reportedMain : discovery::templateStream(p.ip);
                p.sub = discovery::templateStream(p.ip, true);
                fromDevice << reported;
            }
            batch << p.toJson();
            hosts << (p.model.isEmpty() ? p.ip : p.ip + " (" + p.model + ")");
            seen << p.ip;
        }
        if (batch.isEmpty()) {
            hint->setText(ui::text("所选地址已有同名或同地址档案。"));
            return false;
        }
        const auto prompt =
            batch.size() == 1 ? ui::text("将添加 1 条本机档案，跳过已有地址。请在接入前核对端口和码流。\n%1")
                              : ui::text("将添加 %1 条本机档案，跳过已有地址。请在接入前核对端口和码流。\n%2")
                                    .arg(batch.size());
        const auto message = prompt.arg(hosts.mid(0, 10).join("  "));
        QMessageBox review(QMessageBox::Question, "批量添加", message, QMessageBox::Yes | QMessageBox::No,
                           this);
        review.setTextFormat(Qt::PlainText);
        review.setDefaultButton(QMessageBox::No);
        if (fromDevice.isEmpty() ? review.exec() != QMessageBox::Yes
                                 : !reviewCameras(this, batch, fromDevice))
            return false;
        if (!store.importProfiles(batch)) {
            QMessageBox::warning(this, "添加失败", store.error);
            return false;
        }
        hint->setText(batch.size() == 1 ? ui::text("已添加 1 条档案，未自动连接。")
                                        : ui::text("已添加 %1 条档案，未自动连接。").arg(batch.size()));
        return true;
    };
    auto *showSearch = new QPushButton("搜索");
    showSearch->setObjectName("fleetToggleSearch");
    showSearch->setCheckable(true);
    bulk->addWidget(showSearch);
    button("批量发现", "fleetBatch", [this, importResults, discoveryFixture] {
        importResults(discoveryFixture ? discovery::simulate(this, true, discoveryFixture)
                                       : discovery::chooseSeveral(this));
    });
    button("单台选择…", "fleetDiscover", [this, discoveryFixture] {
        if (!canDiscard())
            return;
        auto endpoint = discoveryFixture ? discovery::simulate(this, false, discoveryFixture).value(0)
                                         : discovery::choose(this);
        if (endpoint.isEmpty())
            return;
        tree->clearSelection();
        tree->setCurrentItem(nullptr);
        fill({});
        updateActions();
        host->setText(endpoint.host());
        if (kind->currentText() == "IPC") {
            ipcType->setCurrentIndex(ipcType->findData("AI-Camera"));
            primary->setText(discovery::templateStream(endpoint.host()));
            secondary->setText(discovery::templateStream(endpoint.host(), true));
        }
        findChild<QLineEdit *>("fleetOnvifEndpoint")->setText(endpoint.toString(QUrl::FullyEncoded));
        name->setText(endpoint.host());
        name->setFocus();
        hint->setText(kind->currentText() == "IPC"
                          ? ui::text("已填入原版码流模板，未经设备验证。请核对设备类型和码流后保存。")
                          : ui::text("已填入发现的地址。核对类型和端口后保存。"));
    });
    button("打印", "fleetPrint", [this] { report(0); });
    button("PDF", "fleetPdf", [this] { report(1); });
    button("XLS", "fleetExcel", [this] { report(2); });
    v->addLayout(tools);
    v->addLayout(bulk);
    auto *split = new QSplitter;
    v->addWidget(split, 1);
    tree = new QTreeWidget;
    tree->setObjectName("fleetTree");
    tree->setColumnCount(5);
    tree->setHeaderLabels({ui::text("名称 / 分组"), ui::text("设备地址"), ui::text("类型"), ui::text("厂家"),
                           ui::text("产品代号")});
    tree->header()->setStretchLastSection(false);
    tree->header()->setMinimumSectionSize(76);
    tree->setColumnWidth(3, 78);
    tree->setColumnWidth(4, ui::english() ? 110 : 86);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->setColumnWidth(1, 140);
    tree->setColumnWidth(2, ui::english() ? 92 : 60);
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
    name->setObjectName("fleetName");
    host->setObjectName("fleetIp");
    kind->setObjectName("fleetKind");
    kind->addItems({"IPC", "NVR", "GSS"});
    form->addRow("名称", name);
    form->addRow("类型", kind);
    recorder = new QComboBox;
    recorder->setObjectName("fleetRecorder");
    recorder->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    recorder->setMinimumContentsLength(10);
    recorder->setToolTip(ui::text("按名称关联本机录像机档案，不启动录像或网络连接。"));
    form->addRow(ui::text("录像机"), recorder);
    ipcType = new QComboBox;
    ipcType->setObjectName("fleetIpcType");
    ipcType->addItem("未指定", QString());
    for (auto name : {"AI-Camera", "Littro-IPC"})
        ipcType->addItem(name, name);
    ipcType->setToolTip("请按设备档案选择，匹配的设备类型用于主程序屏蔽区。");
    form->addRow("设备类型", ipcType);
    direction = new QComboBox;
    direction->setObjectName("fleetScanDirection");
    direction->addItem("未指定", -1);
    direction->addItem("正向", 0);
    direction->addItem("反向", 1);
    direction->setToolTip("接入匹配通道后用于预置全景。修改方向不会发送运动指令。");
    form->addRow("云台安装方向", direction);
    connect(kind, &QComboBox::currentTextChanged, this, [this](const QString &text) {
        recorder->setEnabled(text == "IPC");
        if (text != "IPC")
            recorder->setCurrentIndex(0);
        ipcType->setEnabled(text == "IPC");
        direction->setEnabled(text != "NVR");
        if (text == "NVR")
            direction->setCurrentIndex(0);
        if (text != "IPC")
            ipcType->setCurrentIndex(0);
    });
    form->addRow("分组", group);
    form->addRow("IPv4", host);
    auto *endpoint = new QLineEdit;
    endpoint->setObjectName("fleetOnvifEndpoint");
    endpoint->setPlaceholderText("选填");
    form->addRow("ONVIF 服务", endpoint);
    vendor = new QLineEdit;
    model = new QLineEdit;
    note = new QLineEdit;
    enabled = new QCheckBox("启用档案");
    enabled->setObjectName("fleetEnabled");
    form->addRow("厂家", vendor);
    form->addRow("产品代号", model);
    form->addRow("备注", note);
    form->addRow("", enabled);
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
    located->setObjectName("fleetLocated");
    lat = new QDoubleSpinBox;
    lon = new QDoubleSpinBox;
    form->addRow("", located);
    for (auto *d : {lat, lon}) {
        d->setDecimals(7);
        d->setRange(-180, 180);
        connect(located, &QCheckBox::toggled, d, &QWidget::setEnabled);
    }
    form->addRow("经度", lon);
    form->addRow("纬度", lat);
    hint = new QLabel;
    hint->setObjectName("fleetHint");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *btns = new QHBoxLayout;
    save = new QPushButton("保存档案");
    remove = new QPushButton("移除");
    save->setObjectName("fleetSave");
    remove->setObjectName("fleetRemove");
    save->setProperty("primary", true);
    btns->addWidget(save);
    btns->addWidget(remove);
    layout->addLayout(btns);
    auto *grid = new QGridLayout;
    layout->addLayout(grid);
    QStringList actions = {"设备控制", "48M 管理", "主码流", "子码流", "地图定位", "ONVIF"};
    for (int i = 0; i < actions.size(); i++) {
        auto *b = new QPushButton(actions[i]);
        b->setObjectName("fleetAction" + QString::number(i));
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
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->setItemDelegate(new ProfileDelegate(tree, [this](const QModelIndex &index) -> QWidget * {
        if (!tablePolicy || !id || index.siblingAtColumn(0).data(Qt::UserRole).toInt() != id)
            return nullptr;
        switch (index.column()) {
        case 0: return name;
        case 1: return host;
        case 2: return kind;
        case 3: return vendor;
        case 4: return model;
        default: return nullptr;
        }
    }));
    for (auto *edit : {name, host, vendor, model})
        connect(edit, &QLineEdit::textChanged, tree->viewport(), qOverload<>(&QWidget::update));
    connect(kind, &QComboBox::currentIndexChanged, tree->viewport(), qOverload<>(&QWidget::update));
    auto editCell = [this](QTreeWidgetItem *item, int column) {
        if (!item->parent())
            return;
        const QPersistentModelIndex index(tree->indexFromItem(item, column));
        const int target = item->data(0, Qt::UserRole).toInt();
        if (tablePolicy == 2 && !item->isSelected())
            tree->setCurrentItem(item, column, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        if (index.isValid() && id == target && selectedId() == target)
            tree->edit(index);
    };
    connect(tree, &QTreeWidget::itemPressed, this, [this, editCell](QTreeWidgetItem *item, int column) {
        if (tablePolicy == 1)
            editCell(item, column);
    });
    connect(tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        static_cast<ProfileDelegate *>(tree->itemDelegate())->finish();
        const int next = selectedId();
        if (!next) {
            if (!dirty())
                fill({});
            updateActions();
            return;
        }
        if (next != id && !canDiscard()) {
            QSignalBlocker guard(tree);
            tree->clearSelection();
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
                if (id && (*it)->data(0, Qt::UserRole).toInt() == id)
                    tree->setCurrentItem(*it, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            updateActions();
            return;
        }
        if (next != id)
            for (const auto &p : store.profiles())
                if (p.id == next) {
                    fill(p);
                    break;
                }
        updateActions();
    });
    connect(tree, &QTreeWidget::itemDoubleClicked, this, [this, editCell](QTreeWidgetItem *it, int column) {
        if (tablePolicy)
            editCell(it, column);
        else if (it->parent() && it->isSelected() && it->data(0, Qt::UserRole).toInt() == id)
            route(0);
    });
    connect(create, &QPushButton::clicked, this, [this] {
        if (!canDiscard())
            return;
        tree->clearSelection();
        tree->setCurrentItem(nullptr);
        fill({});
        updateActions();
        name->setFocus();
    });
    connect(save, &QPushButton::clicked, this, [this] {
        static_cast<ProfileDelegate *>(tree->itemDelegate())->finish();
        const auto p = editor();
        if (conflict &&
            QMessageBox::question(this, "档案已更新", "继续保存会覆盖其他页面的修改。确认覆盖？",
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        if (p.id && selectedId() != p.id)
            return;
        if (!store.save(p)) {
            QMessageBox::warning(this, "保存失败", store.error);
            return;
        }
        for (const auto &u : store.profiles())
            if (u.name == p.name)
                fill(u);
        refresh();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        static_cast<ProfileDelegate *>(tree->itemDelegate())->finish();
        const int target = selectedId();
        const auto ids = selectedIds();
        const auto before = record;
        if (!target || target != id || conflict)
            return;
        QList<Profile> entries;
        QStringList names;
        for (const auto &p : store.profiles())
            if (ids.contains(p.id)) {
                entries << p;
                names << p.name;
            }
        if (entries.size() != ids.size())
            return refresh();
        auto text = ui::text("确认移除本机档案「%1」？历史事件将保留。").arg(record.value("name").toString());
        if (entries.size() > 1)
            text = ui::text("确认移除选中的 %1 条本机档案及其启动配置？历史事件将保留。\n%2\n")
                       .arg(entries.size())
                       .arg(names.mid(0, 10).join(ui::english() ? ", " : "、"));
        if (dirty())
            text += "\n" + ui::text("未保存的修改也将丢弃。");
        QMessageBox question(QMessageBox::Question, ui::text("移除本机档案"), text,
                             QMessageBox::Yes | QMessageBox::No, this);
        question.setTextFormat(Qt::PlainText);
        question.setDefaultButton(QMessageBox::No);
        if (question.exec() == QMessageBox::Yes && target == selectedId() && id == target &&
            record == before && !conflict && ids == selectedIds()) {
            if (!store.removeBatch(entries)) {
                QMessageBox::warning(this, "移除失败", store.error);
                return;
            }
            fill({});
            updateActions();
        }
    });
    connect(importer, &QPushButton::clicked, this, [this, captureScope] {
        const auto inScope = captureScope();
        if (!inScope())
            return;
        const auto type = filter->currentData().toString();
        const auto entries = visibleRecords();
        bool csv = false;
        QList<Profile> allOfKind;
        if (!type.isEmpty())
            for (const auto &p : store.profiles())
                if (p.kind == type)
                    allOfKind << p;
        QFile file(profilePath(this, type, true, csv));
        if (file.fileName().isEmpty() || !inScope())
            return;
        QByteArray bytes;
        if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly) ||
            (bytes = file.read(profileFileLimit + 1)).size() > profileFileLimit ||
            file.error() != QFileDevice::NoError) {
            QMessageBox::warning(this, ui::text("读取失败"),
                                 ui::text("请选择可读取且不超过 8 MiB 的档案文件。"));
            return;
        }
        file.close();
        QJsonArray batch;
        bool replace = false;
        if (csv) {
            const auto issue = FleetCsv::decode(bytes, type, batch);
            if (!issue.isEmpty()) {
                QMessageBox::warning(this, ui::text("未导入任何条目"), issue);
                return;
            }
            if (!confirmProfileCsv(this, type, true, batch.size(),
                                   allOfKind.isEmpty() ? nullptr : &replace) ||
                !inScope())
                return;
            if (!sameProfiles(entries, visibleRecords())) {
                hint->setText(ui::text("筛选结果已变化，请重新操作。"));
                return;
            }
        } else {
            batch = QJsonDocument::fromJson(bytes).array();
        }
        if (replace) {
            auto available = [&] {
                if (!inScope())
                    return false;
                if (std::any_of(allOfKind.cbegin(), allOfKind.cend(),
                                [this](const auto &p) { return profileInUse && profileInUse(p.id); })) {
                    hint->setText(ui::text("该类设备正在使用，请断开连接并停止播放后再替换。"));
                    return false;
                }
                return true;
            };
            if (!available() || !canDiscard() || !available())
                return;
            const auto prompt =
                allOfKind.size() == 1
                    ? ui::text("将移除全部 %1 档案共 1 条，包括搜索未显示的 %2 条，再导入 %3 条。").arg(type)
                    : ui::text("将移除全部 %1 档案共 %2 条，包括搜索未显示的 %3 条，再导入 %4 条。")
                          .arg(type)
                          .arg(allOfKind.size());
            const auto question = prompt.arg(allOfKind.size() - entries.size()).arg(batch.size());
            QMessageBox warning(QMessageBox::Warning, ui::text("确认整类替换"), question,
                                QMessageBox::Yes | QMessageBox::Cancel, this);
            warning.setObjectName("fleetCsvReplaceConfirm");
            warning.setTextFormat(Qt::PlainText);
            warning.setInformativeText(
                ui::text("将清除对应启动配置，重新分配编号。历史告警和媒体保留。请先备份，操作无法撤销。"));
            warning.button(QMessageBox::Yes)->setText(ui::text("确认整类替换"));
            warning.button(QMessageBox::Cancel)->setText(ui::text("取消"));
            warning.setDefaultButton(QMessageBox::Cancel);
            if (warning.exec() != QMessageBox::Yes || !available())
                return;
            if (!store.replaceProfiles(type, allOfKind, batch)) {
                QMessageBox::warning(this, ui::text("未导入任何条目"), ui::text(store.error));
                return;
            }
            resetEditor();
            hint->setText(ui::text("已替换 %1 类档案，移除 %2 条，导入 %3 条。")
                              .arg(type)
                              .arg(allOfKind.size())
                              .arg(batch.size()));
            return;
        }
        if (!store.importProfiles(batch))
            QMessageBox::warning(this, ui::text("未导入任何条目"), store.error);
        else
            hint->setText((batch.size() == 1
                               ? ui::text("已导入 1 条档案，当前筛选显示 %1 条。")
                               : ui::text("已导入 %1 条档案，当前筛选显示 %2 条。").arg(batch.size()))
                              .arg(visibleRecords().size()));
    });
    connect(exporter, &QPushButton::clicked, this, [this, captureScope] {
        const auto inScope = captureScope();
        if (!inScope())
            return;
        const auto type = filter->currentData().toString();
        const auto entries = visibleRecords();
        bool csv = false;
        const auto path = profilePath(this, type, false, csv);
        if (path.isEmpty() || !inScope())
            return;
        QByteArray bytes;
        if (csv) {
            const auto issue = FleetCsv::encode(entries, type, bytes);
            if (!issue.isEmpty()) {
                QMessageBox::warning(this, ui::text("导出失败"), issue);
                return;
            }
            if (!confirmProfileCsv(this, type, false, entries.size()) || !inScope())
                return;
            if (!sameProfiles(entries, visibleRecords())) {
                hint->setText(ui::text("筛选结果已变化，请重新操作。"));
                return;
            }
        } else {
            QJsonArray rows;
            for (const auto &p : entries)
                rows.append(p.toJson());
            bytes = QJsonDocument(rows).toJson();
        }
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            QMessageBox::warning(this, ui::text("导出失败"), file.errorString());
    });
    auto *pane = discovery::embedded(
        [this, importResults](const QList<QUrl> &entries) {
            return importResults(entries, findChild<QWidget *>("fleetSearchPane"));
        },
        discoveryFixture);
    pane->setObjectName("fleetSearchPane");
    pane->setMinimumHeight(196);
    pane->setMaximumHeight(252);
    v->addWidget(pane);
    auto selectPane = [this, pane, showSearch] {
        const auto type = filter->currentData().toString();
        const bool available = type == "IPC" || type == "GSS";
        pane->setProperty("deviceKind", type);
        showSearch->setVisible(available);
        const QSignalBlocker block(showSearch);
        const bool visible = available && QSettings().value("discovery/show" + type, true).toBool();
        showSearch->setChecked(visible);
        pane->setVisible(visible);
    };
    connect(showSearch, &QPushButton::toggled, this, [this, pane](bool on) {
        QSettings().setValue("discovery/show" + filter->currentData().toString(), on);
        pane->setVisible(on);
    });
    connect(filter, &QComboBox::currentIndexChanged, this, [pane, selectPane] {
        pane->hide();
        pane->findChild<QTableWidget *>("searchResults")->setRowCount(0);
        selectPane();
    });
    selectPane();
    connect(filter, &QComboBox::currentIndexChanged, this, &Fleet::refresh);
    connect(search, &QLineEdit::textChanged, this, &Fleet::refresh);
    connect(&s, &Store::devicesChanged, this, &Fleet::refresh);
    fill({});
    setTablePolicy(QSettings().value("desktop/tablePolicy").toInt());
    refresh();
}
QList<Profile> Fleet::visibleRecords() const {
    QList<Profile> result;
    const auto type = filter->currentData().toString();
    for (const auto &p : store.profiles())
        if ((type.isEmpty() || p.kind == type) &&
            (p.group + " " + p.name + " " + p.ip).contains(search->text().trimmed(), Qt::CaseInsensitive))
            result.append(p);
    return result;
}
void Fleet::resetEditor() {
    static_cast<ProfileDelegate *>(tree->itemDelegate())->finish();
    auto selected = selectedId();
    for (const auto &p : store.profiles())
        if (p.id == selected) {
            fill(p);
            updateActions();
            return;
        }
    fill({});
    updateActions();
}
void Fleet::report(int mode) {
    const auto type = filter->currentData().toString(), keyword = search->text();
    const auto allowed = [=] {
        return Operators::allowed(store.permissions, 3) && filter->currentData() == type &&
               keyword == search->text();
    };
    if (!allowed())
        return;
    const bool recorder = type == "NVR";
    const bool camera = type == "IPC";
    tableoutput::Table original, extended;
    extended.fields = {"设备档案",
                       {"编号", "名称", "类型", "设备地址", "分组、厂家、型号、状态、端口及备注"}};
    if (recorder) {
        original.fields = {"录像机信息", {"编号", "设备名称", "设备类型", "设备地址", "启用", "备注"}};
        original.fields.tableWidths = {50, 150, 120, 150, 60, 100};
    } else if (camera) {
        original.fields = {"摄像机信息", {"编号", "名称", "录像机", "厂家", "启用", "产品代号"}};
        original.fields.tableWidths = {50, 120, 120, 150, 60, 150};
    } else if (type == "GSS") {
        original.fields = {"广域光电搜索器信息", {"编号", "名称", "产品代号", "IP地址", "启用"}};
        original.fields.tableWidths = {50, 120, 180, 120, 60};
    } else {
        original.fields = extended.fields;
        original.fields.tableWidths = {60, 150, 80, 150, 380};
    }
    auto profiles = visibleRecords();
    std::sort(profiles.begin(), profiles.end(),
              [](const Profile &a, const Profile &b) { return a.id < b.id; });
    for (const auto &p : profiles) {
        const auto number = QString::number(p.id);
        const QString state = p.enabled ? "启用" : "停用";
        QStringList details{p.group, p.vendor, p.model, state,
                            QString("端口 %1 / %2").arg(p.control).arg(p.data)};
        if (p.located)
            details << QString("%1, %2").arg(p.lon, 0, 'f', 6).arg(p.lat, 0, 'f', 6);
        details << p.note;
        details.removeAll(QString());
        extended.rows.append({number, p.name, p.kind, p.ip, details.join("   ")});
        if (recorder)
            original.rows.append({number, p.name, p.model, p.ip, state, p.note});
        else if (camera)
            original.rows.append({number, p.name, p.recorderName, p.vendor, state, p.model});
        else if (type == "GSS")
            original.rows.append({number, p.name, p.model, p.ip, state});
        else
            original.rows.append(extended.rows.last());
    }
    if (!tableoutput::write(this, store, original, extended, mode, allowed))
        QMessageBox::warning(this, "设备档案", "输出失败，请检查文件和打印设置。");
}
void Fleet::setKindFilter(const QString &type) {
    filter->setCurrentIndex(qMax(0, filter->findData(type)));
}
void Fleet::setTablePolicy(int policy) {
    static_cast<ProfileDelegate *>(tree->itemDelegate())->finish();
    tablePolicy = policy == 1 || policy == 2 ? policy : 0;
    const QSignalBlocker guard(tree);
    const bool many = tablePolicy == 2;
    tree->setSelectionMode(many ? QAbstractItemView::MultiSelection : QAbstractItemView::SingleSelection);
    if (!many && tree->selectedItems().size() > 1)
        tree->clearSelection();
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if (!(*it)->parent())
            continue;
        (*it)->setFlags((*it)->flags().setFlag(Qt::ItemIsEditable, tablePolicy != 0));
        if (!many && id && (*it)->data(0, Qt::UserRole).toInt() == id)
            tree->setCurrentItem(*it, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
    updateActions();
    tree->viewport()->update();
}
QSet<int> Fleet::selectedIds() const {
    QSet<int> ids;
    for (const auto *row : tree->selectedItems())
        if (row->parent())
            ids.insert(row->data(0, Qt::UserRole).toInt());
    return ids;
}
int Fleet::selectedId() const {
    auto *row = tree->currentItem();
    if (!row || !row->isSelected())
        row = tree->selectedItems().value(0);
    return row ? row->data(0, Qt::UserRole).toInt() : 0;
}
bool Fleet::dirty() const {
    return editor().toJson() != baseline;
}
bool Fleet::canDiscard() {
    static_cast<ProfileDelegate *>(tree->itemDelegate())->finish();
    return !dirty() ||
           QMessageBox::question(this, "未保存的修改", "要放弃当前档案的修改吗？",
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}
void Fleet::updateActions() {
    const bool selected = id && selectedId() == id;
    const auto count = tree->selectedItems().size();
    remove->setText(count > 1 ? ui::text("移除所选 (%1)").arg(count) : ui::text("移除"));
    remove->setEnabled(selected && !conflict);
    save->setEnabled(!id || selected);
    if (id && !selected)
        hint->setText(ui::text("已保留编辑内容。请重新选中原档案后再保存。"));
    else if (conflict)
        hint->setText(ui::text("档案已在其他页面更新。已保留本页修改，保存前请核对。"));
    else if (tablePolicy)
        hint->setText(ui::text(
            tablePolicy == 1 ? "按下单元格编辑，点“保存档案”后写入本机。"
                             : "单击可多选，双击单元格编辑。保存仅针对右侧档案，移除作用于全部选中行。"));
    else
        hint->setText(ui::text("只保存本机档案，不保存设备口令。带凭据的流地址请在视频页临时使用。"));
}
void Fleet::selectRecorder(const QString &name) {
    // Preserve orphaned names on CSV import and after a recorder rename/removal.
    // Never pick a different recorder simply because it now occupies the same row.
    const QSignalBlocker guard(recorder);
    const int missing = recorder->findData(true, Qt::UserRole + 1);
    if (missing >= 0)
        recorder->removeItem(missing);
    int index = recorder->findData(name);
    if (!name.isEmpty() && index < 0) {
        index = recorder->count();
        recorder->addItem(ui::text("%1（未匹配）").arg(name), name);
        recorder->setItemData(index, true, Qt::UserRole + 1);
    }
    recorder->setCurrentIndex(qMax(0, index));
}

void Fleet::fill(const Profile &p) {
    id = p.id;
    name->setText(p.name);
    const auto type = p.id ? p.kind : filter->currentData().toString();
    kind->setCurrentText(type.isEmpty() ? "IPC" : type);
    selectRecorder(p.recorderName);
    vendor->setText(p.vendor);
    model->setText(p.model);
    ipcType->setCurrentIndex(qMax(0, ipcType->findData(p.ipcType)));
    direction->setCurrentIndex(qMax(0, direction->findData(p.scanDirection)));
    note->setText(p.note);
    enabled->setChecked(p.enabled);
    group->setText(p.group);
    host->setText(p.ip);
    findChild<QLineEdit *>("fleetOnvifEndpoint")->setText(p.onvifEndpoint);
    port->setValue(p.control);
    data->setValue(p.data);
    primary->setText(p.main);
    secondary->setText(p.sub);
    located->setChecked(p.located);
    lat->setValue(p.lat);
    lon->setValue(p.lon);
    lat->setEnabled(p.located);
    lon->setEnabled(p.located);
    baseline = editor().toJson();
    record = p.toJson();
    conflict = false;
}
Profile Fleet::editor() const {
    Profile p;
    p.id = id;
    p.ip = host->text().trimmed();
    p.onvifEndpoint = findChild<QLineEdit *>("fleetOnvifEndpoint")->text().trimmed();
    p.name = name->text().trimmed();
    p.group = group->text().trimmed();
    p.vendor = vendor->text().trimmed();
    p.model = model->text().trimmed();
    p.note = note->text().trimmed();
    p.enabled = enabled->isChecked();
    p.kind = kind->currentText();
    if (p.kind == "IPC") {
        p.ipcType = ipcType->currentData().toString();
        p.recorderName = recorder->currentData().toString();
    }
    if (p.kind != "NVR")
        p.scanDirection = direction->currentData().toInt();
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
    auto issue = p.enabled ? p.validate() : QString("该档案已停用。");
    if (!issue.isEmpty()) {
        console::information(this, ui::text("设备档案"), ui::text(issue));
        return;
    }
    if (action == 4 && dirty()) {
        hint->setText(ui::text("请先保存更新后的坐标，再定位。"));
        return;
    }
    emit selected(p, action);
}
void Fleet::refresh() {
    static_cast<ProfileDelegate *>(tree->itemDelegate())->finish();
    QSignalBlocker guard(tree);
    const auto previous = tablePolicy == 2 ? selectedIds() : QSet<int>{};
    const bool keep = dirty();
    {
        const QSignalBlocker guard(recorder);
        const QString current = recorder->currentData().toString();
        recorder->clear();
        recorder->addItem(ui::text("未指定"), QString());
        for (const auto &candidate : store.profiles())
            if (candidate.kind == "NVR")
                recorder->addItem(candidate.name, candidate.name);
        selectRecorder(current);
    }
    tree->clear();
    QMap<QString, QTreeWidgetItem *> groups;
    for (const auto &p : visibleRecords()) {
        const QString key = p.group;
        if (!groups.contains(key)) {
            // Keep the empty key distinct from user groups named "未分组" or "Ungrouped".
            const QString label = key.isEmpty() ? ui::text("未分组") : key;
            auto *top = new QTreeWidgetItem(tree, QStringList{label});
            groups.insert(key, top);
            top->setFlags(top->flags() & ~Qt::ItemIsSelectable);
            top->setExpanded(true);
        }
        auto *row = new QTreeWidgetItem(
            groups[key], QStringList{p.name, p.ip, p.enabled ? p.kind : ui::text("停用"), p.vendor, p.model});
        row->setData(0, Qt::UserRole, p.id);
        row->setFlags(row->flags().setFlag(Qt::ItemIsEditable, tablePolicy != 0));
        row->setToolTip(0, (p.vendor + " " + p.model + " " + p.note).toHtmlEscaped());
        if (id == p.id) {
            tree->setCurrentItem(row, 0, QItemSelectionModel::Select | QItemSelectionModel::Rows);
            if (!keep || editor().toJson() == p.toJson())
                fill(p);
            else
                conflict = record != p.toJson();
        }
    }
    if (previous.contains(id) && selectedId() == id)
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if (previous.contains((*it)->data(0, Qt::UserRole).toInt()))
                (*it)->setSelected(true);
    if (!selectedId() && !keep)
        fill({});
    updateActions();
}

static constexpr double pi = 3.14159265358979323846;
#include "OnlineTiles.h"

static bool validMapPoint(double lon, double lat) {
    return std::abs(lon) <= 180 && std::abs(lat) <= 85.051128;
}
static bool validHome(double lon, double lat, int level) {
    return validMapPoint(lon, lat) && level >= 2 && level <= 20;
}

QPointF Atlas::project(double lat, double lon) {
    return {(lon + 180) / 360, (1 - std::asinh(std::tan(lat * pi / 180)) / pi) / 2};
}
QPointF Atlas::unproject(QPointF p) {
    return {p.x() * 360 - 180, std::atan(std::sinh((1 - 2 * p.y()) * pi)) * 180 / pi};
}
#include "map/MapSources.h"
#include "Language.h"

class TileCanvas final : public QWidget {
  public:
    maps::Catalog catalog;
    int core = 0, style = -1;
    QString root, labels, layerNote;
    QList<Profile> devices;
    int zoom = 3;
    QPointF center = {.5, .5}, last;
    QCache<QString, QPixmap> cache{160};
    std::function<void(Profile)> choose;
    std::function<void(QString)> info;
    int minZoom = 1, maxZoom = 20, nativeZoom = 20, homeZoom = 3;
    QPointF homeCenter{.5, .5};
    bool imagery = true;
    OnlineTiles online;
    int maxLevel() const { return online.active() ? 20 : maxZoom; }
    QSet<int> sparseLevels;
    std::function<void()> changed;
    QCheckBox *zoomControls = nullptr;
    void view(QPointF point, int level) {
        center = point;
        zoom = qBound(minZoom, level, maxLevel());
        clamp();
        limitDetail();
        update();
        if (changed)
            changed();
    }
    void home() {
        QSettings settings;
        bool okX, okY;
        const auto lon = settings.value("map/homeLongitude").toDouble(&okX);
        const auto lat = settings.value("map/homeLatitude").toDouble(&okY);
        const auto level = settings.value("map/homeZoom").toInt();
        if (okX && okY && validHome(lon, lat, level))
            view(Atlas::project(lat, lon), level);
        else
            view(homeCenter, homeZoom);
    }
    void load(int selectedCore, int selectedStyle) {
        core = selectedCore;
        style = selectedStyle;
        const auto layers = catalog.layers(core, style);
        root = layers.base;
        labels = layers.labels;
        layerNote = layers.note;
        const bool customZoom = QSettings().contains("map/zoomControls");
        if (!customZoom)
            zoomControls->setChecked(true);
        setProperty("tileRoot", root);
        sparseLevels.clear();
        cache.clear();
        unavailable.clear();
        lastSummary.clear();
        homeCenter = {.5, .5};
        homeZoom = 3;
        minZoom = 2;
        maxZoom = nativeZoom = 20;
        QDir base(root);
        QList<int> levels;
        if (!root.isEmpty())
            for (int i = 0; i <= 20; ++i)
                if (QFileInfo(base.filePath(QString::number(i))).isDir())
                    levels << i;
        if (!levels.isEmpty()) {
            minZoom = qMin(minZoom, levels.first());
            nativeZoom = levels.last();
        }
        // A single tile in a regional overview produces an isolated square.
        // Detect it by coverage, independent of the region and file extension.
        for (int z : levels) {
            if (z > 8 || z >= nativeZoom)
                break;
            QDirIterator paths(base.filePath(QString::number(z)), {"*.jpg", "*.jpeg", "*.png"}, QDir::Files,
                               QDirIterator::Subdirectories);
            if (paths.hasNext())
                paths.next();
            if (!paths.hasNext())
                sparseLevels.insert(z);
        }
        maxZoom = qMax(world.lastLevel() + 2, qMin(20, nativeZoom + 4));
        const auto ini = catalog.config();
        if (!ini.isEmpty()) {
            QSettings config(ini, QSettings::IniFormat);
            if (!customZoom)
                zoomControls->setChecked(config.value("MapConfig/MapZoomControlShow", 1).toInt() != 0);
            auto parts = config.value("MapConfig/MapCenter").toStringList().join(',').split(',');
            bool xOk, yOk;
            double x = parts.value(0).toDouble(&xOk), y = parts.value(1).toDouble(&yOk);
            if (xOk && yOk && qAbs(x) <= 180 && qAbs(y) <= 85.05112878) {
                homeCenter = Atlas::project(y, x);
                homeZoom = config.value("MapConfig/MapZoom", nativeZoom).toInt();
                return home();
            }
        }
        if (levels.isEmpty())
            return home();
        // A bare XYZ directory may contain only a small, regional subset of the world.
        auto median = [](const QDir &dir, bool folders) {
            QList<int> numbers;
            for (const auto &name :
                 dir.entryList(folders ? QDir::Dirs | QDir::NoDotAndDotDot : QDir::Files, QDir::NoSort)) {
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
    WorldLayer world;
    QCache<QString, bool> unavailable{1536};
    int angleRest = 0, pixelRest = 0;
    QString lastSummary;
    std::function<void(QString, QString)> coverage;
    const QPixmap *imageAt(int z, int x, int y) {
        if (root.isEmpty() || z < 0 || z > nativeZoom)
            return nullptr;
        const QString key = QString("%1/%2/%3").arg(z).arg(x).arg(y);
        if (auto *pix = cache.object(key))
            return pix;
        if (unavailable.contains(key))
            return nullptr;
        auto decode = [&key](const QString &dir) -> QPixmap {
            for (auto ext : {".jpg", ".png", ".jpeg"}) {
                const auto path = QDir(dir).filePath(key + ext);
                if (!QFileInfo(path).isFile())
                    continue;
                QImageReader reader(path);
                reader.setScaledSize({256, 256});
                const auto image = reader.read();
                if (!image.isNull())
                    return QPixmap::fromImage(image);
            }
            return {};
        };
        auto tile = decode(root);
        if (!tile.isNull()) {
            // Compose matching XYZ tiles before parent cropping. Never place a label
            // over a different map, a missing tile, or an unrelated zoom level.
            if (!labels.isEmpty()) {
                const auto names = decode(labels);
                if (!names.isNull()) {
                    QPainter painter(&tile);
                    painter.drawPixmap(0, 0, names);
                }
            }
            cache.insert(key, new QPixmap(std::move(tile)));
            return cache.object(key);
        }
        unavailable.insert(key, new bool(true));
        return nullptr;
    }
    int localLevel(QPointF point, int z) {
        if (root.isEmpty())
            return -1;
        // Accept a finer level too. Sparse XYZ packages sometimes omit intermediate levels.
        for (int level = nativeZoom; level >= qMax(0, z - 4); --level) {
            int side = 1 << level;
            int x = qBound(0, int(point.x() * side), side - 1);
            int y = qBound(0, int(point.y() * side), side - 1);
            if (imageAt(level, x, y))
                return level;
        }
        return -1;
    }
    void limitDetail() {
        if (online.active() || !imagery || zoom <= world.lastLevel() + 2)
            return;
        if (localLevel(center, zoom) >= 0)
            return;
        // A very large magnification of a global overview can turn the whole
        // viewport into a solid color. Keep the requested location visible.
        const int best = localLevel(center, 0);
        zoom = qMin(zoom, qMax(world.lastLevel() + 2, best + 4));
        clamp();
    }
    double scale() const { return 256. * (1 << zoom); }
    QPointF offset() const { return QPointF(width() * .5, height() * .5) - center * scale(); }
    QImage snapshot() {
        // Draw the canvas and its map annotations at native resolution, without
        // baking interactive child widgets (the zoom controls) into an export.
        QImage image(size() * devicePixelRatioF(), QImage::Format_RGB32);
        if (image.isNull())
            return {};
        image.setDevicePixelRatio(devicePixelRatioF());
        image.fill(Qt::black);
        render(&image, {}, {}, QWidget::DrawWindowBackground);
        // Keep the original getBounds information with the image. West > east
        // identifies a view across the date line. Clip repeated worlds to one.
        auto corner = [this](QPointF pixel) {
            auto p = (pixel - offset()) / scale();
            p.rx() -= std::floor(p.x());
            p.ry() = qBound(0., p.y(), 1.);
            return Atlas::unproject(p);
        };
        const auto nw = corner({0, 0}), se = corner({double(width()), double(height())});
        QJsonObject bounds{{"west", width() >= scale() ? -180. : nw.x()},
                           {"east", width() >= scale() ? 180. : se.x()},
                           {"north", nw.y()}, {"south", se.y()}, {"zoom", zoom}};
        image.setText("MapBounds", QString::fromUtf8(QJsonDocument(bounds).toJson(QJsonDocument::Compact)));
        QString credit = online.active() ? online.credit : QString();
        if (imagery && lastSummary.contains("NASA"))
            credit = "NASA Earth Observatory · Blue Marble 2004 / 08";
        if (!credit.isEmpty()) {
            QPainter painter(&image);
            painter.setFont(font());
            const int flags = Qt::AlignRight | Qt::AlignBottom | Qt::TextWrapAnywhere;
            const auto area = painter.boundingRect(rect().adjusted(6, 4, -6, -4), flags, credit);
            painter.fillRect(area.adjusted(-6, -4, 6, 4), QColor(0, 0, 0, 165));
            painter.setPen(Qt::white);
            painter.drawText(rect().adjusted(6, 4, -6, -4), flags, credit);
        }
        return image;
    }
    void adjust(int dz, QPointF mouse) {
        const int level = qBound(minZoom, zoom + dz, maxLevel());
        if (level == zoom)
            return;
        const QPointF focus = (mouse - offset()) / scale();
        const QPointF point = focus - (mouse - QPointF(width() * .5, height() * .5)) / (256. * (1 << level));
        if (!online.active() && imagery && level > zoom && level > world.lastLevel() + 2 &&
            localLevel(point, level) < 0) {
            if (info)
                info("当前位置没有更细的离线影像，可导入该区域的 XYZ 瓦片");
            return;
        }
        view(point, level);
    }
    void clamp() {
        if (center.x() < 0 || center.x() > 1)
            center.setX(center.x() - std::floor(center.x()));
        const double edge = qMin(.5, height() / (2. * scale()));
        center.setY(qBound(edge, center.y(), 1. - edge));
    }
    QPointF marker(const Profile &p) const {
        auto delta = Atlas::project(p.lat, p.lon) - center;
        delta.rx() -= std::round(delta.x());
        return delta * scale() + QPointF(width() * .5, height() * .5);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter g(this);
        g.fillRect(rect(), QColor("#333f4a"));
        const auto off = offset().toPoint();
        const int xmin = int(std::floor(-off.x() / 256.)), ymin = int(std::floor(-off.y() / 256.));
        const int span = 1 << zoom;
        const int worldZ = qMin(world.lastLevel(), zoom);
        const int worldShift = zoom - worldZ;
        const bool globalOnly = sparseLevels.contains(zoom);
        bool anyLocal = false, anyWorld = false, enlarged = false;
        int lowest = zoom;
        if (online.active())
            online.reserveVisible((width() / 256 + 2) * (height() / 256 + 2));
        g.setRenderHint(QPainter::SmoothPixmapTransform, true);
        for (int column = xmin; column <= xmin + width() / 256 + 1; ++column)
            for (int y = ymin; y <= ymin + height() / 256 + 1; ++y) {
                if (y < 0 || y >= span)
                    continue;
                const int x = ((column % span) + span) % span;
                const QRect tile(off + QPoint(column * 256, y * 256), QSize(256, 256));
                if (!rect().intersects(tile))
                    continue;
                if (!imagery) {
                    g.setPen(QColor("#455464"));
                    g.drawRect(tile);
                    g.setPen(QColor("#a6bac9"));
                    g.drawText(tile.adjusted(8, 5, -8, -5), Qt::AlignTop | Qt::AlignLeft,
                               QString("%1/%2/%3").arg(zoom).arg(x).arg(y));
                    continue;
                }
                if (online.active()) {
                    if (const auto *tileImage = online.tile(zoom, x, y)) {
                        g.drawPixmap(tile, *tileImage);
                        continue;
                    }
                }
                const QPixmap *image = nullptr;
                int shift = 0;
                if (!globalOnly && !root.isEmpty()) {
                    for (int z = qMin(nativeZoom, zoom); z >= qMax(0, zoom - 4); --z) {
                        shift = zoom - z;
                        image = imageAt(z, x >> shift, y >> shift);
                        if (image)
                            break;
                    }
                }
                if (image) {
                    anyLocal = true;
                    enlarged |= shift > 0;
                    lowest = qMin(lowest, zoom - shift);
                } else {
                    anyWorld = true;
                    shift = worldShift;
                    image = world.tile(worldZ, x >> shift, y >> shift);
                }
                if (!image)
                    continue;
                const int divisions = 1 << shift;
                if (!shift) {
                    g.drawPixmap(tile, *image);
                } else {
                    // Clip a single continuous parent transform so bilinear interpolation
                    // remains continuous across the edges of adjacent children.
                    const double size = 256. / divisions;
                    const QRectF crop(size * (x % divisions), size * (y % divisions), size, size);
                    const QRectF source = crop.adjusted(-1, -1, 1, 1).intersected(QRectF(0, 0, 256, 256));
                    const QRectF target(QPointF(tile.topLeft()) +
                                            (source.topLeft() - crop.topLeft()) * divisions,
                                        source.size() * divisions);
                    g.save();
                    g.setClipRect(tile);
                    g.drawPixmap(target, *image, source);
                    g.restore();
                }
            }
        const auto title = online.active() ? QString(anyWorld || anyLocal ? "在线加载中" : "在线地图")
                           : !imagery      ? QString("坐标网格")
                           : !anyLocal     ? QString("全球概览")
                           : anyWorld      ? QString("局部＋全球概览")
                           : enlarged      ? QString("本地影像 · 放大")
                                           : QString("本地影像");
        QString explanation;
        if (imagery && anyWorld) {
            explanation = ui::text("全球概览 · NASA Earth Observatory\nBlue Marble 2004 / 08");
            if (!anyLocal && zoom >= world.lastLevel() + 2 && localLevel(center, zoom + 1) < 0)
                explanation += ui::text("\n\n此处缺少更精细的离线影像，可导入当地 XYZ 瓦片。");
        }
        if (imagery && enlarged) {
            if (!explanation.isEmpty())
                explanation += "\n\n";
            explanation += ui::text("局部使用第 %1 级影像放大。").arg(lowest);
        }
        if (online.active())
            explanation = online.credit +
                          (anyLocal || anyWorld ? ui::text("\n正在加载，暂用离线影像补齐。") : QString());
        else if (imagery && !layerNote.isEmpty())
            explanation = ui::text(layerNote) + (explanation.isEmpty() ? QString() : "\n" + explanation);
        if (coverage && lastSummary != title + explanation) {
            lastSummary = title + explanation;
            coverage(ui::text(title), explanation);
        }
        g.setRenderHint(QPainter::Antialiasing);
        for (const auto &p : devices)
            if (p.enabled && p.located) {
                auto px = marker(p);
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
            limitDetail();
            update();
            if (changed)
                changed();
        }
        auto normalized = (e->position() - offset()) / scale();
        normalized.rx() -= std::floor(normalized.x());
        auto pos = Atlas::unproject(normalized);
        if (info)
            info(QString("Z%1    经度 %2    纬度 %3")
                     .arg(zoom)
                     .arg(pos.x(), 0, 'f', 6)
                     .arg(pos.y(), 0, 'f', 6));
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        for (const auto &p : devices)
            if (p.located && QLineF(e->position(), marker(p)).length() < 15) {
                if (choose)
                    choose(p);
                return;
            }
        adjust(1, e->position());
    }
    void wheelEvent(QWheelEvent *e) override {
        // A Mac trackpad emits several tiny deltas and a zero delta at the end of a gesture.
        const bool precise = !e->pixelDelta().isNull();
        const int delta = precise ? e->pixelDelta().y() : e->angleDelta().y();
        if (e->phase() == Qt::ScrollBegin)
            angleRest = pixelRest = 0;
        if (!delta || e->phase() == Qt::ScrollMomentum)
            return;
        int &rest = precise ? pixelRest : angleRest;
        if ((delta < 0) != (rest < 0))
            rest = 0;
        rest += delta;
        const int step = precise ? 64 : 120;
        if (qAbs(rest) >= step) {
            adjust(rest > 0 ? 1 : -1, e->position());
            rest %= step;
        }
        e->accept();
    }
};
Atlas::Atlas(Store &s, bool deferLocal, QWidget *imageView) : pendingLocal(deferLocal) {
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
    auto *photo = imageView ? nav("图 片 地 图", console::Camera) : nullptr;
    auto *local = nav("离 线 地 图", console::Map);
    auto *online = nav("在 线 地 图", console::Network);
    online->setObjectName("mapOnline");
    auto *grid = nav("坐 标 网 格", console::Target);
    local->setObjectName("mapOffline");
    grid->setObjectName("mapGrid");
    positionStatus = new QLabel;
    positionStatus->setObjectName("mapDeviceStatus");
    positionStatus->setTextFormat(Qt::PlainText);
    positionStatus->setFixedWidth(128);
    positionStatus->setWordWrap(true);
    bar->addWidget(positionStatus);
    bar->addStretch();
    auto *showZoom = new QCheckBox("显示缩放按钮");
    showZoom->setObjectName("mapZoomControls");
    showZoom->setChecked(QSettings().value("map/zoomControls", true).toBool());
    bar->addWidget(showZoom);
    connect(showZoom, &QCheckBox::clicked, this, [](bool checked) {
        QSettings().setValue("map/zoomControls", checked);
    });
    auto *devices = new QPushButton("重新加载设备");
    devices->setObjectName("mapReloadDevices");
    bar->addWidget(devices);
    auto *snapshot = new QPushButton("保存地图截图…");
    snapshot->setObjectName("mapSnapshot");
    bar->addWidget(snapshot);
    auto *overview = new QPushButton("全球概览");
    overview->setObjectName("mapOverview");
    bar->addWidget(overview);
    auto *folder = new QPushButton("打开地图目录…");
    folder->setObjectName("mapFolder");
    bar->addWidget(folder);
    canvas = new TileCanvas;
    canvas->zoomControls = showZoom;
    canvas->setMinimumSize(280, 240);
    canvas->setMouseTracking(true);
    canvas->setObjectName("offlineMap");
    row->addWidget(canvas, 1);
    for (int delta : {1, -1}) {
        auto *b = new QPushButton(delta > 0 ? "+" : "−", canvas);
        b->setObjectName(delta > 0 ? "mapPlus" : "mapMinus");
        b->setGeometry(12, delta > 0 ? 12 : 43, 31, 31);
        b->setVisible(showZoom->isChecked());
        connect(showZoom, &QCheckBox::toggled, b, &QWidget::setVisible);
        b->setStyleSheet("QPushButton {background:white;color:#202020;font-size:21px;"
                         "font-weight:bold;border:1px solid #aaa;padding:0;}"
                         "QPushButton:hover {background:#ddd;}");
        connect(b, &QPushButton::clicked, this,
                [this, delta] { canvas->view(canvas->center, canvas->zoom + delta); });
    }
    auto *panel = new QFrame;
    panel->setObjectName("side");
    panel->setFixedWidth(230);
    row->addWidget(panel);
    auto *v = new QVBoxLayout(panel);
    v->setContentsMargins(7, 7, 7, 7);
    v->setSpacing(4);
    auto *form = new QFormLayout;
    form->setVerticalSpacing(4);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    v->addLayout(form);
    auto *lon = new QDoubleSpinBox, *lat = new QDoubleSpinBox;
    for (auto *field : {lon, lat}) {
        const double limit = field == lon ? 180 : 85.051128;
        field->setDecimals(7);
        field->setRange(-limit, limit);
        field->setSingleStep(.001);
        field->setButtonSymbols(QAbstractSpinBox::NoButtons);
    }
    lon->setObjectName("mapLongitude");
    lat->setObjectName("mapLatitude");
    form->addRow("目标经度", lon);
    form->addRow("目标纬度", lat);
    auto *layer = new QLabel;
    layer->setObjectName("mapLayerStatus");
    auto *level = new QSpinBox;
    level->setObjectName("mapZoom");
    level->setKeyboardTracking(false);
    form->addRow("缩放级别", level);
    auto *list = new QComboBox;
    list->setObjectName("mapDevice");
    list->setPlaceholderText("请选择设备");
    list->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    form->addRow("选择设备", list);
    auto *style = new QComboBox;
    style->setObjectName("cboxMapStyle");
    style->addItems({"街道图", "卫星图", "混合图"});
    form->insertRow(2, "地图类型", style);
    auto *engineLabel = new QLabel("地图内核");
    auto *engine = new QComboBox;
    engine->setObjectName("mapCoreChoice");
    engine->setToolTip("切换离线地图目录。在线地图仅使用本次确认的地址。");
    engine->addItem("天地图", maps::Tiandi);
    engine->addItem("谷歌地图", maps::Google);
    engine->addItem("ArcGis", maps::ArcGis);
    const int saved = QSettings().value("map/core", maps::ArcGis).toInt();
    currentCore = maps::supported(saved) ? saved : maps::Tiandi;
    engine->setCurrentIndex(engine->findData(currentCore));
    bar->insertWidget(bar->indexOf(showZoom), engineLabel);
    bar->insertWidget(bar->indexOf(showZoom), engine);
    auto *nearby = new QLineEdit;
    nearby->setObjectName("mapNearestName");
    nearby->setReadOnly(true);
    for (auto *field : {lon, lat})
        connect(field, &QDoubleSpinBox::valueChanged, nearby, &QLineEdit::clear);
    form->addRow("最近设备", nearby);
    auto *go = new QPushButton("定位目标坐标");
    go->setObjectName("mapGo");
    auto *display = new QPushButton("居中显示选择设备");
    display->setObjectName("mapCenter");
    auto *position = new QPushButton("更新本机档案坐标…");
    position->setObjectName("mapUpdatePosition");
    auto *draftPosition = new QPushButton(ui::text("预览坐标报文…"));
    draftPosition->setObjectName("mapPreviewPosition");
    auto *write = new QPushButton("写入设备坐标…");
    write->setObjectName("mapWritePosition");
    auto *open = new QPushButton("查看设备参数");
    open->setObjectName("mapControl");
    auto *feed = new QPushButton("显示选择设备视频");
    feed->setObjectName("mapVideo");
    auto *find = new QPushButton("查找最近设备");
    find->setObjectName("mapNearest");
    auto *reset = new QPushButton("返回地图中心");
    reset->setObjectName("mapHome");
    auto *reload = new QPushButton("重新刷新地图");
    reload->setObjectName("mapRefresh");
    for (auto *b : {go, display, position, draftPosition, write, open, feed, find, reset, reload})
        v->addWidget(b);
    v->addStretch();
    v->addWidget(layer);
    auto *credit = new QLabel;
    credit->setObjectName("mapCoverage");
    credit->setWordWrap(true);
    credit->setTextFormat(Qt::PlainText);
    credit->setStyleSheet("font-size:12px");
    v->addWidget(credit);
    canvas->coverage = [layer, credit, level](const QString &title, const QString &note) {
        // Keep the source visible at the zoom field, even if the attribution
        // is below the fold on a small display.
        const auto hint = ui::english()
                              ? QString("Overview only. Import local XYZ tiles for more detail.")
                              : QString("当前仅有全球概览。查看街道和建筑细节请导入当地 XYZ 瓦片。");
        level->setToolTip(title == ui::text("全球概览") ? hint : title);
        layer->setText(title);
        credit->setText(note);
    };
    auto *failure = new QLabel;
    failure->setObjectName("mapStatus");
    failure->setTextFormat(Qt::PlainText);
    failure->setWordWrap(true);
    failure->hide();
    v->addWidget(failure);
    auto report = [failure](const QString &text) {
        failure->setText(ui::text(text));
        failure->show();
    };
    auto *where = new QLabel;
    where->setWordWrap(true);
    where->setTextFormat(Qt::PlainText);
    v->addWidget(where);
    canvas->info = [where](const QString &text) { where->setText(text); };
    canvas->choose = [this, &s](Profile p) {
        if (Operators::allowed(s.permissions, 1))
            emit selected(p, 0);
    };
    canvas->changed = [=] {
        QSignalBlocker guard(level);
        level->setRange(canvas->minZoom, canvas->maxLevel());
        level->setValue(canvas->zoom);
        auto point = unproject(canvas->center);
        lon->setValue(point.x());
        lat->setValue(point.y());
        nearby->clear();
    };
    if (imageView) {
        photo->setObjectName("mapImage");
        row->addWidget(imageView, 1);
        imageView->hide();
        connect(photo, &QToolButton::toggled, this, [=](bool selected) {
            if (selected)
                canvas->online.stop();
            for (QWidget *control : QList<QWidget *>{canvas, panel, positionStatus, engineLabel, engine,
                                                     showZoom, devices, snapshot, overview, folder})
                control->setVisible(!selected);
            imageView->setVisible(selected);
        });
    }
    auto updateStyle = [=] {
        const QSignalBlocker guard(style);
        const bool custom = !canvas->catalog.package && !canvas->catalog.root.isEmpty();
        const bool network = canvas->online.active();
        style->setEnabled(canvas->imagery && !network && !custom && !canvas->root.isEmpty());
        style->setPlaceholderText(ui::text(!canvas->imagery    ? "坐标网格"
                                           : network || custom ? "自定义 XYZ"
                                                               : "全球概览"));
        style->setCurrentIndex(style->isEnabled() ? canvas->style : -1);
        layer->setToolTip(network ? QString() : canvas->root);
    };
    loadSources = [=](bool preserveView) {
        // An approved online source is independent of the offline folder preference.
        // Do not restart requests or expose a new location to it on a settings change.
        if (canvas->online.active())
            return;
        const int before = currentCore;
        if (!preserveView) {
            pendingLocal = false;
            canvas->catalog = maps::local();
            if (!QSettings().contains("map/core"))
                currentCore = canvas->catalog.initialCore();
        }
        int type = canvas->style;
        if (canvas->core != currentCore || type < 0)
            type = maps::defaultStyle(currentCore);
        const auto center = canvas->center;
        const auto zoom = canvas->zoom;
        canvas->load(currentCore, type);
        if (preserveView)
            canvas->view(center, zoom);
        updateStyle();
        if (before != currentCore)
            emit mapCoreChanged(currentCore);
    };
    connect(this, &Atlas::mapCoreChanged, engine, [engine](int core) {
        const QSignalBlocker guard(engine);
        engine->setCurrentIndex(engine->findData(core));
    });
    connect(engine, &QComboBox::currentIndexChanged, this, [=](int index) {
        if (index >= 0)
            setMapCore(engine->itemData(index).toInt());
    });
    connect(style, &QComboBox::currentIndexChanged, this, [=](int index) {
        if (index < 0 || !style->isEnabled() || canvas->online.active())
            return;
        canvas->style = index;
        loadSources(true);
    });
    auto showLayer = [=](bool images, bool useNetwork = false) {
        if (!useNetwork) {
            canvas->online.stop();
            if (!pendingLocal && canvas->core != currentCore)
                loadSources(true);
        }
        where->clear();
        failure->hide();
        canvas->imagery = images;
        canvas->zoom = qMin(canvas->zoom, canvas->maxLevel());
        canvas->lastSummary.clear();
        canvas->limitDetail();
        canvas->changed();
        updateStyle();
        (useNetwork ? online : images ? local : grid)->setChecked(true);
        canvas->update();
    };
    canvas->online.changed = [this] { canvas->update(); };
    canvas->online.failed = [showLayer, failure] {
        showLayer(true);
        failure->setText("在线地图加载失败，已切回离线地图。请检查网络、图源授权和缩放范围。");
        failure->show();
    };
    connect(online, &QToolButton::clicked, this, [=] {
        if (canvas->online.configure(this))
            showLayer(true, true);
        else
            (canvas->online.active() ? online : canvas->imagery ? local : grid)->setChecked(true);
    });
    connect(local, &QToolButton::clicked, this, [showLayer] { showLayer(true); });
    connect(overview, &QPushButton::clicked, this, [this, showLayer] {
        showLayer(true);
        canvas->view(canvas->center, 3);
    });
    connect(grid, &QToolButton::clicked, this, [showLayer] { showLayer(false); });
    connect(go, &QPushButton::clicked, this,
            [=] { canvas->view(project(lat->value(), lon->value()), level->value()); });
    connect(level, &QSpinBox::valueChanged, this, [go] { go->click(); });
    connect(reset, &QPushButton::clicked, this, [this] { canvas->home(); });
    connect(reload, &QPushButton::clicked, this, [this, showLayer] {
        if (canvas->online.active()) {
            canvas->online.refresh();
            canvas->update();
            return;
        }
        loadSources(false);
        showLayer(true);
    });
    connect(snapshot, &QPushButton::clicked, this, [this, report] {
        const auto image = canvas->snapshot();
        if (image.isNull())
            return report("无法获取当前地图图像。");
        QFileDialog dialog(this, "保存地图截图", "2.jpg", "地图图片 (*.jpg *.jpeg *.png)");
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix("jpg");
        if (dialog.exec() != QDialog::Accepted)
            return;
        const auto file = dialog.selectedFiles().value(0);
        const auto ext = QFileInfo(file).suffix().toLower();
        if (ext != "jpg" && ext != "jpeg" && ext != "png")
            return report("请选择 JPEG 或 PNG 格式。");
        QSaveFile output(file);
        if (!output.open(QIODevice::WriteOnly) ||
            !image.save(&output, ext == "png" ? "PNG" : "JPEG", ext == "png" ? -1 : 95) ||
            !output.commit())
            return report("地图截图保存失败，请检查目标目录和可用空间。");
        report("已保存地图截图。");
    });
    auto centerDevice = [this, list] {
        int i = list->currentIndex();
        if (i >= 0 && i < canvas->devices.size() && canvas->devices[i].located)
            locate(canvas->devices[i]);
    };
    connect(list, &QComboBox::activated, this, centerDevice);
    connect(display, &QPushButton::clicked, this, centerDevice);
    updateButtons = [=, &s] {
        const int index = list->currentIndex();
        const bool valid = index >= 0 && index < canvas->devices.size();
        const bool edit = Operators::allowed(s.permissions, 3);
        display->setEnabled(valid && canvas->devices[index].located);
        open->setEnabled(valid && Operators::allowed(s.permissions, 1));
        feed->setEnabled(valid && Operators::allowed(s.permissions, 0));
        position->setEnabled(valid && edit && devices->isEnabled());
        position->setToolTip(edit ? "将上方目标经纬度保存到所选设备的本机档案，不写入设备。"
                                  : "修改档案需要系统配置权限。");
        const bool paired = valid && edit && canvas->devices[index].ip == positionHost &&
                            canvas->devices[index].data == positionPort;
        write->setEnabled(paired && !positionPending && devices->isEnabled());
        write->setToolTip(!edit ? "需要系统配置权限。"
                          : !paired ? "请登录所选设备并联动连接档案中的数据端口。"
                          : positionPending ? "正在等待设备上报。"
                                            : "将目标经纬度发送到当前已登录设备，本机档案保持不变。");
    };
    connect(list, &QComboBox::currentIndexChanged, this, updateButtons);
    auto updateList = [=, &s] {
        auto id = list->currentData();
        const QSignalBlocker guard(list);
        canvas->devices.clear();
        list->clear();
        int located = 0;
        for (const auto &p : s.profiles())
            if (p.enabled && p.validate().isEmpty()) {
                canvas->devices << p;
                list->addItem(p.located ? p.name : p.name + ui::text("（未定位）"), p.id);
                located += p.located;
            }
        list->setCurrentIndex(list->findData(id));
        updateButtons();
        nearby->clear();
        find->setEnabled(located > 0);
        canvas->update();
        return located;
    };
    connect(&s, &Store::devicesChanged, this, updateList);
    updateList();
    connect(devices, &QPushButton::clicked, this, [=] {
        devices->setEnabled(false);
        // Refresh before accepting the next search. Only the button cooldown
        // should be delayed, otherwise it erases the new nearest-device result.
        const int located = updateList();
        report(list->count()
                   ? ui::text("已加载 %1 台设备，其中 %2 台已定位。").arg(list->count()).arg(located)
                   : QString("没有可用的设备档案。"));
        QTimer::singleShot(200, this, [=] {
            devices->setEnabled(true);
            updateButtons();
        });
    });
    auto editPosition = [this](double x, double y, tofu::LocationOptions &draft, bool remote) {
        QDialog dialog(this);
        dialog.setObjectName("mapPositionEditor");
        dialog.setWindowTitle(ui::text(remote ? "核对附加字段" : "坐标报文预览 · 不向设备发送"));
        auto *form = new QFormLayout(&dialog);
        auto *north = new QLineEdit;
        north->setObjectName("mapNorthOffset");
        north->setPlaceholderText(ui::text("可选，−180 至 180，最多两位小数"));
        auto *height = new QLineEdit;
        height->setObjectName("mapInstallationHeight");
        height->setPlaceholderText(ui::text("可选，最多一位小数"));
        auto *clock = new QCheckBox(ui::text("附带本机时间及时区"));
        clock->setObjectName("mapClock");
        auto *packet = new QPlainTextEdit;
        packet->setObjectName("mapPositionPacket");
        packet->setReadOnly(true);
        packet->setMinimumSize(340, 190);
        form->addRow(ui::text("北偏角"), north);
        form->addRow(ui::text("安装高度"), height);
        form->addRow("", clock);
        form->addRow("0x20", packet);
        auto *footer = new QDialogButtonBox(QDialogButtonBox::Cancel);
        auto *proceed =
            remote ? footer->addButton(ui::text("继续核对"), QDialogButtonBox::AcceptRole) : nullptr;
        if (proceed)
            proceed->setObjectName("mapOptionsNext");
        footer->button(QDialogButtonBox::Cancel)->setText(ui::text(remote ? "取消" : "关闭"));
        form->addRow(footer);
        connect(footer, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(footer, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        auto update = [=, &draft] {
            auto read = [](QLineEdit *field, int decimals, std::optional<double> &out) {
                const auto s = field->text().trimmed();
                out.reset();
                if (s.isEmpty())
                    return true;
                bool ok = false;
                const double value = s.toDouble(&ok);
                if (!ok || !QRegularExpression(QString("\\A[+-]?[0-9]+(?:\\.[0-9]{1,%1})?\\z").arg(decimals))
                                .match(s)
                                .hasMatch())
                    return false;
                out = value;
                return true;
            };
            draft.syncClock = clock->isChecked();
            const bool valid = read(north, 2, draft.north) && read(height, 1, draft.height) && draft.valid();
            if (proceed)
                proceed->setEnabled(valid);
            packet->setPlainText(valid ? QString::fromUtf8(QJsonDocument(draft.message(x, y)).toJson())
                                       : ui::text("请核对北偏角、高度和小数位数"));
        };
        for (auto *edit : {north, height})
            connect(edit, &QLineEdit::textChanged, &dialog, update);
        connect(clock, &QCheckBox::toggled, &dialog, update);
        update();
        return dialog.exec() == QDialog::Accepted;
    };
    connect(draftPosition, &QPushButton::clicked, this, [=] {
        tofu::LocationOptions draft;
        editPosition(lon->value(), lat->value(), draft, false);
    });
    auto setLocation = [=, &s](bool remote) {
        const int index = list->currentIndex();
        if (index < 0 || index >= canvas->devices.size() || !Operators::allowed(s.permissions, 3))
            return;
        auto p = canvas->devices.at(index);
        const auto epoch = positionEpoch;
        auto intendedDevice = [this, p, epoch] {
            return positionHost == p.ip && positionPort == p.data && positionEpoch == epoch && !positionPending;
        };
        if (remote && !intendedDevice())
            return;
        const double x = lon->value(), y = lat->value();
        if (!lon->hasAcceptableInput() || !lat->hasAcceptableInput() || !validMapPoint(x, y))
            return report("请检查目标经纬度。");
        if (!remote && p.located && p.lon == x && p.lat == y)
            return report("本机档案坐标未改变。");
        auto coordinates = [](double x, double y) {
            return QString("经度 %1，纬度 %2").arg(x, 0, 'f', 7).arg(y, 0, 'f', 7);
        };
        tofu::LocationOptions extra;
        QString summary = QString("设备 %1（%2）\n本机档案  %3\n目标位置  %4")
                              .arg(p.name, p.ip, p.located ? coordinates(p.lon, p.lat) : QString("未定位"),
                                   coordinates(x, y));
        for (int step = 0; step < (remote ? 2 : 1); ++step) {
            const QString title = !remote ? "更新本机档案坐标" : step ? "确认写入设备坐标" : "核对写入设备";
            const QString hint = !remote ? "仅修改本机档案，不向设备发送坐标。"
                                 : step ? "将立即向设备发送一次。设备上报相同值也无法证明已永久保存。"
                                        : QString("数据端口 %1。此操作可能改变设备位置，本机档案保持不变。").arg(p.data);
            QMessageBox confirm(remote ? QMessageBox::Warning : QMessageBox::Question, title,
                                summary + "\n\n" + hint, QMessageBox::Save | QMessageBox::Cancel, this);
            confirm.setTextFormat(Qt::PlainText);
            confirm.setDefaultButton(QMessageBox::Cancel);
            confirm.button(QMessageBox::Save)->setText(!remote ? "保存到本机" : step ? "发送一次" : "继续核对");
            confirm.button(QMessageBox::Cancel)->setText("取消");
            if (remote && step == 0 && s.permissions == 127) {
                auto *extras = new QCheckBox(ui::text("附加北偏角、高度或校时…"));
                extras->setObjectName("mapWriteExtras");
                confirm.setCheckBox(extras);
            }
            if (confirm.exec() != QMessageBox::Save)
                return;
            if (confirm.checkBox() && confirm.checkBox()->isChecked()) {
                if (!editPosition(x, y, extra, true))
                    return;
                if (extra.north)
                    summary += "\n" + ui::text("北偏角") + "  " + QString::number(*extra.north, 'f', 2);
                if (extra.height)
                    summary += "\n" + ui::text("安装高度") + "  " + QString::number(*extra.height, 'f', 1);
                if (extra.syncClock)
                    summary += "\n" + ui::text("将以发送时的本机时间和时区校时");
            }
            // The nested event loop may have changed either session, the selection or the profile.
            const auto current = s.profiles();
            if ((!extra.empty() && s.permissions != 127) || !Operators::allowed(s.permissions, 3) ||
                list->currentData().toInt() != p.id || (remote && !intendedDevice()) || lon->value() != x ||
                lat->value() != y ||
                std::none_of(current.cbegin(), current.cend(), [&p](const Profile &other) {
                    return p.id == other.id && p.toJson() == other.toJson();
                })) {
                updateList();
                return report("设备、档案、坐标或会话已变化，请重新核对。");
            }
        }
        if (remote)
            return emit positionRequested(p.ip, p.data, x, y, extra);
        p.lon = x;
        p.lat = y;
        p.located = true;
        if (!s.save(p))
            return report("无法保存坐标，请检查本机设备档案。");
        canvas->view(project(y, x), canvas->zoom);
        report("坐标已保存到本机档案。");
    };
    connect(position, &QPushButton::clicked, this, [setLocation] { setLocation(false); });
    connect(write, &QPushButton::clicked, this, [setLocation] { setLocation(true); });
    connect(find, &QPushButton::clicked, this, [=] {
        double best = -2;
        int index = -1;
        double y = lat->value() * pi / 180;
        for (int i = 0; i < canvas->devices.size(); ++i) {
            const auto &p = canvas->devices[i];
            if (!p.located)
                continue;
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
    connect(open, &QPushButton::clicked, this, [this, list] {
        const int i = list->currentIndex();
        if (i >= 0 && i < canvas->devices.size())
            emit selected(canvas->devices[i], 0);
    });
    connect(feed, &QPushButton::clicked, this, [this, list, &s] {
        const int i = list->currentIndex();
        if (i < 0 || i >= canvas->devices.size())
            return;
#ifdef Q_OS_WIN
        maps::showPreview(this, s, canvas->devices[i]);
#else
        emit selected(canvas->devices[i], 2);
#endif
    });
    connect(folder, &QPushButton::clicked, this, [this, &s, showLayer] {
        auto dir = QFileDialog::getExistingDirectory(this, "选择安装目录、地图内核目录或 XYZ 瓦片目录");
        if (dir.isEmpty())
            return;
        const auto selected = maps::inspect(dir);
        if (selected.root.isEmpty()) {
            QMessageBox::warning(this, "离线地图", "没有找到 z/x/y 格式的本地瓦片目录。");
            return;
        }
        canvas->online.stop();
        QSettings().setValue("map/path", selected.root);
        const bool changed = selected.selectedCore && currentCore != selected.selectedCore;
        if (selected.selectedCore) {
            currentCore = selected.selectedCore;
            QSettings().setValue("map/core", currentCore);
        }
        canvas->core = currentCore;
        canvas->style = selected.selectedStyle;
        loadSources(false);
        if (changed)
            emit mapCoreChanged(currentCore);
        showLayer(true);
        s.log("地图", "选择本地瓦片目录");
    });
    // A saved network share or a protected Documents folder may pause directory
    // enumeration. Do not access that folder while the monitor is starting.
    if (pendingLocal)
        canvas->load(currentCore, maps::defaultStyle(currentCore));
    else
        loadSources(false);
    showLayer(true);
}

void Atlas::setMapCore(int core) {
    if (!maps::supported(core))
        return;
    QSettings().setValue("map/core", core);
    if (currentCore == core)
        return;
    currentCore = core;
    if (!pendingLocal)
        loadSources(true);
    emit mapCoreChanged(core);
}

void Atlas::setPositionSession(const QString &ip, int port) {
    ++positionEpoch;
    positionHost = ip;
    positionPort = port;
    positionPending = false;
    if (!ip.isEmpty())
        positionStatus->clear();
    updateButtons();
}

void Atlas::positionResult(const QString &ip, int port, const QString &text, bool pending) {
    if (ip.isEmpty() || ip != positionHost || port != positionPort)
        return;
    positionPending = pending;
    positionStatus->setText(QString("%1:%2\n%3").arg(ip).arg(port).arg(text));
    updateButtons();
}

void Atlas::loadLocalOnce() {
    if (!pendingLocal)
        return;
    loadSources(false);
    canvas->update();
}

void Atlas::setHome(double longitude, double latitude, int level) {
    if (!validHome(longitude, latitude, level))
        return;
    QSettings settings;
    settings.setValue("map/homeLongitude", longitude);
    settings.setValue("map/homeLatitude", latitude);
    settings.setValue("map/homeZoom", level);
    canvas->home();
}

void Atlas::resetHome() {
    loadLocalOnce();
    QSettings settings;
    settings.remove("map/homeLongitude");
    settings.remove("map/homeLatitude");
    settings.remove("map/homeZoom");
    canvas->home();
}

void Atlas::showLocation(double longitude, double latitude, int zoom) {
    loadLocalOnce();
    canvas->view(project(latitude, longitude), zoom);
}

void Atlas::enableImageView(bool enabled) {
    if (auto *photo = findChild<QToolButton *>("mapImage")) {
        if (!enabled && photo->isChecked())
            findChild<QToolButton *>("mapOffline")->click();
        photo->setVisible(enabled);
        photo->setEnabled(enabled);
    }
}

void Atlas::locate(const Profile &p) {
    loadLocalOnce();
    if (auto *photo = findChild<QToolButton *>("mapImage"); photo && photo->isChecked())
        findChild<QToolButton *>("mapOffline")->click();
    auto *list = findChild<QComboBox *>("mapDevice");
    if (list)
        list->setCurrentIndex(list->findData(p.id));
    canvas->view(project(p.lat, p.lon), 14);
}
