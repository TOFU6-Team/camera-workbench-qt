// Standalone C++17 utility, linked only to Qt 6 Core, Gui and Sql.
// earth_tiles overview21600x10800.jpg earth.mbtiles
#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QFile>
#include <QtCore/QTemporaryFile>
#include <QtGui/QImageReader>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQuery>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

namespace {
constexpr int side = 256;
constexpr double pi = 3.14159265358979323846;
constexpr auto sha = "05d984f723776f3d44fc473cc3d9eb67a48c425e82a56d7133e3761b2e231e86";

QImage load(const QString &name) {
    QFile input(name);
    if (!input.open(QIODevice::ReadOnly) || input.size() > 32000000)
        qFatal("Cannot read the expected NASA JPEG");
    QBuffer bytes;
    bytes.setData(input.readAll());
    if (QCryptographicHash::hash(bytes.data(), QCryptographicHash::Sha256).toHex() != sha)
        qFatal("Unexpected SHA-256, expected %s", sha);
    bytes.open(QIODevice::ReadOnly);
    QImageReader decoder(&bytes, "jpeg");
    if (decoder.size() != QSize(21600, 10800))
        qFatal("Unexpected dimensions");
    // Restrict the exception to this exact, already authenticated in-memory input.
    const int previous = QImageReader::allocationLimit();
    QImageReader::setAllocationLimit(1024);
    QImage earth = decoder.read();
    QImageReader::setAllocationLimit(previous);
    if (earth.isNull())
        qFatal("JPEG decode failed: %s", qPrintable(decoder.errorString()));
    return std::move(earth).convertToFormat(QImage::Format_RGB32);
}

// Inverse spherical Mercator. Source coordinates denote pixel edges, measured
// eastward from 180 W and southward from 90 N across the equirectangular image.
double sourceY(double v, int height) {
    return height * (0.5 - std::atan(std::sinh(pi * (1 - 2 * v))) / pi);
}

struct Sample {
    int index, weight;
};
using Filter = std::vector<Sample>;

// Average overlapping source pixels on minification. When magnifying at high
// latitudes use linear interpolation between pixel centers instead.
Filter filter(double left, double right, double center, int size) {
    Filter out;
    int previous = 0;
    if (right - left < 1) {
        left = center - 0.5;
        right = center + 0.5;
    }
    for (int i = int(std::floor(left)); i < right; ++i) {
        const int cumulative = int(std::lround(256 * (std::min(i + 1., right) - left) / (right - left)));
        if (cumulative > previous)
            out.push_back({std::clamp(i, 0, size - 1), cumulative - previous});
        previous = cumulative;
    }
    return out;
}

std::vector<QByteArray> tiles(const QImage &earth, int zoom) {
    const int count = 1 << zoom, width = count * side;
    std::vector<Filter> x(width), y(width);
    for (int i = 0; i < width; ++i) {
        const double u = double(i) / width, v = double(i + 1) / width;
        x[i] = filter(u * earth.width(), v * earth.width(), (u + v) * earth.width() / 2, earth.width());
        y[i] = filter(sourceY(u, earth.height()), sourceY(v, earth.height()),
                      sourceY((u + v) / 2, earth.height()), earth.height());
    }
    std::vector<QByteArray> encoded(count * count);
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency(), 1u, 10u); ++i)
        pool.emplace_back([&] {
            QImage tile(side, side, QImage::Format_RGB32);
            for (;;) {
                const int id = next++;
                if (id >= count * count)
                    break;
                const int x0 = id % count * side, y0 = id / count * side;
                for (int row = 0; row < side; ++row) {
                    auto *dest = reinterpret_cast<QRgb *>(tile.scanLine(row));
                    for (int col = 0; col < side; ++col) {
                        int r = 32768, g = 32768, b = 32768;
                        for (auto sy : y[y0 + row]) {
                            const auto *line = reinterpret_cast<const QRgb *>(earth.constScanLine(sy.index));
                            for (auto sx : x[x0 + col]) {
                                const QRgb p = line[sx.index];
                                const int w = sy.weight * sx.weight;
                                r += w * qRed(p);
                                g += w * qGreen(p);
                                b += w * qBlue(p);
                            }
                        }
                        dest[col] = qRgb(r >> 16, g >> 16, b >> 16);
                    }
                }
                QBuffer buffer(&encoded[id]);
                if (!buffer.open(QIODevice::WriteOnly) || !tile.save(&buffer, "JPEG", 90))
                    qFatal("JPEG encoding failed");
            }
        });
    for (auto &worker : pool)
        worker.join();
    return encoded;
}

void build(const QImage &earth, const QString &file) {
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE");
    db.setDatabaseName(file);
    if (!db.open() || !db.transaction())
        qFatal("SQLite: %s", qPrintable(db.lastError().text()));
    QSqlQuery q(db);
    auto check = [&](bool ok) {
        if (!ok)
            qFatal("SQL: %s", qPrintable(q.lastError().text()));
    };
    check(q.exec("CREATE TABLE metadata(name TEXT PRIMARY KEY, value TEXT)"));
    check(q.exec("INSERT INTO metadata VALUES "
                 "('name','Blue Marble, August 2004'),('format','jpg'),('scheme','tms'),"
                 "('type','baselayer'),('version','1.0'),('minzoom','5'),('maxzoom','6'),"
                 "('bounds','-180,-85.0511287798066,180,85.0511287798066'),('center','0,0,5'),"
                 "('description','NASA Blue Marble Next Generation with topography and bathymetry'),"
                 "('attribution','NASA Earth Observatory / Blue Marble Next Generation')"));
    check(q.exec("CREATE TABLE tiles(zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER,"
                 "tile_data BLOB NOT NULL, PRIMARY KEY(zoom_level,tile_column,tile_row))"));
    check(q.prepare("INSERT INTO tiles VALUES(?,?,?,?)"));
    for (int z : {5, 6}) {
        const int n = 1 << z;
        const auto images = tiles(earth, z);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                q.bindValue(0, z);
                q.bindValue(1, x);
                q.bindValue(2, n - 1 - y); // XYZ north-origin to TMS south-origin.
                q.bindValue(3, images[y * n + x]);
                check(q.exec());
            }
        qInfo("z%d wrote %d tiles", z, n * n);
    }
    q.finish();
    if (!db.commit())
        qFatal("Commit failed: %s", qPrintable(db.lastError().text()));
    check(q.exec("PRAGMA integrity_check"));
    if (!q.next() || q.value(0).toString() != "ok")
        qFatal("SQLite integrity check failed");
    check(q.exec("SELECT zoom_level,tile_column,tile_row,tile_data FROM tiles"));
    int total = 0;
    while (q.next()) {
        const int z = q.value(0).toInt(), x = q.value(1).toInt(), y = q.value(2).toInt();
        if (z < 5 || z > 6 || x < 0 || x >= (1 << z) || y < 0 || y >= (1 << z) ||
            QImage::fromData(q.value(3).toByteArray(), "JPEG").size() != QSize(side, side))
            qFatal("Invalid tile");
        ++total;
    }
    if (total != 5120)
        qFatal("Incomplete pyramid");
    q.finish();
    db.close();
    qInfo("Verified all 5120 JPEG tiles and database integrity");
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc != 3)
        qFatal("Usage: earth_tiles overview21600x10800.jpg earth.mbtiles");
    const QString target = app.arguments().at(2);
    if (QFile::exists(target))
        qFatal("Output already exists");
    QTemporaryFile tmp(target + ".XXXXXX");
    if (!tmp.open())
        qFatal("Cannot create temporary output");
    tmp.close();
    build(load(app.arguments().at(1)), tmp.fileName());
    if (!tmp.rename(target))
        qFatal("Cannot publish MBTiles");
    tmp.setAutoRemove(false);
}
