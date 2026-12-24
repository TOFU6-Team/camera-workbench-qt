#include "WorldLayer.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>
#include <cmath>

WorldLayer::WorldLayer() {
    const QDir bin(QCoreApplication::applicationDirPath());
    QString filename = bin.absoluteFilePath("earth.mbtiles");
#ifdef Q_OS_MACOS
    const auto bundled = bin.absoluteFilePath("../Resources/earth.mbtiles");
    if (QFileInfo::exists(bundled))
        filename = bundled;
#endif
    if (!QFileInfo(filename).isFile())
        return;
    db = QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString());
    db.setDatabaseName(filename);
    db.setConnectOptions("QSQLITE_OPEN_READONLY");
    if (!db.open())
        return;
    QSqlQuery q(db);
    if (q.exec("SELECT max(zoom_level) FROM tiles WHERE zoom_level IN (5,6)") && q.next())
        highest = qMax(highest, q.value(0).toInt());
}

WorldLayer::~WorldLayer() {
    if (!db.isValid())
        return;
    auto name = db.connectionName();
    db.close();
    db = {};
    QSqlDatabase::removeDatabase(name);
}

const QPixmap *WorldLayer::tile(int level, int column, int row) {
    const quint64 key = (quint64(level) << 32) | (quint64(column) << 16) | quint64(row);
    if (!cache.contains(key)) {
        QImage image;
        if (level > 4 && db.isOpen()) {
            QSqlQuery q(db);
            q.prepare("SELECT tile_data FROM tiles WHERE zoom_level=? AND tile_column=? AND tile_row=?");
            q.addBindValue(level);
            q.addBindValue(column);
            q.addBindValue((1 << level) - 1 - row); // MBTiles uses a south-origin row.
            if (q.exec() && q.next())
                image = QImage::fromData(q.value(0).toByteArray(), "JPEG");
        }
        if (image.size() != QSize(256, 256))
            image = render(level, column, row);
        if (image.isNull())
            return nullptr;
        cache.insert(key, new QPixmap(QPixmap::fromImage(image)));
    }
    return cache.object(key);
}

QImage WorldLayer::render(int level, int column, int row) {
    if (overview.isNull())
        overview.load(":/map/blue-marble-200408.jpg");
    if (overview.isNull())
        return {};
    // Each row has a different latitude span. Compute both edges in the
    // equirectangular source, keeping adjacent tiles on identical boundaries.
    constexpr double pi = 3.14159265358979323846;
    const int side = 1 << level;
    const auto sourceY = [&](int y) {
        const double v = (row + y / 256.) / side;
        return overview.height() * (.5 - std::atan(std::sinh(pi * (1. - 2. * v))) / pi);
    };
    const double width = double(overview.width()) / side;
    QImage result(256, 256, QImage::Format_RGB32);
    result.fill(QColor("#17385a"));
    QPainter painter(&result);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    auto top = sourceY(0);
    for (int y = 0; y < 256; y++) {
        auto bottom = sourceY(y + 1);
        painter.drawImage(QRectF(0, y, 256, 1), overview, QRectF(width * column, top, width, bottom - top));
        top = bottom;
    }
    return result;
}
