// Runs an offscreen Atlas with isolated settings, a temporary SQLite store and local XYZ fixtures.
#include "desk/Fleet.h"
#include "desk/ConsoleStyle.h"
#include "desk/ImageMap.h"
#include "video/VideoChannel.h"
#include <QNetworkProxy>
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

bool exerciseSources(Store &store, const QDir &out) {
#define CHECK_SOURCE(expr)                                                                                   \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Map source failed" << __LINE__ << #expr;                                         \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)
    QTemporaryDir package;
    CHECK_SOURCE(package.isValid());
    const auto root = package.filePath("MultiDevApp");
    CHECK_SOURCE(QDir(root).mkpath("config"));
    const QPointF at = Atlas::unproject(QPointF(tileX + .5, tileY + .5) / 4096.);
    QSettings config(root + "/config/video_system.ini", QSettings::IniFormat);
    config.setValue("MapConfig/MapCore", 4);
    config.setValue("MapConfig/MapZoom", 12);
    config.setValue("MapConfig/MapCenter", QString("%1,%2").arg(at.x(), 0, 'f', 8).arg(at.y(), 0, 'f', 8));
    config.sync();
    auto tile = [&](const QString &name, QColor color, bool label = false) {
        QImage image(256, 256, QImage::Format_ARGB32);
        if (label) {
            image.fill(Qt::transparent);
            QPainter p(&image);
            p.fillRect(128, 0, 128, 256, color);
        } else
            image.fill(color);
        return writeTile(root + "/" + name, 12, tileX, tileY, image);
    };
    CHECK_SOURCE(tile("maparcgis/tiles", blocks[0]) && tile("mapgoogle/tiles", blocks[1]) &&
                 tile("maptian/tiles_vec_w", blocks[2]) && tile("maptian/tiles_cva_w", blocks[3], true));
    QSettings settings;
    settings.remove("map");
    // A legacy ArcGIS tile path must retain access to sibling sources without being rewritten.
    const auto legacy = root + "/maparcgis/tiles";
    settings.setValue("map/path", legacy);
    {
        Atlas deferred(store, true);
        QList<int> changes;
        QObject::connect(&deferred, &Atlas::mapCoreChanged, &deferred, [&](int core) { changes << core; });
        auto *canvas = deferred.findChild<QWidget *>("offlineMap");
        CHECK_SOURCE(canvas && deferred.mapCore() == 8 && canvas->property("tileRoot").toString().isEmpty());
        deferred.loadLocalOnce();
        CHECK_SOURCE(deferred.mapCore() == 4 && changes == QList<int>{4} && !settings.contains("map/core"));
        deferred.setMapCore(7);
        CHECK_SOURCE(deferred.mapCore() == 4 && changes.size() == 1 && !settings.contains("map/core"));
    }
    {
        View v(store, out);
        auto *engine = v.atlas.findChild<QComboBox *>("mapCoreChoice");
        auto *style = v.atlas.findChild<QComboBox *>("cboxMapStyle");
        auto *note = v.atlas.findChild<QLabel *>("mapCoverage");
        auto *refresh = v.atlas.findChild<QAbstractButton *>("mapRefresh");
        CHECK_SOURCE(engine && style && note && refresh && engine->isVisible() && style->isVisible() &&
                     engine->count() == 3 && style->count() == 3 && engine->currentData().toInt() == 4 &&
                     style->currentIndex() == 0 && v.level->value() == 12);
        auto check = [&](QColor west, QColor east, int zoom = 12) {
            QApplication::processEvents();
            auto image = v.map->grab().toImage().scaled(v.map->size());
            const auto center = image.rect().center();
            return !image.isNull() && closeColor(image.pixelColor(center + QPoint(-64, 40)), west) &&
                   closeColor(image.pixelColor(center + QPoint(64, 40)), east) &&
                   qAbs(v.lon->value() - at.x()) < .00001 && qAbs(v.lat->value() - at.y()) < .00001 &&
                   v.level->value() == zoom;
        };
        CHECK_SOURCE(check(blocks[2], blocks[3]));
        v.level->setValue(13);
        CHECK_SOURCE(check(blocks[2], blocks[3], 13)); // Overlay and parent have the same crop.
        v.level->setValue(12);
        style->setCurrentIndex(1);
        CHECK_SOURCE(check(blocks[2], blocks[3]) && note->text().contains("缺少卫星"));
        CHECK_SOURCE(tile("maptian/tiles_img_w", detail));
        refresh->click();
        CHECK_SOURCE(check(detail, detail) && !note->text().contains("缺少卫星"));
        style->setCurrentIndex(2);
        CHECK_SOURCE(check(detail, detail) && note->text().contains("缺少影像注记"));
        CHECK_SOURCE(tile("maptian/tiles_cia_w", blocks[0], true));
        refresh->click();
        CHECK_SOURCE(check(detail, blocks[0]));
        CHECK_SOURCE(v.atlas.grab().save(out.filePath("tiandi-hybrid.png")));
        style->setCurrentIndex(0);
        CHECK_SOURCE(check(blocks[2], blocks[3]));
        engine->setCurrentIndex(1);
        CHECK_SOURCE(v.atlas.mapCore() == 6 && style->currentIndex() == 0 && check(blocks[1], blocks[1]));
        style->setCurrentIndex(2);
        CHECK_SOURCE(check(blocks[1], blocks[1]) && note->text().contains("缺少卫星"));
        CHECK_SOURCE(tile("mapgoogle/tiles_hybrid", blocks[3]));
        refresh->click();
        CHECK_SOURCE(check(blocks[3], blocks[3]) && note->text().contains("共用"));
        style->setCurrentIndex(1);
        CHECK_SOURCE(check(blocks[3], blocks[3]) && !note->text().contains("共用"));
        engine->setCurrentIndex(2);
        CHECK_SOURCE(v.atlas.mapCore() == 8 && style->currentIndex() == 1 && check(blocks[0], blocks[0]));
        for (int type : {0, 2}) {
            style->setCurrentIndex(type);
            CHECK_SOURCE(check(blocks[0], blocks[0]) && note->text().contains("仅有卫星"));
        }
        v.grid->click();
        CHECK_SOURCE(!style->isEnabled());
        v.offline->click();
        CHECK_SOURCE(style->isEnabled() && style->currentIndex() == 2 && check(blocks[0], blocks[0]));
        CHECK_SOURCE(settings.value("map/core").toInt() == 8 &&
                     settings.value("map/path").toString() == legacy);
        CHECK_SOURCE(config.value("MapConfig/MapCore").toInt() == 4);
    }
    {
        View v(store, out);
        CHECK_SOURCE(v.atlas.mapCore() == 8 &&
                     v.atlas.findChild<QComboBox *>("cboxMapStyle")->currentIndex() == 1);
        const auto before = v.map->property("tileRoot").toString();
        CHECK_SOURCE(before == QDir(legacy).canonicalPath());
        auto *choose = v.atlas.findChild<QPushButton *>("mapFolder");
        auto *style = v.atlas.findChild<QComboBox *>("cboxMapStyle");
        CHECK_SOURCE(choose && style);
        auto select = [&](const QString &folder, int core, int type) {
            bool accepted = false;
            QTimer::singleShot(50, &v.atlas, [&] {
                auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    qFatal("Map directory chooser missing");
                dialog->setDirectory(root + "/" + folder);
                accepted = QMetaObject::invokeMethod(dialog, "accept");
            });
            choose->click();
            return accepted && v.atlas.mapCore() == core && style->currentIndex() == type &&
                   settings.value("map/core").toInt() == core &&
                   settings.value("map/path").toString() == QDir(root).canonicalPath();
        };
        CHECK_SOURCE(select("mapgoogle/tiles_hybrid", 6, 1));
        CHECK_SOURCE(select("maptian", 4, 0));
        CHECK_SOURCE(select("maparcgis/tiles", 8, 1));
        CHECK_SOURCE(QDir(root + "/mapgoogle").removeRecursively());
        v.atlas.setMapCore(6);
        CHECK_SOURCE(v.map->property("tileRoot").toString().isEmpty());
        CHECK_SOURCE(geographical(v.capture("missing-provider", 3, reported)));
        CHECK_SOURCE(v.atlas.findChild<QLabel *>("mapCoverage")->text().contains("没有该内核"));
        v.atlas.setMapCore(8);
        CHECK_SOURCE(v.map->property("tileRoot").toString() == before);
    }
    settings.remove("map");
    settings.setValue("map/path", package.path());
    config.setValue("MapConfig/MapCore", 99);
    config.sync();
    {
        View v(store, out);
        CHECK_SOURCE(v.atlas.mapCore() == 4 && v.map->property("tileRoot").toString() ==
                                                   QDir(root + "/maptian/tiles_vec_w").canonicalPath());
    }
    settings.remove("map");
    return true;
#undef CHECK_SOURCE
}

#ifdef Q_OS_WIN
// No camera, public URL or driver. Keep publishing until each preview closes its own socket.
class PreviewFeed : public QTcpServer {
  public:
    int viewers = 0;
    bool start() {
        setProxy(QNetworkProxy::NoProxy);
        QImage image(320, 180, QImage::Format_RGB32);
        image.fill(QColor("#2ab18f"));
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "JPEG") ||
            !listen(QHostAddress::LocalHost))
            return false;
        const QByteArray part = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                                QByteArray::number(jpeg.size()) + "\r\n\r\n" + jpeg + "\r\n";
        connect(this, &QTcpServer::newConnection, this, [this, part] {
            auto *client = nextPendingConnection();
            ++viewers;
            connect(client, &QTcpSocket::disconnected, this, [this, client] {
                --viewers;
                client->deleteLater();
            });
            connect(client, &QTcpSocket::readyRead, client, [client, part] {
                if (!client->canReadLine() || client->property("started").toBool())
                    return;
                client->setProperty("started", true);
                client->readAll();
                client->write("HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame"
                              "\r\nConnection: close\r\n\r\n");
                auto *pulse = new QTimer(client);
                QObject::connect(pulse, &QTimer::timeout, client, [client, part] {
                    if (client->state() == QAbstractSocket::ConnectedState && client->bytesToWrite() < 65536)
                        client->write(part);
                });
                pulse->start(25);
            });
        });
        return true;
    }
    QString url(const QString &path) const { return QString("http://127.0.0.1:%1/").arg(serverPort()) + path; }
};

bool waitPreview(const std::function<bool()> &ready) {
    QElapsedTimer clock;
    clock.start();
    while (!ready() && clock.elapsed() < 11000) {
        QApplication::processEvents();
        QThread::msleep(8);
    }
    return ready();
}

QDialog *preview(QWidget &page) {
    for (auto *box : page.findChildren<QDialog *>("frmVideoPreview"))
        if (box->isVisible())
            return box;
    return nullptr;
}

bool exercisePreview(Atlas &atlas, QPushButton *video, PreviewFeed &feed, const QDir &out) {
#define CHECK_PREVIEW(expr) do { if (!(expr)) { qCritical() << "Preview failed" << __LINE__ << #expr; return false; } } while (0)
    video->click();
    QPointer<QDialog> first = preview(atlas);
    CHECK_PREVIEW(first && first->isWindow() && !first->isModal() && first->minimumSize() == QSize(400, 300));
    auto *close = first->findChild<QToolButton *>("btnMenu_Close");
    auto *one = first->findChild<media::Channel *>("mapPreviewChannel");
    CHECK_PREVIEW(close && close->isVisible() && one);
    const bool decoder = !media::tool("ffmpeg").isEmpty();
    if (decoder) {
        CHECK_PREVIEW(waitPreview([&] { return one->ready() && feed.viewers == 1; }));
        CHECK_PREVIEW(!one->recording() && !one->source().audio && one->source().location == feed.url("main"));
        const auto shot = first->grab().toImage();
        CHECK_PREVIEW(closeColor(shot.pixelColor(shot.rect().center()), QColor("#2ab18f"), 22) &&
                      shot.save(out.filePath("map-preview.png")));
    }
    video->click();
    QPointer<QDialog> second;
    for (auto *box : atlas.findChildren<QDialog *>("frmVideoPreview"))
        if (box != first && box->isVisible())
            second = box;
    CHECK_PREVIEW(second);
    auto *two = second->findChild<media::Channel *>("mapPreviewChannel");
    CHECK_PREVIEW(two && two != one);
    if (decoder)
        CHECK_PREVIEW(waitPreview([&] { return two->ready() && feed.viewers == 2; }));
    close->click();
    CHECK_PREVIEW((!first || !first->isVisible()) && second->isVisible() && atlas.isVisible());
    if (decoder) {
        const int before = two->frameCount();
        CHECK_PREVIEW(waitPreview([&] { return feed.viewers == 1 && two->frameCount() > before; }));
    }
    CHECK_PREVIEW(second->close());
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK_PREVIEW(!first && !second && waitPreview([&] { return !feed.viewers; }));
    qInfo() << "PASS independent map preview, title close and window close, loopback decoded:" << decoder;
    return true;
#undef CHECK_PREVIEW
}
#endif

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
    auto *list = v.atlas.findChild<QComboBox *>("mapDevice");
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
#ifdef Q_OS_WIN
    PreviewFeed feed;
    if (!feed.start())
        return false;
    a.main = feed.url("main");
#endif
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
#ifdef Q_OS_WIN
    QSettings settings;
    settings.setValue("desktop/stream", 1);
    list->setCurrentIndex(list->findText(b.name));
    // West's stream belongs to a different host. Do not start any decoder.
    video->click();
    if (preview(v.atlas))
        return false;
    list->setCurrentIndex(list->findText(a.name));
    settings.setValue("desktop/stream", 2);
    video->click();
    if (preview(v.atlas))
        return false;
    settings.setValue("desktop/stream", 1);
    store.permissions = 4;
    video->click();
    if (preview(v.atlas))
        return false;
    store.permissions = 127;
    if (!exercisePreview(v.atlas, video, feed, out) || routes != QList<QPair<QString, int>>{{a.ip, 0}})
        return false;
    const auto user = store.operatorName;
    for (int change = 0; change < 3; ++change) {
        video->click();
        if (!preview(v.atlas))
            return false;
        if (change == 0)
            store.operatorName = "other operator";
        else
            store.permissions = change == 1 ? 4 : 1;
        if (!waitPreview([&] { return !preview(v.atlas) && !feed.viewers; }))
            return false;
        store.permissions = 127;
        store.operatorName = user;
    }
    qInfo() << "PASS preview revoked on operator change, video permission loss and map permission loss";
    auto saved = store.profiles().at(list->currentIndex());
    if (saved.ip != a.ip)
        return false;
    saved.main = feed.url("rtsp").replace("http:", "rtsp:");
    if (!store.save(saved))
        return false;
    const QString auth = QString("access/profile-%1/auth").arg(saved.id);
    settings.setValue(auth, true);
    bool prompted = false;
    QTimer::singleShot(35, &v.atlas, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != "mapPreviewLogin")
            qFatal("Missing temporary preview login");
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        prompted = buttons && !buttons->button(QDialogButtonBox::Ok)->isEnabled();
        dialog->reject();
    });
    video->click();
    if (!prompted || preview(v.atlas) || feed.viewers)
        return false;
    settings.remove(auth);
    settings.remove("desktop/stream");
#else
    list->setCurrentIndex(list->findText(b.name));
    video->click();
    if (routes != QList<QPair<QString, int>>{{a.ip, 0}, {b.ip, 2}})
        return false;
#endif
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

bool exerciseEditing(const QString &db, const QDir &out) {
#define CHECK_MAP(expr) do { if (!(expr)) { qCritical() << "Map edit failed" << __LINE__ << #expr; return false; } } while (0)
    Store store(db);
    View v(store, out);
    auto button = [&](const char *name) {
        auto *b = v.atlas.findChild<QAbstractButton *>(name);
        return b && b->isVisible() ? b : nullptr;
    };
    auto *devices = button("mapReloadDevices"), *save = button("mapUpdatePosition");
    auto *snap = button("mapSnapshot"), *send = button("mapWritePosition");
    auto *zoom = button("mapZoomControls"), *plus = button("mapPlus"), *minus = button("mapMinus");
    auto *overview = button("mapOverview");
    auto *center = button("mapCenter"), *find = button("mapNearest");
    auto *list = v.atlas.findChild<QComboBox *>("mapDevice");
    auto *status = v.atlas.findChild<QLabel *>("mapStatus");
    auto *nearest = v.atlas.findChild<QLineEdit *>("mapNearestName");
    CHECK_MAP(devices && save && snap && send && zoom && plus && minus && overview && center && find && list && status &&
              nearest && !save->isEnabled() && !send->isEnabled());
    zoom->click();
    CHECK_MAP(!plus->isVisible() && !minus->isVisible() && !QSettings().value("map/zoomControls").toBool());
    {
        View reopened(store, out);
        CHECK_MAP(!reopened.atlas.findChild<QAbstractButton *>("mapPlus")->isVisible() &&
                  !reopened.atlas.findChild<QAbstractButton *>("mapMinus")->isVisible());
    }
    zoom->click();
    CHECK_MAP(plus->isVisible() && minus->isVisible());
    v.grid->click();
    const int start = v.level->value();
    plus->click();
    CHECK_MAP(v.level->value() == start + 1);
    minus->click();
    CHECK_MAP(v.level->value() == start);
    v.atlas.showLocation(77.5, 16, 14);
    overview->click();
    CHECK_MAP(v.level->value() == 3 && v.offline->isChecked() && v.lon->value() == 77.5 && v.lat->value() == 16);
    devices->click();
    CHECK_MAP(!devices->isEnabled() && waitFor([&] { return devices->isEnabled(); }) &&
              status->text().contains("没有可用"));
    Profile p;
    p.name = "Test";
    p.ip = "127.0.0.1";
    p.kind = "IPC";
    p.note = "untouched";
    CHECK_MAP(store.save(p) && list->count() == 1);
    list->setCurrentIndex(0);
    CHECK_MAP(!center->isEnabled() && !find->isEnabled() && save->isEnabled() && !send->isEnabled());
    p = store.profiles().first();
    v.lon->setValue(-179.9612345);
    v.lat->setValue(-4.1287052);
    auto confirm = [&](bool accept, std::function<void()> before = {}) {
        bool prompted = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("Missing map confirmation");
            prompted = box->text().contains(p.ip) && box->text().contains("仅修改本机") &&
                       box->defaultButton() == box->button(QMessageBox::Cancel);
            if (before)
                before();
            box->button(accept ? QMessageBox::Save : QMessageBox::Cancel)->click();
        });
        timer.start(10);
        save->click();
        return prompted;
    };
    CHECK_MAP(confirm(false) && store.profiles().first().toJson() == p.toJson());
    CHECK_MAP(confirm(true, [&] {
        p.note = "external change";
        store.save(p);
    }) && store.profiles().first().toJson() == p.toJson() && status->text().contains("重新核对"));
    QSqlQuery sql(store.db);
    CHECK_MAP(sql.exec("PRAGMA query_only=on") && confirm(true) && status->text().contains("无法保存") &&
              sql.exec("PRAGMA query_only=off") && !store.profiles().first().located);
    CHECK_MAP(confirm(true) && status->text().contains("保存到本机") && center->isEnabled());
    p.located = true;
    p.lon = -179.9612345;
    p.lat = -4.1287052;
    CHECK_MAP(store.profiles().first().toJson() == p.toJson() && find->isEnabled());
    save->click();
    CHECK_MAP(status->text().contains("未改变"));
    find->click();
    CHECK_MAP(nearest->text() == p.name);
    {
        QSignalBlocker block(&store);
        p.name = "Edited";
        CHECK_MAP(store.save(p) && list->currentText() != p.name);
    }
    devices->click();
    CHECK_MAP(!save->isEnabled() && waitFor([&] { return devices->isEnabled(); }) &&
              save->isEnabled() && list->currentText() == p.name && nearest->text().isEmpty() &&
              list->currentData().toInt() == p.id);
    devices->click();
    find->click();
    CHECK_MAP(!devices->isEnabled() && nearest->text() == p.name &&
              waitFor([&] { return devices->isEnabled(); }) && nearest->text() == p.name);
    store.permissions = 4;
    v.atlas.setPositionSession(p.ip, p.data);
    CHECK_MAP(!save->isEnabled() && !send->isEnabled() && !button("mapControl")->isEnabled() &&
              !button("mapVideo")->isEnabled());
    store.permissions = 127;
    v.atlas.setPositionSession(p.ip, p.data + 1);
    CHECK_MAP(save->isEnabled() && !send->isEnabled());
    v.atlas.setPositionSession("127.0.0.2", p.data);
    CHECK_MAP(!send->isEnabled());
    v.offline->click();
    v.atlas.showLocation(p.lon, p.lat, 3);
    QTemporaryDir images;
    CHECK_MAP(images.isValid());
    auto capture = [&](const QString &name) {
        bool shown = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                qFatal("Missing screenshot chooser");
            shown = dialog->acceptMode() == QFileDialog::AcceptSave;
            if (name.isEmpty())
                return dialog->reject();
            const auto file = images.filePath(name);
            dialog->setDirectory(images.path());
            dialog->selectFile(file);
            if (auto *edit = dialog->findChild<QLineEdit *>("fileNameEdit"))
                edit->setText(file);
            QMetaObject::invokeMethod(dialog, "accept");
            if (dialog->isVisible())
                dialog->reject();
        });
        timer.start(35);
        snap->click();
        return shown;
    };
    CHECK_MAP(capture("") && capture("wrong.txt") && !QFileInfo::exists(images.filePath("wrong.txt")) &&
              status->text().contains("格式"));
    for (const auto *name : {"saved-view.png", "saved-view.jpg"}) {
        CHECK_MAP(plus->isVisible() && minus->isVisible());
        CHECK_MAP(capture(name) && status->text().contains("已保存地图截图"));
        const QImage saved(images.filePath(name));
        CHECK_MAP(!saved.isNull() && saved.size() == v.map->grab().size() &&
                  closeColor(saved.pixelColor(saved.rect().center()), QColor("#ea524a"), 20));
        CHECK_MAP(plus->isVisible() && minus->isVisible());
        zoom->click();
        const QString clean = "without-buttons-" + QString(name);
        CHECK_MAP(!plus->isVisible() && capture(clean) && QImage(images.filePath(clean)) == saved);
        zoom->click();
        if (QString(name).endsWith(".png")) {
            auto bounds = QJsonDocument::fromJson(saved.text("MapBounds").toUtf8()).object();
            CHECK_MAP(bounds.value("zoom").toInt() == 3 &&
                      bounds.value("west").toDouble() > bounds.value("east").toDouble() &&
                      bounds.value("south").toDouble() < p.lat && bounds.value("north").toDouble() > p.lat);
        }
    }
    CHECK_MAP(v.atlas.grab().save(out.filePath("map-edited.png")));
    CHECK_MAP(store.remove(p.id) && !save->isEnabled() && !send->isEnabled() && !find->isEnabled());
    QTemporaryDir package;
    CHECK_MAP(package.isValid() && QDir(package.path()).mkpath("config"));
    const auto tiles = package.filePath("maparcgis/tiles");
    QImage tile(256, 256, QImage::Format_RGB32);
    tile.fill(Qt::green);
    CHECK_MAP(writeTile(tiles, 3, 5, 3, tile));
    QSettings original(package.filePath("config/video_system.ini"), QSettings::IniFormat);
    original.setValue("MapConfig/MapZoomControlShow", 0);
    original.sync();
    QSettings settings;
    settings.setValue("map/path", tiles);
    settings.remove("map/zoomControls");
    auto *reload = button("mapRefresh");
    CHECK_MAP(reload);
    reload->click();
    CHECK_MAP(!zoom->isChecked() && !plus->isVisible() && !minus->isVisible());
    zoom->click();
    reload->click();
    CHECK_MAP(zoom->isChecked() && plus->isVisible() && minus->isVisible() &&
              original.value("MapConfig/MapZoomControlShow").toInt() == 0);
    settings.remove("map/zoomControls");
    settings.remove("map/path");
    return true;
#undef CHECK_MAP
}

bool exerciseImageMap(const QString &db, const QDir &out) {
#define CHECK_PLAN(expr)                                                                                     \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Image map failed" << __LINE__ << #expr;                                          \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)
    QTemporaryDir files;
    const auto file = files.filePath("一层平面图.png");
    const auto second = files.filePath("二层平面图.jpg");
    QImage image(1000, 600, QImage::Format_RGB32);
    image.fill(QColor("#eff3f6"));
    {
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#dee5ec"), 1));
        for (int i = 0; i < 1000; i += 20) {
            p.drawLine(i, 0, i, 600);
            p.drawLine(0, i, 1000, i);
        }
        p.setFont(QFont("Sans Serif", 18));
        for (int i = 0; i < 6; ++i) {
            QRect r(40 + i % 3 * 320, 40 + i / 3 * 340, 280, 180);
            p.setBrush(i == 2 ? QColor("#c4e1da") : QColor("#d0dfea"));
            p.setPen(QPen(QColor("#587284"), 3));
            p.drawRoundedRect(r, 2, 2);
            p.drawText(r, Qt::AlignCenter, QString("A%1").arg(i + 1, 2, 10, QChar('0')));
        }
        p.drawText(42, 310, "模拟园区  /  01");
    }
    CHECK_PLAN(files.isValid() && image.save(file));
    image.fill(QColor("#bee9ee"));
    CHECK_PLAN(image.save(second));
    QFile broken(files.filePath("bad.png"));
    CHECK_PLAN(broken.open(QIODevice::WriteOnly) && broken.write("bad") == 3);
    broken.close();
    Store store(db);
    Profile p;
    p.kind = "IPC";
    p.name = "一层东门";
    p.ip = "127.0.0.1";
#ifdef Q_OS_WIN
    PreviewFeed feed;
    CHECK_PLAN(feed.start());
    p.main = feed.url("main");
    p.sub = feed.url("sub");
#endif
    CHECK_PLAN(store.save(p));
    p = store.profiles().first();
    QSqlQuery sql(store.db);
    auto value = [&](const QString &field) {
        if (!sql.exec("SELECT " + field + " FROM image_pin") || !sql.next())
            return -1;
        const auto result = sql.value(0).toInt();
        sql.finish();
        return result;
    };
    auto mouse = [](QWidget *w, QEvent::Type type, QPoint pt) {
        QMouseEvent e(type, pt, w->mapToGlobal(pt), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &e);
    };
    auto click = [&](QWidget *w, QPoint pt) {
        mouse(w, QEvent::MouseButtonPress, pt);
        mouse(w, QEvent::MouseButtonRelease, pt);
    };
    auto prompt = [](bool yes, std::function<void()> action) {
        bool shown = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("Expected a map confirmation");
            shown = box->defaultButton() == box->button(QMessageBox::Cancel);
            box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
        });
        timer.start(15);
        action();
        return shown;
    };
    const auto palette = qApp->palette();
    const auto style = qApp->styleSheet();
    console::theme();
    {
        ImageMap page(store);
        page.resize(1180, 775);
        page.show();
        QApplication::processEvents();
        auto button = [&](const char *name) {
            auto *b = page.findChild<QPushButton *>(name);
            return b && b->isVisible() ? b : nullptr;
        };
        auto *add = button("imageMapAdd"), *folder = button("imageMapFolder"),
             *forget = button("imageMapForget");
        auto *place = button("imageMapPlace"), *remove = button("imageMapRemove"),
             *video = button("imageMapVideo");
        auto *canvas = page.findChild<QWidget *>("imageMapCanvas");
        auto *maps = page.findChild<QListWidget *>("imageMapList");
        auto *devices = page.findChild<QComboBox *>("imageMapDevice");
        auto *status = page.findChild<QLabel *>("imageMapStatus");
        CHECK_PLAN(add && folder && forget && place && remove && video && canvas && maps && devices &&
                   status);
        CHECK_PLAN(!place->isEnabled() && !video->isEnabled() && devices->currentData().toInt() == p.id);
        auto browse = [&](QPushButton *b, const QString &path) {
            QTimer timer;
            timer.setSingleShot(true);
            QObject::connect(&timer, &QTimer::timeout, [&] {
                auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    qFatal("Missing image map chooser");
                if (path.isEmpty())
                    return dialog->reject();
                dialog->setDirectory(files.path());
                if (b == add) {
                    dialog->selectFile(path);
                    if (auto *edit = dialog->findChild<QLineEdit *>("fileNameEdit"))
                        edit->setText(path);
                }
                QMetaObject::invokeMethod(dialog, "accept");
                if (dialog->isVisible())
                    dialog->reject();
            });
            timer.start(40);
            b->click();
            QApplication::processEvents();
        };
        browse(add, {});
        browse(add, broken.fileName());
        CHECK_PLAN(maps->count() == 0 && status->text().contains("跳过 1"));
        browse(add, file);
        CHECK_PLAN(maps->count() == 1 && place->isEnabled() && !maps->item(0)->icon().isNull());
        const auto at = canvas->rect().center();
        const auto moved = at + QPoint(116, 0);
        place->click();
        click(canvas, {0, 1});
        CHECK_PLAN(place->isChecked() && value("count(*)") == 0);
        place->click();
        CHECK_PLAN(!place->isChecked());
        place->click();
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(canvas, &escape);
        CHECK_PLAN(!place->isChecked() && value("count(*)") == 0);
        place->click();
        click(canvas, at);
        CHECK_PLAN(!place->isChecked() && video->isEnabled() && qAbs(value("x") - 500) < 3);
        mouse(canvas, QEvent::MouseButtonPress, at);
        mouse(canvas, QEvent::MouseMove, moved);
        mouse(canvas, QEvent::MouseButtonRelease, moved);
        CHECK_PLAN(value("x") > 600 && qAbs(value("y") - 300) < 3);
        auto edit = [&](const char *name, double val) {
            auto *spin = page.findChild<QDoubleSpinBox *>(name);
            if (!spin || !spin->isVisible() || !spin->isEnabled())
                qFatal("Image map field disabled");
            spin->setValue(val);
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(spin, &enter);
            return spin->value();
        };
        CHECK_PLAN(edit("imageMapScale", 0) == 1 && edit("imageMapScale", .5) == .5);
        edit("imageMapDiameter", 280);
        edit("imageMapHeading", 30);
        edit("imageMapAngle", 72);
        CHECK_PLAN(value("angle") == 72 && value("diameter") == 280 && value("heading") == 30);
        QList<int> actions;
        QObject::connect(&page, &ImageMap::selected, [&](const Profile &device, int action) {
            if (device.id == p.id && device.ip == p.ip)
                actions << action;
        });
        QSettings settings;
#ifdef Q_OS_WIN
        auto verify = [&](const QString &url) {
            auto *popup = preview(page);
            if (!popup)
                return false;
            auto *channel = popup->findChild<media::Channel *>("mapPreviewChannel");
            if (!channel || (!media::tool("ffmpeg").isEmpty() && channel->source().location != url))
                return false;
            return popup->close();
        };
#endif
        settings.setValue("desktop/stream", 1);
        video->click();
#ifdef Q_OS_WIN
        CHECK_PLAN(verify(p.main));
#endif
        settings.setValue("desktop/stream", 2);
        mouse(canvas, QEvent::MouseButtonDblClick, moved);
#ifdef Q_OS_WIN
        CHECK_PLAN(verify(p.sub));
#endif
        settings.setValue("desktop/stream", 0);
        settings.setValue(QString("access/profile-%1/sub").arg(p.id), true);
        video->click();
#ifdef Q_OS_WIN
        CHECK_PLAN(verify(p.sub) && actions.isEmpty());
#else
        CHECK_PLAN(actions == QList<int>({2, 3, 3}));
#endif
        browse(folder, {});
        browse(folder, files.path());
        CHECK_PLAN(maps->count() == 2 && maps->currentRow() == 1 && !video->isEnabled());
        auto move = [&] {
            place->click();
            click(canvas, at);
        };
        CHECK_PLAN(prompt(false, move) && !video->isEnabled() && value("image") == 1);
        CHECK_PLAN(prompt(true, move) && video->isEnabled() &&
                   value("image") == maps->currentItem()->data(Qt::UserRole).toInt());
        CHECK_PLAN(prompt(false, [&] { remove->click(); }) && value("count(*)") == 1);
        CHECK_PLAN(prompt(true, [&] { remove->click(); }) && value("count(*)") == 0 &&
                   store.profiles().size() == 1);
        move();
        CHECK_PLAN(prompt(false, [&] { forget->click(); }) && maps->count() == 2);
        CHECK_PLAN(prompt(true, [&] { forget->click(); }) && maps->count() == 1 && value("count(*)") == 0);
        CHECK_PLAN(QFile::exists(second) && !video->isEnabled());
        browse(folder, files.path());
        click(maps->viewport(), maps->visualItemRect(maps->item(0)).center());
        CHECK_PLAN(maps->currentRow() == 0);
        place->click();
        click(canvas, moved);
        edit("imageMapDiameter", 280);
        edit("imageMapHeading", 30);
        edit("imageMapAngle", 72);
        CHECK_PLAN(sql.exec("PRAGMA query_only=on"));
        move();
        CHECK_PLAN(value("x") > 600 && status->text().contains("失败") && sql.exec("PRAGMA query_only=off"));
        Profile other = p;
        other.id = 0;
        other.name = "一层西门";
        other.ip = "127.0.0.2";
        CHECK_PLAN(store.save(other) && devices->count() == 2);
        devices->setCurrentIndex(devices->findText(other.name));
        CHECK_PLAN(!video->isEnabled());
        place->click();
        click(canvas, at - QPoint(165, 0));
        CHECK_PLAN(video->isEnabled() && value("count(*)") == 2);
        click(canvas, moved);
        CHECK_PLAN(devices->currentData().toInt() == p.id && video->isEnabled());
        CHECK_PLAN(QFile::remove(file));
    }
    {
        Store reopened(db);
        ImageMap page(reopened);
        page.resize(1250, 780);
        page.show();
        QApplication::processEvents();
        auto *maps = page.findChild<QListWidget *>("imageMapList");
        auto *video = page.findChild<QPushButton *>("imageMapVideo");
        auto *canvas = page.findChild<QWidget *>("imageMapCanvas");
        CHECK_PLAN(maps->count() == 2 && maps->currentRow() == 0 && video->isEnabled());
        CHECK_PLAN(page.findChild<QDoubleSpinBox *>("imageMapScale")->value() == .5 &&
                   page.findChild<QDoubleSpinBox *>("imageMapAngle")->value() == 72);
        CHECK_PLAN(page.grab().save(out.filePath("image-map.png")));
        int opens = 0;
        QObject::connect(&page, &ImageMap::selected, [&](const Profile &, int) { ++opens; });
        const auto point =
            canvas->rect().center() + QPoint(qRound((value("x") - 500) * canvas->width() / 1000.), 0);
        mouse(canvas, QEvent::MouseButtonDblClick, point);
#ifdef Q_OS_WIN
        CHECK_PLAN(!opens && preview(page) && preview(page)->close());
        auto unchanged = [&] { return !opens && !preview(page); };
#else
        CHECK_PLAN(opens == 1);
        auto unchanged = [&] { return opens == 1; };
#endif
        page.hide();
        reopened.permissions = 4;
        page.show();
        QApplication::processEvents();
        CHECK_PLAN(!video->isEnabled() && !page.findChild<QPushButton *>("imageMapAdd")->isEnabled());
        mouse(canvas, QEvent::MouseButtonDblClick, point);
        CHECK_PLAN(unchanged() && reopened.remove(p.id) && value("count(*)") == 1);
        reopened.permissions = 127;
        page.hide();
        page.show();
        QApplication::processEvents();
        CHECK_PLAN(video->isEnabled());
        const int other = reopened.profiles().first().id;
        CHECK_PLAN(store.remove(other) && value("count(*)") == 0);
        video->click();
        CHECK_PLAN(unchanged() && !video->isEnabled());
    }
    qApp->setStyleSheet(style);
    qApp->setPalette(palette);
    return true;
#undef CHECK_PLAN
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
    auto *style = v.atlas.findChild<QComboBox *>("cboxMapStyle");
    if (!style || style->isEnabled())
        return false;
    v.atlas.setMapCore(6);
    QApplication::processEvents();
    if (!online->isChecked() || credit->text() != "模拟 XYZ" || paths.size() != requests)
        return false;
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
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, work.filePath("system"));
    app.setOrganizationName("CameraWorkbenchTests");
    app.setApplicationName("OfflineAtlas");
    Store store(work.filePath("map.sqlite"));
    if (!store.error.isEmpty())
        return 3;
    QSettings settings;
    settings.remove("map");
    {
        View view(store, out);
        if (!geographical(view.capture("world-z3", 3, reported)) || !view.level->toolTip().contains("XYZ"))
            return 4;
        view.grid->click();
        if (!numberedGrid(view.capture("grid-z3", 3, reported)) || view.level->toolTip().contains("XYZ"))
            return 5;
        view.offline->click();
        if (!geographical(view.capture("world-restored-z3", 3, reported)))
            return 6;
    }

    if (!exerciseSources(store, out))
        return 19;
    qInfo() << "PASS MapCore 4/6/8, style 0/1/2, overlays, fallback, refresh, lazy INI and legacy path";
    if (!exerciseOnline(store, out))
        return 15;
    qInfo() << "PASS loopback online XYZ, attribution, refresh, invalid replies, fallback, custom home";
    settings.remove("map");
    if (!exerciseEditing(work.filePath("edit.sqlite"), out))
        return 17;
    qInfo() << "PASS map controls, local coordinates, concurrent edit, read-only failure, reload, JPEG/PNG and bounds";
    if (!exerciseImageMap(work.filePath("plans.sqlite"), out))
        return 18;
    qInfo() << "PASS image maps, imports, drag, preview, scale, sectors, permissions, deletion and reopen";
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
        settings.remove("map");
        settings.setValue("map/path", local);
        View view(store, out);
        for (int z : {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19})
            if (view.capture(QString("local-z%1").arg(z), z, z == 3 ? reported : original).isNull())
                return 14;
        // Optional read-only check against the operator's original installation.
        const QDir package(local);
        if (package.exists("maparcgis/tiles") && package.exists("maptian/tiles_vec_w") &&
            package.exists("mapgoogle/tiles")) {
            for (auto [id, sub] : QList<QPair<int, QString>>{
                     {4, "maptian/tiles_vec_w"}, {6, "mapgoogle/tiles"}, {8, "maparcgis/tiles"}}) {
                view.atlas.setMapCore(id);
                auto image = view.capture(QString("local-core-%1").arg(id), 12, original);
                if (image.isNull() || view.map->property("tileRoot").toString() != package.filePath(sub))
                    return 20;
                qInfo() << "PASS read-only installed map" << id << sub;
            }
        }
    }
    qInfo() << "PASS Atlas world coverage, grid labels, sparse tiles, parent crops and child priority";
    return 0;
}
