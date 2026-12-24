// Runs an offscreen Atlas with isolated settings, a temporary SQLite store and local XYZ fixtures.
#include "desk/Fleet.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <array>
#include <cmath>
#include <utility>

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
bool waitFor(std::function<bool()> ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 3500) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

bool exerciseSidebar(Store &store, const QDir &out, const QString &root) {
    View v(store, out);
    auto button = [&](const QString &title) -> QPushButton * {
        for (auto *b : v.atlas.findChildren<QPushButton *>())
            if (b->text() == title && b->isVisible())
                return b;
        return nullptr;
    };
    auto *find = button("查找最近设备");
    auto *center = button("居中显示选择设备");
    auto *open = button("查看设备参数");
    auto *video = button("显示选择设备视频");
    auto *folder = button("打开地图目录…");
    auto *list = v.atlas.findChild<QComboBox *>();
    if (!find || !center || !open || !video || !folder || !list || find->isEnabled() ||
        center->isEnabled() || open->isEnabled() || video->isEnabled())
        return false;
    Profile a;
    a.kind = "IPC";
    a.name = "East";
    a.ip = "127.0.0.1";
    a.lon = 179.9;
    a.lat = 2;
    a.located = true;
    auto b = a;
    b.name = "West";
    b.ip = "127.0.0.2";
    b.lon = -165;
    if (!store.save(a) || !store.save(b) || list->count() != 2 || !find->isEnabled())
        return false;
    // The grid permits level 14 even where the offline imagery has no detail.
    v.grid->click();
    // The closest device lies just across the antimeridian.
    v.atlas.showLocation(-179.9, 2, 8);
    find->click();
    if (list->currentText() != a.name || !center->isEnabled() || !open->isEnabled() || !video->isEnabled())
        return false;
    center->click();
    if (v.level->value() != 14 || qAbs(v.lon->value() - a.lon) > .00001 || qAbs(v.lat->value() - a.lat) > .00001)
        return false;
    QList<QPair<QString, int>> routes;
    QObject::connect(&v.atlas, &Atlas::selected, &v.atlas,
                     [&](const Profile &p, int action) { routes.append({p.ip, action}); });
    open->click();
    list->setCurrentIndex(list->findText(b.name));
    video->click();
    if (routes != QList<QPair<QString, int>>{{a.ip, 0}, {b.ip, 2}})
        return false;
    for (const auto &p : store.profiles())
        if (!store.remove(p.id))
            return false;
    if (find->isEnabled() || open->isEnabled() || video->isEnabled() || center->isEnabled())
        return false;

    bool selected = false;
    QTimer::singleShot(50, &v.atlas, [&] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            qFatal("Map directory chooser missing");
        dialog->setDirectory(root);
        selected = QMetaObject::invokeMethod(dialog, "accept");
    });
    folder->click();
    const auto expected = QDir(root).canonicalPath();
    return selected && v.offline->isChecked() && QSettings().value("map/path").toString() == expected &&
           v.map->property("tileRoot").toString() == expected;
}

bool exerciseOnline(Store &store, QDir out) {
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0))
        return false;
    const QColor color("#ed30d4");
    QImage tile(256, 256, QImage::Format_RGB32);
    tile.fill(color);
    QBuffer png;
    png.open(QIODevice::ReadWrite);
    if (!tile.save(&png, "PNG"))
        return false;
    QList<QByteArray> paths;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto *peer = server.nextPendingConnection()) {
            QObject::connect(peer, &QTcpSocket::readyRead, peer, [&, peer] {
                if (!peer->canReadLine())
                    return;
                auto path = peer->readLine().split(' ').value(1);
                paths << path;
                peer->readAll();
                const auto body = path.startsWith("/invalid/") ? QByteArray("invalid") : png.data();
                peer->write(
                    "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: image/png\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\n\r\n" + body);
                peer->disconnectFromHost();
            });
        }
    });
    Profile marker;
    marker.name = "Test IPC";
    marker.kind = "IPC";
    marker.ip = "127.0.0.1";
    marker.located = true;
    marker.lon = reported.x();
    marker.lat = reported.y();
    if (!store.save(marker))
        return false;
    View v(store, out);
    v.atlas.setHome(reported.x(), reported.y(), 3);
    auto *home = v.atlas.findChild<QAbstractButton *>("mapHome");
    auto *online = v.atlas.findChild<QAbstractButton *>("mapOnline");
    auto *refresh = v.atlas.findChild<QAbstractButton *>("mapRefresh");
    auto *credit = v.atlas.findChild<QLabel *>("mapCoverage");
    auto *status = v.atlas.findChild<QLabel *>("mapStatus");
    if (!online || !credit || !home || !refresh || !status)
        return false;
    const QString base = QString("http://127.0.0.1:%1/").arg(server.serverPort());
    auto configure = [&](QString pattern, bool invalid = false) {
        bool opened = false, rejected = false;
        QTimer::singleShot(0, &v.atlas, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *url = dialog->findChild<QLineEdit *>("mapTemplate");
            auto *label = dialog->findChild<QLineEdit *>("mapAttribution");
            auto *load = dialog->findChild<QAbstractButton *>("mapLoadOnline");
            auto *error = dialog->findChild<QLabel *>("mapTemplateError");
            if (url && label && load && error) {
                opened = true;
                url->setText(base + pattern);
                label->setText("模拟 XYZ");
                load->click();
                rejected = dialog->isVisible() && !error->text().isEmpty();
            }
            if (dialog->isVisible())
                dialog->reject();
        });
        online->click();
        return opened && rejected == invalid;
    };
    if (!configure("missing/{x}/{y}.png", true) || !v.offline->isChecked() || !paths.isEmpty())
        return false;
    if (!configure("tiles/{z}/{x}/{y}.png") || !waitFor([&] { return credit->text() == "模拟 XYZ"; }) ||
        !paths.contains("/tiles/3/4/3.png"))
        return false;
    auto image = v.capture("online-z3", 3, reported);
    if (image.isNull() || !closeColor(image.pixelColor(image.rect().center() + QPoint(56, 56)), color) ||
        !closeColor(image.pixelColor(image.rect().center()), QColor("#ea524a")))
        return false;
    v.atlas.grab().save(out.filePath("online-panel.png"));
    auto requests = paths.size();
    refresh->click();
    if (!waitFor([&] { return paths.size() > requests && credit->text() == "模拟 XYZ"; }))
        return false;
    v.level->setValue(13);
    if (!waitFor([&] {
            for (const auto &path : std::as_const(paths))
                if (path.startsWith("/tiles/13/"))
                    return credit->text() == "模拟 XYZ";
            return false;
        }))
        return false;
    v.grid->click();
    if (!numberedGrid(v.capture("grid-after-online", 3, reported)))
        return false;
    if (!configure("invalid/{z}/{x}/{y}.png") ||
        !waitFor([&] { return v.offline->isChecked() && status->text().contains("失败"); }) ||
        !geographical(v.capture("online-fallback", 3, reported)))
        return false;
    v.atlas.grab().save(out.filePath("online-error.png"));
    v.atlas.showLocation(3, 4, 4);
    home->click();
    if (v.level->value() != 3 || qAbs(v.lon->value() - reported.x()) > 0.00001)
        return false;
    View reopened(store, out);
    if (!reopened.offline->isChecked() || qAbs(reopened.lat->value() - reported.y()) > 0.00001)
        return false;
    reopened.atlas.resetHome();
    if (!store.remove(store.profiles().first().id))
        return false;
    return qAbs(reopened.lon->value()) < .00001 && qAbs(reopened.lat->value()) < .00001;
}
} // namespace

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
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

    if (!exerciseOnline(store, out))
        return 15;
    qInfo() << "PASS loopback online XYZ, attribution, refresh, invalid replies, fallback, custom home";
    const auto root = work.filePath("tiles");
    QImage image(256, 256, QImage::Format_RGB32);
    image.fill(Qt::red);
    if (!writeTile(root, 3, 5, 3, image))
        return 7;
    if (!exerciseSidebar(store, out, root))
        return 16;
    qInfo() << "PASS map sidebar, nearest across date line, device/video routing and local tile chooser";
    {
        Atlas deferred(store, true);
        auto *canvas = deferred.findChild<QWidget *>("offlineMap");
        if (!canvas || !canvas->property("tileRoot").toString().isEmpty())
            return 81;
        deferred.loadLocalOnce();
        if (canvas->property("tileRoot").toString() != QDir(root).canonicalPath())
            return 82;
        deferred.showLocation(21, 12, 3);
        deferred.loadLocalOnce();
        if (deferred.findChild<QDoubleSpinBox *>("mapLongitude")->value() != 21)
            return 83;
    }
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
