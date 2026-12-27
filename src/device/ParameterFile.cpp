#include "ParameterFile.h"
#include "DeviceSettings.h"
#include "DeviceWire.h"
#include "desk/Language.h"
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <limits>

namespace ParameterFile {
using namespace CameraWire;
namespace {
constexpr auto format = "TOFU6.DeviceParameters";
constexpr int maxBytes = 65536;
const QMap<int, QString> names{
    {0x0B0D, "tracking"}, {0x0B11, "motion"},   {0x0B20, "display"}, {0x0B21, "fusion"},
    {0x0B23, "lostFollow"}, {0x0B27, "osd"},   {0x0B34, "custom"},  {0x0B40, "digitalZoom"},
    {0x0B42, "resetPosition"}, {0x0B44, "wiper"}, {0x0D08, "serial"}, {0x0E0E, "video"}};

QString label(const Field &f, int n) {
    return f.choices.contains(n) ? ui::text(f.choices.value(n)) + " (" + QString::number(n) + ")"
                                 : QString::number(n);
}
} // namespace

bool applicable(int code, const QByteArray &current, const QList<int> &values) {
    if (!names.contains(code) || current.isEmpty())
        return false;
    // 'current' comes only from the session's validated replies, never from a file.
    auto setting = decode(code, current, 0);
    if (!setting.writable() || setting.fields.size() != values.size())
        return false;
    if (code == 0x0E0E && values.at(1) != setting.fields.at(1).value &&
        !QList<int>{4096, 2048, 1536, 1024, 512}.contains(values.at(1)))
        return false;
    for (int i = 0; i < values.size(); ++i)
        setting.fields[i].value = values.at(i);
    return setting.writable() && !pack(code, current, values).isEmpty();
}

Groups snapshot(const Readings &cache) {
    Groups out;
    for (auto code : names.keys()) {
        const auto current = cache.value(code);
        const auto setting = decode(code, current, 0);
        QList<int> values;
        for (const auto &f : setting.fields)
            values << f.value;
        if (applicable(code, current, values))
            out.insert(code, values);
    }
    return out;
}

bool save(const QString &path, const Groups &groups) {
    if (groups.isEmpty())
        return false;
    QJsonObject items;
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        if (!names.contains(it.key()) || it.value().isEmpty())
            return false;
        QJsonArray a;
        for (int n : it.value())
            a.append(n);
        items.insert(names.value(it.key()), a);
    }
    const QJsonObject file{{"format", format}, {"schemaVersion", 1},
                           {"savedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                           {"groups", items}};
    const auto bytes = QJsonDocument(file).toJson();
    QSaveFile output(path);
    return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit();
}

Groups load(const QString &path) {
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > maxBytes)
        return {};
    const auto bytes = input.read(maxBytes + 1);
    if (bytes.size() > maxBytes || input.error() != QFile::NoError)
        return {};
    const auto file = QJsonDocument::fromJson(bytes).object();
    if (file.value("format").toString() != format || file.value("schemaVersion").toInt() != 1)
        return {};
    const auto items = file.value("groups").toObject();
    Groups groups;
    for (auto it = items.constBegin(); it != items.constEnd(); ++it) {
        const auto code = names.key(it.key());
        const auto a = it.value().toArray();
        if (!code || a.isEmpty() || a.size() > 10)
            return {};
        QList<int> values;
        for (const auto v : a) {
            const auto n = v.toInteger(std::numeric_limits<qint64>::min());
            if (n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max())
                return {};
            values << int(n);
        }
        groups.insert(code, values);
    }
    return groups;
}

Groups select(QWidget *parent, const Readings &cache, const Groups &groups, bool saving) {
    const bool en = ui::english();
    QDialog dialog(parent);
    dialog.setObjectName("deviceParameterSelection");
    dialog.setWindowTitle(saving ? (en ? "Save parameter groups" : "保存参数组")
                                 : (en ? "Compare parameter groups" : "对比参数组"));
    const auto area = dialog.screen()->availableGeometry().size();
    dialog.resize(qMin(640, area.width() - 38), qMin(440, area.height() - 56));
    auto *layout = new QVBoxLayout(&dialog);
    auto *help = new QLabel(saving
        ? (en ? "Save the last device readings. Edits and account details are excluded."
              : "保存已读取的设备值，不含尚未提交的编辑和账号信息。")
        : (en ? "Replace drafts with the selected changes. Confirm each group separately to write it."
              : "所选差异将替换原有草稿。载入不会写设备，请逐组确认修改并核对读回。"));
    help->setWordWrap(true);
    layout->addWidget(help);
    auto *all = new QCheckBox(en ? "Select all available groups" : "全选可用组");
    all->setObjectName("deviceParameterSelectAll");
    layout->addWidget(all);
    auto *tree = new QTreeWidget;
    tree->setObjectName("deviceParameterDiff");
    QStringList headers{en ? "Group / field" : "参数组 / 字段", en ? "Device" : "设备读数"};
    if (!saving)
        headers << (en ? "File" : "文件值");
    tree->setHeaderLabels(headers);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->setAlternatingRowColors(true);
    layout->addWidget(tree, 1);
    const auto real = snapshot(cache);
    QList<QTreeWidgetItem *> selectable;
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        const auto code = it.key();
        auto *row = new QTreeWidgetItem(tree);
        row->setData(0, Qt::UserRole, code);
        row->setText(0, hex(code, 4) + "   " + ui::text(commandName(code)));
        if (!applicable(code, cache.value(code), it.value())) {
            row->setText(1, !cache.contains(code) ? (en ? "Read first" : "尚未读取")
                                                  : (en ? "Incompatible" : "不兼容"));
            row->setDisabled(true);
            continue;
        }
        const auto current = decode(code, cache.value(code), 0);
        const bool changed = real.value(code) != it.value();
        for (int i = 0; i < current.fields.size(); ++i) {
            const auto &f = current.fields.at(i);
            const auto n = it.value().at(i);
            auto *field = new QTreeWidgetItem(row, {ui::text(f.title), label(f, f.value)});
            if (!saving) {
                field->setText(2, label(f, n));
                if (n != f.value) {
                    auto font = field->font(2);
                    font.setBold(true);
                    field->setFont(2, font);
                }
            }
        }
        if (saving || changed) {
            row->setCheckState(0, saving ? Qt::Checked : Qt::Unchecked);
            row->setExpanded(!saving);
            selectable << row;
        } else
            row->setText(1, en ? "Unchanged" : "一致");
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(saving ? (en ? "Save as…" : "另存为…") : (en ? "Stage selected" : "载入所选组"));
    buttons->button(QDialogButtonBox::Cancel)->setText(en ? "Cancel" : "取消");
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto update = [&] {
        int checked = 0;
        for (auto *row : selectable)
            checked += row->checkState(0) == Qt::Checked;
        ok->setEnabled(checked > 0);
        all->setEnabled(!selectable.isEmpty());
        all->setChecked(checked > 0 && checked == selectable.size());
    };
    QObject::connect(tree, &QTreeWidget::itemChanged, &dialog, update);
    QObject::connect(all, &QCheckBox::clicked, &dialog, [&](bool yes) {
        for (auto *row : selectable)
            row->setCheckState(0, yes ? Qt::Checked : Qt::Unchecked);
    });
    update();
    Groups result;
    if (dialog.exec() == QDialog::Accepted)
        for (auto *row : selectable) {
            const int code = row->data(0, Qt::UserRole).toInt();
            if (row->checkState(0) == Qt::Checked)
                result.insert(code, groups.value(code));
        }
    return result;
}
} // namespace ParameterFile
