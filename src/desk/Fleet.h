#pragma once
#include "tofu/Location.h"
#include <QtWidgets>
#include "Store.h"

class Fleet final : public QWidget {
    Q_OBJECT
  public:
    explicit Fleet(Store &s, quint16 discoveryFixture = 0);
    void setKindFilter(const QString &kind);
    void setTablePolicy(int policy);
    std::function<bool(int)> profileInUse;
  signals:
    void selected(const Profile &profile, int action);

  private:
    Store &store;
    QLineEdit *search, *vendor, *model, *note;
    QCheckBox *enabled;
    QList<Profile> visibleRecords() const;
    void report(int mode);
    void resetEditor();

    QTreeWidget *tree;
    QComboBox *kind, *filter, *ipcType, *direction, *recorder;
    QPushButton *save, *remove;
    QLabel *hint;
    QJsonObject baseline, record;
    bool conflict = false;
    bool dirty() const;
    bool canDiscard();
    int selectedId() const;
    QSet<int> selectedIds() const;
    int tablePolicy = 0;
    void updateActions();
    QLineEdit *name, *host, *group, *primary, *secondary;
    QSpinBox *port, *data;
    QDoubleSpinBox *lat, *lon;
    QCheckBox *located;
    int id = 0;
    void fill(const Profile &p);
    void selectRecorder(const QString &name);
    void refresh();
    void route(int action);
    Profile editor() const;
};

class Atlas final : public QWidget {
    Q_OBJECT
  public:
    explicit Atlas(Store &s, bool deferLocal = false, QWidget *imageView = nullptr);
    void enableImageView(bool enabled);
    int mapCore() const { return currentCore; }
    void setMapCore(int core);
    void loadLocalOnce();
    void setHome(double longitude, double latitude, int level);
    void resetHome();
    void locate(const Profile &p);
    void showLocation(double longitude, double latitude, int zoom);
    void setPositionSession(const QString &ip, int port);
    void positionResult(const QString &ip, int port, const QString &text, bool pending);
    static QPointF project(double lat, double lon);
    static QPointF unproject(QPointF world);
  signals:
    void selected(const Profile &profile, int action);
    void positionRequested(const QString &ip, int port, double longitude, double latitude,
                           const tofu::LocationOptions &options = {});
    void mapCoreChanged(int core);

  private:
    int currentCore = 8;
    std::function<void(bool)> loadSources;
    QString positionHost;
    int positionPort = 0;
    quint64 positionEpoch = 0;
    bool positionPending = false;
    std::function<void()> updateButtons;
    QLabel *positionStatus = nullptr;
    bool pendingLocal = false;
    class TileCanvas *canvas;
};
