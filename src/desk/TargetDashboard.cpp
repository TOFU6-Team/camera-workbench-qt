#include "TargetDashboard.h"
#include "TargetSheet.h"
#include "Language.h"
#include <QHelpEvent>
#include <QPainter>
#include <QSettings>
#include <QToolTip>
#include <algorithm>
#include <numeric>

namespace desk {
namespace {
const QColor panel("#393f48"), light("#edf3fa"), muted("#bccad7"), blue("#57bee3"), gold("#f8b353");
const std::array<QColor, 4> colors{blue, QColor("#50c4a0"), gold, QColor("#e58282")};
constexpr int left = Qt::AlignVCenter | Qt::AlignLeft;
constexpr int right = Qt::AlignVCenter | Qt::AlignRight;
QString hourLabel(int hour) {
    return QString("%1:00").arg(hour, 2, 10, QLatin1Char('0'));
}
QFont dateFont(QFont font) {
    font.setPixelSize(11);
    return font;
}
} // namespace

bool TargetDashboard::enabled() {
#ifdef Q_OS_WIN
    return QSettings().value("desktop/dashboard", true).toBool();
#else
    return QSettings().value("desktop/dashboard", false).toBool();
#endif
}

void TargetDashboard::Data::setRange(const QString &from, const QString &until, bool compare) {
    // The chronological journal filters put the query date second in comparison mode.
    comparison.label = compare ? from : QString();
    query.label = compare || from == until ? until : from + " – " + until;
}

void TargetDashboard::Data::add(int hour, int id, qint64 count, bool comparisonDay) {
    if (hour < 0 || hour >= 24 || id < 161 || id > 164 || count < 0)
        return;
    auto &series = comparisonDay ? comparison : query;
    series.received = true;
    series.hours[hour] += count;
    if (!comparisonDay)
        classes[id - 161] += count;
}

TargetDashboard::TargetDashboard(QWidget *parent) : QWidget(parent) {
    setObjectName("targetDashboard");
    setAccessibleName(ui::text("目标统计仪表盘"));
    // At the narrowest width the first chart still needs one full date range
    // below its title. The workbench can scroll on smaller screens.
    const QFontMetrics dates(dateFont(font()));
    setMinimumSize(3 * qMax(150, dates.horizontalAdvance("0000-00-00 – 0000-00-00") + 20), 388);
}

void TargetDashboard::display(const Data &data) {
    stats = data;
    QStringList totals;
    for (int i = 0; i < 4; ++i) {
        names[i] = QString::number(i + 161) + " " + targetName(i);
        totals << names[i] + " × " + QString::number(stats.classes[i]);
    }
    setAccessibleDescription(stats.query.label + "  " + totals.join("  "));
    update();
}

QImage TargetDashboard::report(const Data &data) {
    TargetDashboard dashboard;
    dashboard.resize(1100, 625);
    dashboard.display(data);
    QImage image(dashboard.size() * 2, QImage::Format_RGB32);
    image.setDevicePixelRatio(2);
    image.fill(QColor("#444b55"));
    dashboard.render(&image);
    return image;
}

bool TargetDashboard::event(QEvent *event) {
    if (event->type() == QEvent::ToolTip && !trend.isEmpty()) {
        auto *help = static_cast<QHelpEvent *>(event);
        if (trend.contains(help->pos())) {
            const int hour = qBound(0, qRound(23 * (help->pos().x() - trend.x()) / trend.width()), 23);
            auto text = hourLabel(hour);
            for (const auto *series : {&stats.query, &stats.comparison})
                if (!series->label.isEmpty())
                    text += "\n" + series->label + "   " + QString::number(series->hours[hour]);
            QToolTip::showText(help->globalPos(), text, this);
            return true;
        }
    }
    return QWidget::event(event);
}

void TargetDashboard::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(light);
    const auto total = std::accumulate(stats.classes.begin(), stats.classes.end(), qint64(0));
    const bool split = !stats.comparison.label.isEmpty();
    const int pad = 6, header = height() < 475 ? 58 : 72;
    const int column = qMin(width() / 3, 500);
    const QRect bars(0, header + pad, column, height() - header - pad);
    const int x = column + pad, w = width() - x;
    const QRect pie(x, bars.y(), w, (bars.height() - pad) / 2);
    const QRect lines(x, pie.bottom() + pad + 1, w, height() - pie.bottom() - pad - 1);
    for (auto r : {bars, pie, lines})
        p.fillRect(r, panel);

    const QFont base = p.font();
    QFont bold = base;
    bold.setWeight(QFont::DemiBold);
    bold.setPixelSize(header / 3);
    const int tile = (width() + pad) / 5;
    for (int i = 0; i <= 4; ++i) {
        const QRect cell(i * tile, 0, (i == 4 ? width() - i * tile : tile - pad), header);
        p.fillRect(cell, panel);
        const QColor color = i ? colors[i - 1] : light;
        p.fillRect(cell.left(), 0, 4, header, color);
        p.setPen(light);
        const auto label = i ? names[i - 1] : ui::text("合计");
        p.drawText(cell.adjusted(14, 4, -7, -header / 2), left,
                   p.fontMetrics().elidedText(label, Qt::ElideRight, cell.width() - 21));
        p.setFont(bold);
        p.setPen(color);
        const auto count = QString::number(i ? stats.classes[i - 1] : total);
        if (p.fontMetrics().horizontalAdvance(count) > cell.width() - 21)
            p.setFont(base);
        p.drawText(cell.adjusted(14, header / 2 - 4, -7, -3), left, count);
        p.setFont(base);
    }

    const auto metrics = p.fontMetrics();
    const int dateWidth = metrics.horizontalAdvance(stats.query.label);
    // Give a long translated heading and its dates separate lines if needed.
    auto headerDetail = [&](const QRect &r, const QString &name, int detailWidth) {
        const auto label = ui::text(name);
        const bool stacked = metrics.horizontalAdvance(label) + detailWidth + 32 > r.width();
        const QRect title(r.x() + 10, r.y(), r.width() - 20, stacked ? 20 : 30);
        p.setPen(light);
        p.drawText(title, left, label);
        return title.translated(0, stacked ? title.height() : 0);
    };
    auto dateHeader = [&](const QRect &r, const QString &name) {
        const auto area = headerDetail(r, name, dateWidth);
        if (dateWidth > area.width())
            p.setFont(dateFont(base));
        p.setPen(muted);
        p.drawText(area, right, stats.query.label);
        p.setFont(base);
        return area.bottom() + 1 - r.top();
    };
    const int barHeader = dateHeader(bars, "小时分布");
    const int pieHeader = dateHeader(pie, "类别占比");
    const int legendWidth = dateWidth + 18 + (split ? metrics.horizontalAdvance(stats.comparison.label) + 33 : 0);
    const auto legendArea = headerDetail(lines, "小时趋势", legendWidth);

    const auto &hours = stats.query.hours;
    const auto &other = stats.comparison.hours;
    const auto peak = qMax<qint64>(1, *std::max_element(hours.begin(), hours.end()));
    const qreal row = (bars.height() - barHeader - 7.) / 24;
    QFont small = base;
    small.setPixelSize(qBound(10, int(row - 1), 13));
    p.setFont(small);
    const int countWidth = p.fontMetrics().horizontalAdvance(QString::number(peak)) + 18;
    for (int h = 0; h < 24; ++h) {
        const qreal y = bars.top() + barHeader + h * row;
        p.setPen(muted);
        p.drawText(QRectF(11, y - 2, 46, row + 4), left, hourLabel(h));
        QRectF bar(58, y + row * .25, column - 65 - countWidth, row * .5);
        p.fillRect(bar, QColor("#434c57"));
        if (hours[h]) {
            bar.setWidth(qMax(1., bar.width() * hours[h] / peak));
            p.fillRect(bar, blue);
        }
        p.setPen(light);
        p.drawText(QRectF(column - countWidth, y - 2, countWidth - 12, row + 4), right,
                   QString::number(hours[h]));
    }
    p.setFont(base);

    const int diameter = qMin(pie.height() - pieHeader - 10, w / 3);
    const QRect disk(x + (w * 2 / 5 - diameter) / 2, pie.y() + pieHeader, diameter, diameter);
    int angle = 90 * 16;
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#505b69"));
    p.drawEllipse(disk);
    for (int i = 0; i < 4; ++i) {
        const double share = total ? double(stats.classes[i]) / total : 0.;
        const int arc = -qRound(360 * 16 * share);
        p.setPen(Qt::NoPen);
        p.setBrush(colors[i]);
        p.drawPie(disk, angle, arc);
        angle += arc;
        const int rowHeight = (pie.height() - pieHeader - 6) / 4;
        QRect label(x + w * 2 / 5 + 12, pie.top() + pieHeader + i * rowHeight, w * 3 / 5 - 34, rowHeight);
        p.fillRect(label.x(), label.center().y() - 4, 9, 9, colors[i]);
        p.setPen(light);
        p.drawText(label.adjusted(18, 0, -70, 0), left,
                   p.fontMetrics().elidedText(names[i], Qt::ElideRight, label.width() - 88));
        p.drawText(label, right, total ? QString::number(100 * share, 'f', 1) + "%" : "—");
    }
    if (!total) {
        p.setPen(light);
        p.drawText(disk, Qt::AlignCenter, ui::text(stats.query.received ? "合计为零" : "暂无统计"));
    }

    const auto limit = qMax(peak, *std::max_element(other.begin(), other.end()));
    const int margin = p.fontMetrics().horizontalAdvance(QString::number(limit)) + 23;
    trend = QRectF(lines.adjusted(margin, legendArea.bottom() - lines.top() + 12, -22, -27));
    for (int tick = 0; tick <= 4; ++tick) {
        const qreal y = trend.bottom() - tick * trend.height() / 4;
        p.setPen(QColor("#515e6b"));
        p.drawLine(QPointF(trend.left(), y), QPointF(trend.right(), y));
        if (tick == 0 || tick == 4 || limit % 4 == 0) {
            p.setPen(muted);
            p.drawText(QRectF(x + 4, y - 10, margin - 12, 20), right,
                       QString::number(qRound64(double(limit) * tick / 4)));
        }
    }
    auto hourX = [&](int h) { return trend.left() + h * trend.width() / 23; };
    for (int h : {0, 3, 6, 9, 12, 15, 18, 21, 23})
        p.drawText(QRectF(hourX(h) - 20, trend.bottom() + 3, 40, 20), Qt::AlignCenter, QString::number(h));
    int legend = legendArea.right() + 1;
    auto plot = [&](const Series &series, QColor color, bool dotted) {
        legend -= p.fontMetrics().horizontalAdvance(series.label);
        p.setPen(light);
        p.drawText(QRect(legend, legendArea.y(), width() - legend, legendArea.height()), left, series.label);
        p.fillRect(legend - 15, legendArea.center().y() - 4, 9, 9, color);
        legend -= 33;
        if (!series.received)
            return;
        QPolygonF points;
        for (int h = 0; h < 24; ++h)
            points << QPointF(hourX(h), trend.bottom() - trend.height() * series.hours[h] / limit);
        p.setPen(QPen(color, 2, dotted ? Qt::DashLine : Qt::SolidLine));
        p.drawPolyline(points);
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        for (const auto &pos : points)
            p.drawEllipse(pos, 2.4, 2.4);
    };
    if (split)
        plot(stats.comparison, gold, true);
    plot(stats.query, blue, false);
}
} // namespace desk
