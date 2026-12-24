#pragma once

#include "Store.h"
#include <QWidget>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class ImageMapCanvas;

class ImageMap final : public QWidget {
    Q_OBJECT
  public:
    explicit ImageMap(Store &store, QWidget *parent = nullptr);
  signals:
    void selected(const Profile &profile, int action);

  protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

  private:
    Store &store;
    ImageMapCanvas *canvas;
    QListWidget *maps;
    QComboBox *devices;
    QDoubleSpinBox *scale, *diameter, *heading, *angle;
    QPushButton *add, *folder, *forget, *place, *remove, *video;
    QLabel *status;
    bool initialized = false;
    int mapId = 0;
    quint64 revision = 0;
    bool editable() const;
    bool initialize();
    void importFiles(const QStringList &paths);
    void loadList(int chosen);
    void selectMap();
    void refreshDevices();
    void updateControls();
    void showDetails();
    void preview(int id);
    void setPoint(int id, QPoint pixel);
    void changeScale();
    void changeSector();
    void message(const QString &text);
};
