#pragma once

#include <QString>

namespace maps {
// Original identifiers are item data, not the positions in cboxMapCore.
enum Core { Tiandi = 4, Google = 6, ArcGis = 8 };
enum Style { Street = 0, Satellite = 1, Hybrid = 2 };

inline bool supported(int core) {
    return core == Tiandi || core == Google || core == ArcGis;
}
inline int defaultStyle(int core) {
    return core == ArcGis ? Satellite : Street;
}

struct Layers {
    QString base, labels, note;
};

struct Catalog {
    QString root; // The installation root, or a plain XYZ directory.
    bool package = false;
    int selectedCore = 0;
    int selectedStyle = -1;
    QString config() const;
    int initialCore() const;
    Layers layers(int core, int style) const;
};

Catalog inspect(const QString &path);
Catalog local();
} // namespace maps
