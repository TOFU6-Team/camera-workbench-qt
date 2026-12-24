#pragma once

#include <QMimeData>
#include <QTreeWidget>

namespace media {
// Never interpret external MIME text or deserialize a supplied profile. The
// selected leaf of the application's own tree is the source of the stored id.
inline qint64 droppedProfile(const QWidget *page, QObject *source, const QMimeData *mime) {
    auto *tree = qobject_cast<QTreeWidget *>(source);
    if (!tree || tree->window() != page->window() || tree->objectName() != "deviceTree" || !mime ||
        !mime->hasFormat("application/x-qabstractitemmodeldatalist"))
        return 0;
    auto *item = tree->currentItem();
    if (!item || !item->isSelected() || item->isDisabled() || item->childCount())
        return 0;
    const auto id = item->data(0, Qt::UserRole).toLongLong();
    return id > 0 ? id : 0;
}
} // namespace media
