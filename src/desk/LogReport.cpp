#include "LogReport.h"
#include <QSqlError>
#include <QSqlRecord>
#include <QtGui>
#include <array>

bool LogReport::pdf(const QString &file, QSqlQuery query, const Columns &fields) {
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    {
        QPdfWriter writer(&out);
        writer.setResolution(144);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setPageOrientation(QPageLayout::Landscape);
        writer.setPageMargins({13, 12, 13, 12}, QPageLayout::Millimeter);
        writer.setTitle("TOFU6指挥系统 · " + fields.name);
        if (!render(writer, std::move(query), fields))
            return false;
    }
    return out.commit();
}

// Identical pagination for the PDF and the native print dialog. Each row is
// laid out before painting, including the continuation of a very long note.
bool LogReport::render(QPagedPaintDevice &device, QSqlQuery query, const Columns &fields) {
    if (!query.isActive() || device.width() <= 0 || device.height() <= 0)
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
    if (n < 5 || n > 8 || query.record().count() < n)
        return false;
    // The first five columns stay compatible with device and user exports.
    std::array<int, 9> columns{0, 74, 279, 390, 543, 1100};
    if (n == 6)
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
    auto header = [&]() {
        if (page && !device.newPage())
            return false;
        ++page;
        painter.resetTransform();
        painter.scale(scale, scale);
        painter.setPen(QColor("#1e3749"));
        font(23, true);
        painter.drawText(QRect(0, 0, 750, 42), Qt::AlignVCenter, "TOFU6指挥系统   /   " + fields.name);
        font(13);
        painter.drawText(QRect(650, 0, 450, 42), Qt::AlignVCenter | Qt::AlignRight, "导出时间   " + created);
        painter.fillRect(0, 50, 1100, 32, QColor("#286385"));
        painter.setPen(Qt::white);
        font(14, true);
        for (int i = 0; i < n; ++i)
            painter.drawText(QRect(columns[i] + 7, 50, columns[i + 1] - columns[i] - 14, 32),
                             Qt::AlignVCenter, titles[i]);
        painter.setPen(QColor("#466074"));
        font(13);
        painter.drawLine(0, height - 33, 1100, height - 33);
        painter.drawText(QRect(0, height - 30, 1100, 29), Qt::AlignRight | Qt::AlignVCenter,
                         QString("第 %1 页").arg(page));
        y = 82;
        return true;
    };
    if (!header())
        return false;
    int count = 0;
    while (query.next()) {
        ++count;
        font(14);
        const QFontMetricsF fm(painter.font(), &device);
        const int step = qMax(21, qCeil(fm.height()) + 2);
        std::array<QStringList, 8> lines;
        int total = 1;
        for (int i = 0; i < n; i++) {
            for (auto paragraph : query.value(i).toString().split('\n')) {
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
            if (count % 2 == 0)
                painter.fillRect(0, y, 1100, rowHeight, QColor("#eef4f8"));
            painter.setPen(QColor("#1e3243"));
            font(14);
            for (int i = 0; i < n; ++i)
                for (int j = 0; j < take; ++j) {
                    auto text = lines[i].value(offset + j);
                    if (offset && !i && !j)
                        text = QString("续 %1").arg(query.value(0).toString());
                    painter.drawText(
                        QRect(columns[i] + 7, y + 5 + j * step, columns[i + 1] - columns[i] - 14, step),
                        Qt::AlignVCenter | Qt::TextSingleLine, text);
                }
            y += rowHeight;
            offset += take;
        }
    }
    if (!count)
        painter.drawText(QRect(0, 98, 1100, 40), Qt::AlignCenter, "当前筛选范围内无记录");
    return painter.end() && !query.lastError().isValid();
}
