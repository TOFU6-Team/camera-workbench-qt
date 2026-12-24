#include "desk/Language.h"
#include "MediaReview.h"
#include <QtWidgets>
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <algorithm>

namespace media {
namespace {
bool drawReport(QPagedPaintDevice &device, const QStringList &paths) {
    QPainter painter(&device);
    if (!painter.isActive() || paths.isEmpty())
        return false;
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for (int n = 0; n < paths.size(); ++n) {
        if (n && !device.newPage())
            return false;
        QImageReader reader(paths[n]);
        const auto size = reader.size();
        if (size.isEmpty() || qint64(size.width()) * size.height() > 200000000)
            return false;
        reader.setAutoTransform(true);
        if (qMax(size.width(), size.height()) > 2400)
            reader.setScaledSize(size.scaled(2400, 2400, Qt::KeepAspectRatio));
        const auto image = reader.read();
        if (image.isNull())
            return false;
        const QFileInfo file(paths[n]);
        const int w = device.width(), h = device.height(), pad = w / 22;
        QFont font = painter.font();
        font.setPixelSize(w / 30);
        painter.setFont(font);
        painter.setPen(QColor("#203849"));
        painter.drawText(QRect(pad, pad, w - 2 * pad, pad), Qt::AlignLeft, "TOFU6 指挥系统 · 图片报告");
        font.setPixelSize(w / 50);
        painter.setFont(font);
        painter.drawText(QRect(pad, 2 * pad, w - 2 * pad, pad), Qt::AlignLeft,
                         painter.fontMetrics().elidedText(file.fileName(), Qt::ElideMiddle, w - 2 * pad));
        painter.drawText(QRect(pad, h - 2 * pad, w - 2 * pad, pad), Qt::AlignLeft,
                         "文件修改时间  " + file.lastModified().toString("yyyy-MM-dd HH:mm:ss"));
        painter.drawText(QRect(pad, h - 2 * pad, w - 2 * pad, pad), Qt::AlignRight,
                         QString("%1 / %2").arg(n + 1).arg(paths.size()));
        const QRect area(pad, 3 * pad, w - 2 * pad, h - 6 * pad);
        QRect target(QPoint(), image.size().scaled(area.size(), Qt::KeepAspectRatio));
        target.moveCenter(area.center());
        painter.drawImage(target, image);
    }
    return painter.end();
}
} // namespace

bool Review::photosOnly() const {
    return kind->currentData().toInt() == 2 || kind->currentData().toInt() == 4;
}

QStringList Review::checkedFiles(bool all) const {
    QStringList paths;
    for (int row = 0; row < files->rowCount(); ++row) {
        auto *item = files->item(row, 0);
        if (item && (all || item->checkState() == Qt::Checked))
            paths << item->data(Qt::UserRole).toString();
    }
    if (!all && paths.isEmpty() && !location.isEmpty())
        paths << location;
    return paths;
}

void Review::syncMediaActions() {
    const bool images = photosOnly() && !video;
    const bool selected = !checkedFiles().isEmpty();
    const bool listed = files->currentRow() >= 0;
    save->setEnabled(selected && !exporting);
    remove->setEnabled(selected && !exporting && (listed || location.isEmpty()));
    clearList->setEnabled(!exporting && std::any_of(listedFiles.cbegin(), listedFiles.cend(),
                                                    [](const ListedFile &entry) { return entry.bulk; }));
    pdf->setVisible(images);
    print->setVisible(images);
    pdf->setEnabled(selected);
    print->setEnabled(selected);
    speed->setVisible(images);
    speedLabel->setVisible(images);
    rate->setVisible(!images);
    const bool manual = files->rowCount() && !slides.isActive();
    prev->setEnabled(manual && files->currentRow() != 0);
    next->setEnabled(manual && files->currentRow() + 1 < files->rowCount());
    prev->setToolTip(ui::text(images ? "上一张" : "上一个"));
    next->setToolTip(ui::text(images ? "下一张" : "下一个"));
    prev->setAccessibleName(prev->toolTip());
    next->setAccessibleName(next->toolTip());
    progress->setRange(0, images ? qMax(0, files->rowCount() - 1) : 10000);
    progress->setEnabled(images ? files->rowCount() > 1 : duration > 0);
    toggle->setEnabled(images ? files->rowCount() > 0 : video);
    toggle->setText((slides.isActive() || channel.active()) ? "暂停" : "播放");
    updateTime();
}

void Review::report(bool toPrinter) {
    const auto paths = checkedFiles();
    if (paths.isEmpty() || !photosOnly())
        return;
    slides.stop();
    syncMediaActions();
    if (toPrinter) {
        QPrinter printer(QPrinter::HighResolution);
        printer.setDocName("TOFU6 图片报告");
        QPrintPreviewDialog preview(&printer, this);
        preview.setWindowTitle("图片报告打印预览");
        connect(&preview, &QPrintPreviewDialog::paintRequested, this, [this, paths](QPrinter *p) {
            if (!drawReport(*p, paths))
                notice->setText("打印预览失败，请检查图片");
        });
        preview.exec();
        return;
    }
    auto destination =
        QFileDialog::getSaveFileName(this, "保存图片报告", "TOFU6-图片报告.pdf", "PDF (*.pdf)");
    if (destination.isEmpty())
        return;
    if (!destination.endsWith(".pdf", Qt::CaseInsensitive))
        destination += ".pdf";
    QSaveFile output(destination);
    bool ok = output.open(QIODevice::WriteOnly);
    if (ok) {
        QPdfWriter writer(&output);
        writer.setResolution(180);
        writer.setTitle("TOFU6 图片报告");
        ok = drawReport(writer, paths);
    }
    notice->setText(ok && output.commit() ? QString("已保存 %1 页图片报告").arg(paths.size())
                                          : QString("报告失败，请检查图片或目录"));
}

void Review::moveToBin(bool all) {
    if (exporting)
        return;
    const auto candidates = checkedFiles(all);
    QHash<QString, ListedFile> items;
    int alarms = 0;
    for (const auto &path : candidates) {
        const auto file = listedFiles.constFind(path);
        if (file == listedFiles.cend() || (all && !file->bulk))
            continue;
        items.insert(path, *file);
        alarms += file->alarm;
    }
    if (items.isEmpty()) {
        notice->setText(ui::text("没有可批量移除的文件。其他文件请单独选择后删除。"));
        return;
    }
    slides.stop();
    syncMediaActions();
    const auto details = ui::text("存储文件 %1 个，报警文件 %2 个，跳过未识别的文件 %3 个。")
                             .arg(items.size() - alarms)
                             .arg(alarms)
                             .arg(candidates.size() - items.size());
    QMessageBox prompt(QMessageBox::Question, all ? "清空当前查询" : "删除所选文件",
                       details + "\n" +
                           ui::text("移入各自目录下的 .tofu6-trash "
                                    "文件夹？正在录像或已变化的文件会跳过。右键列表可撤销本次操作。"),
                       QMessageBox::Yes | QMessageBox::Cancel, this);
    prompt.button(QMessageBox::Yes)->setText("移入回收站");
    prompt.button(QMessageBox::Cancel)->setText("取消");
    prompt.setDefaultButton(QMessageBox::Cancel);
    if (prompt.exec() != QMessageBox::Yes)
        return;
    QList<QPair<QString, QString>> currentBatch;
    for (auto it = items.cbegin(); it != items.cend(); ++it) {
        const auto &item = it.key();
        const auto &entry = it.value();
        const QFileInfo file(item);
        if (!file.isFile() || file.isSymLink() || file.isJunction() ||
            file.canonicalFilePath() != entry.canonical || file.size() != entry.size ||
            file.lastModified().toMSecsSinceEpoch() != entry.modified || (recording && recording(item)))
            continue;
        const auto bin = QFileInfo(entry.canonical).dir().filePath(".tofu6-trash");
        if (QFileInfo(bin).isSymLink() || QFileInfo(bin).isJunction() || !QDir().mkpath(bin))
            continue;
        if (item == location)
            clearMedia();
        const auto destination =
            QDir(bin).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + "-" + file.fileName());
        if (QFile::rename(entry.canonical, destination))
            currentBatch.append(qMakePair(destination, entry.canonical));
    }
    refresh();
    notice->setText(ui::text("移入回收站 %1 / %2 个").arg(currentBatch.size()).arg(items.size()));
    if (!currentBatch.isEmpty())
        moved = std::move(currentBatch);
}

void Review::restore() {
    int restored = 0;
    for (int i = int(moved.size()) - 1; i >= 0; --i) {
        const auto &pair = moved.at(i);
        const QFileInfo source(pair.first), destination(pair.second);
        if (source.isFile() && !source.isSymLink() && !source.isJunction() &&
            source.canonicalFilePath() == pair.first && !destination.exists() && !destination.isSymLink() &&
            !destination.isJunction() && QFile::rename(pair.first, pair.second)) {
            moved.removeAt(i);
            ++restored;
        }
    }
    refresh();
    notice->setText(QString("已恢复 %1 个，未恢复 %2 个").arg(restored).arg(moved.size()));
}
} // namespace media
