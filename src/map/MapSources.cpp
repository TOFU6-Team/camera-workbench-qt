#include "MapSources.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace maps {
namespace {
QString xyz(const QString &path) {
    QDir dir(path);
    if (!path.isEmpty() && dir.exists())
        for (int z = 0; z <= 20; ++z)
            if (QFileInfo(dir.filePath(QString::number(z))).isDir())
                return dir.canonicalPath();
    return {};
}

struct Folder {
    const char *name;
    const char *street;
    const char *satellite;
    Core id;
};
const Folder folders[] = {{"maptian", "tiles_vec_w", "tiles_img_w", Tiandi},
                          {"mapgoogle", "tiles", "tiles_hybrid", Google},
                          {"maparcgis", nullptr, "tiles", ArcGis}};

bool hasTiles(const QDir &base, const Folder &folder) {
    return (folder.street && !xyz(base.filePath(folder.street)).isEmpty()) ||
           !xyz(base.filePath(folder.satellite)).isEmpty();
}
} // namespace

Catalog inspect(const QString &path) {
    if (path.isEmpty() || !QDir::isAbsolutePath(path) || !QFileInfo(path).isDir())
        return {};
    const QDir input(QDir(path).canonicalPath());
    // Recover an entire installation from the old map/path ending in maparcgis/tiles.
    // An explicitly selected provider folder takes precedence over its parent's INI.
    for (const auto &folder : folders) {
        QDir provider = input;
        const auto child = input.dirName();
        bool direct = false;
        if (child == folder.satellite || (folder.street && child == folder.street)) {
            if (!provider.cdUp())
                continue;
            direct = true;
        }
        if (provider.dirName() == folder.name && hasTiles(provider, folder)) {
            provider.cdUp();
            int style = direct ? (child == folder.satellite ? Satellite : Street) : -1;
            return {provider.canonicalPath(), true, folder.id, style};
        }
    }
    for (const auto *sub : {"MultiDevApp", "."}) {
        QDir root(input.filePath(sub));
        if (root.exists())
            for (const auto &folder : folders)
                if (hasTiles(QDir(root.filePath(folder.name)), folder))
                    return {root.canonicalPath(), true};
    }
    // Generic XYZ remains independent of the selected provider.
    auto flat = xyz(input.filePath("tiles"));
    return {flat.isEmpty() ? xyz(input.path()) : flat};
}

Catalog local() {
    const auto selected = inspect(QSettings().value("map/path").toString());
    if (!selected.root.isEmpty() || QStandardPaths::isTestModeEnabled())
        return selected;
    QDir bin(QCoreApplication::applicationDirPath());
    for (int i = 0; i <= 3; ++i) {
        const auto found = inspect(bin.absolutePath());
        if (found.package)
            return found;
        if (!bin.cdUp())
            break;
    }
    return {};
}

QString Catalog::config() const {
    if (root.isEmpty())
        return {};
    QDir dir(root);
    if (!package) {
        if (dir.dirName() != "tiles" || !dir.cdUp() || !dir.cdUp())
            return {};
    }
    const auto ini = dir.filePath("config/video_system.ini");
    return QFileInfo(ini).isFile() ? ini : QString();
}

int Catalog::initialCore() const {
    const auto ini = config();
    if (ini.isEmpty())
        return selectedCore ? selectedCore : ArcGis;
    const int id = QSettings(ini, QSettings::IniFormat)
                       .value("MapConfig/MapCore", selectedCore ? selectedCore : ArcGis)
                       .toInt();
    return supported(id) ? id : Tiandi;
}

Layers Catalog::layers(int core, int style) const {
    if (root.isEmpty())
        return {};
    if (!package)
        return {root, {}, {}};
    const auto &folder = folders[core == Tiandi ? 0 : core == Google ? 1 : 2];
    QDir dir(QDir(root).filePath(folder.name));
    const auto street = folder.street ? xyz(dir.filePath(folder.street)) : QString();
    const auto satellite = xyz(dir.filePath(folder.satellite));
    if (street.isEmpty() && satellite.isEmpty())
        return {{}, {}, "目录中没有该内核的瓦片，使用全球概览。"};
    if (core == ArcGis)
        return {satellite, {}, style == Satellite ? QString() : QString("ArcGis 离线仅有卫星图。")};
    if ((style == Street && !street.isEmpty()) || satellite.isEmpty()) {
        const auto labels = core == Tiandi ? xyz(dir.filePath("tiles_cva_w")) : QString();
        return {street, labels, style == Street ? QString() : QString("缺少卫星瓦片，显示街道图。")};
    }
    if (style == Street)
        return {satellite, {}, "缺少街道瓦片，显示卫星图。"};
    if (style == Hybrid) {
        if (core == Google)
            return {satellite, {}, "谷歌地图的离线混合图与卫星图共用瓦片。"};
        const auto labels = xyz(dir.filePath("tiles_cia_w"));
        return {satellite, labels, labels.isEmpty() ? QString("缺少影像注记，显示卫星图。") : QString()};
    }
    return {satellite, {}, {}};
}
} // namespace maps
