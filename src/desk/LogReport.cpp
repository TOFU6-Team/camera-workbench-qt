#include "LogReport.h"
#include <QSqlError>
#include <QSqlRecord>
#include <QtGui>
#include <array>

QString LogReport::Columns::value(const QSqlQuery &query, int column) const {
    if (!originalLog)
        return query.value(column).toString();
    // Keep the actual diary ID. The local database has no separate remarks field.
    switch (column) {
    case 0:
        return query.value(0).toString();
    case 1:
        return query.value(1).toString().left(19);
    case 2:
        return query.value(7).toString();
    case 3:
        return QString::number(query.value(5).toInt());
    case 4:
        return query.value(6).toString();
    case 5:
        return query.value(4).toString();
    default:
        return {};
    }
}

bool LogReport::pdf(const QString &file, QSqlQuery query, const Columns &fields) {
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    {
        QPdfWriter writer(&out);
        writer.setResolution(fields.originalLog ? 96 : 144);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setPageOrientation(QPageLayout::Landscape);
        writer.setPageMargins(fields.originalLog ? QMarginsF(10, 12, 10, 12) : QMarginsF(13, 12, 13, 12),
                              QPageLayout::Millimeter);
        writer.setTitle(fields.originalLog || fields.targetSheet || !fields.tableWidths.isEmpty()
                            ? fields.name
                            : "TOFU6指挥系统 · " + fields.name);
        if (!render(writer, std::move(query), fields))
            return false;
    }
    return out.commit();
}

// Identical pagination for the PDF and the native print dialog. Each row is
// laid out before painting, including the continuation of a very long note.
bool LogReport::render(QPagedPaintDevice &device, QSqlQuery query, const Columns &fields,
                       const QList<QStringList> *snapshot) {
    if ((!snapshot && !query.isActive()) || device.width() <= 0 || device.height() <= 0)
        return false;
    QPainter painter(&device);
    if (!painter.isActive())
        return false;
    const qreal scale = device.width() / 1100.;
    const int height = int(device.height() / scale);
    const int bottom = height - 44;
    if (height < 240)
        return false;
    const auto &titles = fields.titles;
    const int n = titles.size();
    const bool deviceTable = !fields.tableWidths.isEmpty();
    if (n < 5 || n > (deviceTable ? 16 : 8) || (deviceTable && fields.tableWidths.size() != n) ||
        (fields.originalLog && n != 7) ||
        (!snapshot && query.record().count() < (fields.originalLog ? 8 : n)))
        return false;
    // The first five columns stay compatible with device and user exports.
    std::array<int, 17> columns{0, 74, 279, 390, 543, 1100};
    if (deviceTable) {
        int total = 0, used = 0;
        for (const int width : fields.tableWidths) {
            if (width < 1 || width > 1000)
                return false;
            total += width;
        }
        for (int i = 0; i < n; ++i) {
            used += fields.tableWidths[i];
            columns[i + 1] = used * 1100 / total;
            if (columns[i + 1] - columns[i] < 20)
                return false;
        }
    } else if (fields.targetSheet)
        columns = {0, 267, 434, 601, 767, 934, 1100};
    else if (fields.originalLog)
        columns = {0, 64, 235, 363, 470, 577, 1004, 1100};
    else if (n == 6)
        columns = {0, 74, 279, 390, 543, 984, 1100};
    else if (n == 7)
        columns = {0, 74, 279, 390, 543, 884, 990, 1100};
    else if (n == 8)
        columns = {0, 65, 245, 343, 480, 791, 887, 986, 1100};
    const auto created = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");
    int y = 0, page = 0;
    auto font = [&](int px, bool strong = false) {
        QFont f;
        f.setPixelSize(px);
        f.setBold(strong);
        painter.setFont(f);
    };
    auto header = [&](bool table = true) {
        if (page && !device.newPage())
            return false;
        ++page;
        painter.resetTransform();
        painter.scale(scale, scale);
        if (fields.originalLog || fields.targetSheet || !fields.tableWidths.isEmpty()) {
            painter.setPen(Qt::black);
            font(18, true);
            painter.drawText(QRect(0, 0, 1100, 46), Qt::AlignCenter, fields.name);
            if (table)
                painter.fillRect(0, 50, 1100, (fields.targetSheet || deviceTable) ? 44 : 32,
                                 QColor("#d3d3d3"));
        } else {
            painter.setPen(QColor("#1e3749"));
            font(23, true);
            painter.drawText(QRect(0, 0, 750, 42), Qt::AlignVCenter, "TOFU6指挥系统   /   " + fields.name);
            font(13);
            painter.drawText(QRect(650, 0, 450, 42), Qt::AlignVCenter | Qt::AlignRight,
                             "导出时间   " + created);
            if (table)
                painter.fillRect(0, 50, 1100, 32, QColor("#286385"));
            painter.setPen(Qt::white);
        }
        font(14, true);
        for (int i = 0; table && i < n; ++i) {
            const int flags = (fields.targetSheet || deviceTable)
                                  ? int(Qt::AlignCenter) | int(Qt::TextWrapAnywhere)
                              : fields.originalLog ? Qt::AlignCenter
                                                   : Qt::AlignVCenter;
            painter.drawText(QRect(columns[i] + 7, 50, columns[i + 1] - columns[i] - 14,
                                   (fields.targetSheet || deviceTable) ? 44 : 32),
                             flags, titles[i]);
        }
        painter.setPen(QColor("#466074"));
        font(13);
        painter.drawLine(0, height - 33, 1100, height - 33);
        painter.drawText(QRect(0, height - 30, 1100, 29), Qt::AlignRight | Qt::AlignVCenter,
                         QString("第 %1 页").arg(page));
        y = fields.targetSheet || deviceTable ? 94 : 82;
        return true;
    };
    if (!header())
        return false;
    int count = 0;
    while (snapshot ? count < snapshot->size() : query.next()) {
        if (fields.collect && !snapshot)
            fields.collect(query);
        const auto cell = [&](int column) {
            return snapshot ? snapshot->at(count - 1).value(column) : fields.value(query, column);
        };
        ++count;
        font(14);
        const QFontMetricsF fm(painter.font(), &device);
        const int step = qMax(21, qCeil(fm.height()) + 2);
        std::array<QStringList, 16> lines;
        int total = 1;
        for (int i = 0; i < n; i++) {
            for (auto paragraph : cell(i).split('\n')) {
                if (paragraph.isEmpty()) {
                    lines[i].append(QString{});
                    continue;
                }
                QTextLayout layout(paragraph, painter.font(), &device);
                QTextOption options;
                options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
                layout.setTextOption(options);
                layout.beginLayout();
                while (true) {
                    QTextLine line = layout.createLine();
                    if (!line.isValid())
                        break;
                    line.setLineWidth(columns[i + 1] - columns[i] - 14);
                    lines[i].append(paragraph.mid(line.textStart(), line.textLength()));
                }
                layout.endLayout();
            }
            total = qMax(total, int(lines[i].size()));
        }
        for (int offset = 0; offset < total;) {
            int left = total - offset;
            if (bottom - y < step + 10 ||
                (offset == 0 && left * step + 10 <= bottom - 82 && left * step + 10 > bottom - y))
                if (!header())
                    return false;
            const int take = qMin(left, (bottom - y - 10) / step);
            if (take <= 0)
                return false;
            const int rowHeight = take * step + 10;
            if (fields.originalLog || fields.targetSheet || !fields.tableWidths.isEmpty()) {
                painter.setPen(QColor("#737373"));
                for (int i = 0; i < n; ++i)
                    painter.drawRect(QRect(columns[i], y, columns[i + 1] - columns[i], rowHeight));
            } else if (count % 2 == 0)
                painter.fillRect(0, y, 1100, rowHeight, QColor("#eef4f8"));
            painter.setPen(fields.originalLog ? QColor(Qt::black) : QColor("#1e3243"));
            font(14);
            for (int i = 0; i < n; ++i)
                for (int j = 0; j < take; ++j) {
                    auto text = lines[i].value(offset + j);
                    if (offset && !i && !j)
                        text = QString("续 %1").arg(cell(0));
                    painter.drawText(
                        QRect(columns[i] + 7, y + 5 + j * step, columns[i + 1] - columns[i] - 14, step),
                        (fields.originalLog || fields.targetSheet || !fields.tableWidths.isEmpty()
                             ? Qt::AlignCenter
                             : Qt::AlignVCenter) |
                            Qt::TextSingleLine,
                        text);
                }
            y += rowHeight;
            offset += take;
        }
    }
    if (fields.expectedRows >= 0 && fields.expectedRows != count)
        return false;
    if (!count)
        painter.drawText(QRect(0, 98, 1100, 40), Qt::AlignCenter, "当前筛选范围内无记录");
    else if (fields.appendix && (snapshot || !query.lastError().isValid())) {
        const auto figure = fields.appendix();
        if (figure.isNull() || !header(false))
            return false;
        const auto size = figure.size().scaled(1100, bottom - 50, Qt::KeepAspectRatio);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRect(QPoint((1100 - size.width()) / 2, 50), size), figure);
    }
    return painter.end() && (snapshot || !query.lastError().isValid());
}
