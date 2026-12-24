#pragma once
#include <QCache>
#include <QImage>
#include <QPixmap>
#include <QSqlDatabase>

// Geographic JPEG overview, with optional higher-resolution Web Mercator layers.
class WorldLayer {
  public:
    WorldLayer();
    ~WorldLayer();
    WorldLayer(const WorldLayer &) = delete;
    WorldLayer &operator=(const WorldLayer &) = delete;
    const QPixmap *tile(int level, int column, int row);
    int lastLevel() const { return highest; }

  private:
    QImage overview;
    QCache<quint64, QPixmap> cache{128};
    QSqlDatabase db;
    int highest = 4;
    QImage render(int level, int column, int row);
};
