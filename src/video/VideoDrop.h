#pragma once

#include <QMimeData>
#include <QTreeWidget>

namespace media {
// Camera rows use the configured preference. Their Windows stream rows
// explicitly select the main or substream of the same stored profile.
enum DeviceTreeItem { CameraRow = QTreeWidgetItem::UserType, MainStreamRow, SubStreamRow };
inline int treeStream(const QTreeWidgetItem *row) {
    if (!row)
        return -1;
    return row->type() == MainStreamRow ? 0 : row->type() == SubStreamRow ? 1 : -1;
}

// Never interpret external MIME text or deserialize a supplied profile. The
// selected camera or stream in the application's own tree supplies the ID.
inline qint64 droppedProfile(const QWidget *page, QObject *source, const QMimeData *mime, int *stream = nullptr) {
    auto *tree = qobject_cast<QTreeWidget *>(source);
    if (!tree || tree->window() != page->window() || tree->objectName() != "deviceTree" || !mime ||
        !mime->hasFormat("application/x-qabstractitemmodeldatalist"))
        return 0;
    auto *item = tree->currentItem();
    if (!item || !item->isSelected() || item->isDisabled() ||
        (item->childCount() && item->type() != CameraRow))
        return 0;
    const auto id = item->data(0, Qt::UserRole).toLongLong();
    const int choice = treeStream(item);
    if (choice >= 0 && (!item->parent() || item->parent()->type() != CameraRow ||
                        item->parent()->data(0, Qt::UserRole).toLongLong() != id))
        return 0;
    if (stream)
        *stream = choice;
    return id > 0 ? id : 0;
}
} // namespace media
