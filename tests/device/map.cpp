// Runs an offscreen Atlas with isolated settings, a temporary SQLite store and local XYZ fixtures.
#include "desk/Fleet.h"
#include <array>
#include <cmath>

namespace {
const QPointF reported(28.656551, 32.925012); // Longitude, latitude.
const QPointF original(51.516312, 25.275501);
constexpr int tileX = 2634, tileY = 1750;
const std::array<QColor, 4> blocks{QColor("#19baed"), QColor("#ea842a"), QColor("#b154d5"),
                                   QColor("#44b961")};
const QColor detail("#ecdf35");

bool writeTile(const QString &root, int z, int x, int y, const QImage &image) {
    QDir dir(root + QString("/%1/%2").arg(z).arg(x));
    return dir.mkpath(".") && image.save(dir.filePath(QString::number(y) + ".png"));
}

bool closeColor(QColor a, QColor b, int tolerance = 12) {
    return qAbs(a.red() - b.red()) <= tolerance && qAbs(a.green() - b.green()) <= tolerance &&
           qAbs(a.blue() - b.blue()) <= tolerance;
}

struct View {
    Atlas atlas;
    QWidget *map;
    QDoubleSpinBox *lon, *lat;
    QSpinBox *level;
    QAbstractButton *go, *grid, *offline;
    QDir out;

    View(Store &store, QDir path) : atlas(store), out(path) {
        atlas.resize(1300, 760);
        atlas.show();
        QApplication::processEvents();
        map = atlas.findChild<QWidget *>("offlineMap");
        lon = atlas.findChild<QDoubleSpinBox *>("mapLongitude");
        lat = atlas.findChild<QDoubleSpinBox *>("mapLatitude");
        level = atlas.findChild<QSpinBox *>("mapZoom");
        go = atlas.findChild<QAbstractButton *>("mapGo");
        grid = atlas.findChild<QAbstractButton *>("mapGrid");
        offline = atlas.findChild<QAbstractButton *>("mapOffline");
    }
    QImage capture(const QString &name, int z, QPointF at) {
        if (!map || !lon || !lat || !level || !go || !grid || !offline) {
            qWarning() << "Missing Atlas controls";
            return {};
        }
        lon->setValue(at.x());
        lat->setValue(at.y());
        level->setValue(z);
        go->click();
        QApplication::processEvents();
        const auto screen = map->grab();
        if (screen.isNull() || !screen.save(out.filePath(name + ".png")))
            return {};
        if (level->value() != z || qAbs(lon->value() - at.x()) > .00001 ||
            qAbs(lat->value() - at.y()) > .00001) {
            qWarning() << name << "Unexpected view" << level->value() << lon->value() << lat->value();
            return {};
        }
        return screen.toImage().scaled(map->size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
};

// Ignore controls around the edges. A painted grid or one test tile on top of an empty
// background cannot pass this test, even when the single tile contains many colors.
bool geographical(const QImage &image) {
    if (image.isNull())
        return false;
    QSet<QRgb> colors;
    int grid = 0, red = 0, total = 0;
    for (int y = 50; y < image.height() - 50; y += 4) {
        for (int x = 50; x < image.width() - 50; x += 4) {
            const QColor c = image.pixelColor(x, y);
            ++total;
            if (closeColor(c, QColor("#333f4a"), 1))
                ++grid;
            else if (closeColor(c, Qt::red, 2))
                ++red;
            else
                colors.insert(c.rgb() & 0x00f0f0f0);
        }
    }
    qInfo() << "Map color bins, grid, red, samples" << colors.size() << grid << red << total;
    return total > 0 && grid * 20 < total && red * 4 < total && colors.size() >= 16;
}

bool numberedGrid(const QImage &image) {
    if (image.isNull())
        return false;
    const QPointF origin =
        QPointF(image.width() / 2., image.height() / 2.) - Atlas::project(reported.y(), reported.x()) * 2048.;
    int labels = 0, fill = 0;
    for (int x = 0; x < 8; ++x)
        for (int y = 0; y < 8; ++y) {
            const QPoint p = origin.toPoint() + QPoint(256 * x, 256 * y);
            QRect text(p + QPoint(5, 4), QSize(90, 30));
            if (!image.rect().contains(text))
                continue;
            int ink = 0;
            for (int j = text.top(); j <= text.bottom(); ++j)
                for (int i = text.left(); i <= text.right(); ++i) {
                    auto color = image.pixelColor(i, j);
                    if (closeColor(color, QColor("#333f4a"), 2))
                        ++fill;
                    if (closeColor(color, QColor("#a6bac9"), 60))
                        ++ink;
                }
            if (ink > 10)
                ++labels;
        }
    return labels >= 2 && fill > 4000;
}

bool quadrants(const QImage &image, bool withChild) {
    if (image.isNull())
        return false;
    // The view is centered exactly where all four parent quadrants meet.
    for (int i = 0; i < 4; ++i) {
        const auto point = image.rect().center() + QPoint(i & 1 ? 64 : -64, i & 2 ? 64 : -64);
        const auto expected = withChild && i == 3 ? detail : blocks[i];
        if (!image.rect().contains(point) || !closeColor(image.pixelColor(point), expected)) {
            qWarning() << "Wrong tile quadrant" << i << "expected" << expected;
            return false;
        }
    }
    return true;
}
} // namespace

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    if (argc < 2) {
        qWarning() << "Usage: map_test output_directory [local_tiles_directory]";
        return 1;
    }
    QTemporaryDir work;
    QDir out(app.arguments().at(1));
    if (!work.isValid() || !out.mkpath("."))
        return 2;
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    app.setOrganizationName("CameraWorkbenchTests");
    app.setApplicationName("OfflineAtlas");
    Store store(work.filePath("map.sqlite"));
    if (!store.error.isEmpty())
        return 3;
    QSettings settings;
    settings.remove("map");
    {
        View view(store, out);
        if (!geographical(view.capture("world-z3", 3, reported)))
            return 4;
        view.grid->click();
        if (!numberedGrid(view.capture("grid-z3", 3, reported)))
            return 5;
        view.offline->click();
        if (!geographical(view.capture("world-restored-z3", 3, reported)))
            return 6;
    }

    const auto root = work.filePath("tiles");
    QImage image(256, 256, QImage::Format_RGB32);
    image.fill(Qt::red);
    if (!writeTile(root, 3, 5, 3, image))
        return 7;
    settings.setValue("map/path", root);
    {
        View view(store, out);
        if (!geographical(view.capture("sparse-z3", 3, reported)))
            return 8;
    }
    {
        QPainter painter(&image);
        for (int i = 0; i < 4; ++i)
            painter.fillRect(i & 1 ? 128 : 0, i & 2 ? 128 : 0, 128, 128, blocks[i]);
    }
    if (!writeTile(root, 12, tileX, tileY, image))
        return 9;
    const QPointF at = Atlas::unproject(QPointF(tileX + .5, tileY + .5) / 4096.);
    {
        View view(store, out);
        for (int z = 12; z <= 15; ++z)
            if (!quadrants(view.capture(QString("parent-z%1").arg(z), z, at), false))
                return 10;
    }
    image.fill(detail);
    if (!writeTile(root, 15, tileX * 8 + 4, tileY * 8 + 4, image))
        return 11;
    {
        View view(store, out);
        if (!quadrants(view.capture("child-z15", 15, at), true))
            return 12;
    }
    if (argc > 2) {
        const auto local = QDir(app.arguments().at(2)).canonicalPath();
        if (local.isEmpty())
            return 13;
        settings.setValue("map/path", local);
        View view(store, out);
        for (int z : {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19})
            if (view.capture(QString("local-z%1").arg(z), z, z == 3 ? reported : original).isNull())
                return 14;
    }
    qInfo() << "PASS Atlas world coverage, grid labels, sparse tiles, parent crops and child priority";
    return 0;
}
