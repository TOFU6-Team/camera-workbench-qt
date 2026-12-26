#pragma once
#include <QMap>
#include <QScrollArea>

class CameraTools;
class QLabel;
class QTableWidget;
class QPushButton;
class QComboBox;
class QCheckBox;
class QSpinBox;
class QButtonGroup;

// The monitor and parameter pages use a single Session, cache and pending write.
class MonitorPanel final : public QScrollArea {
    Q_OBJECT
  public:
    explicit MonitorPanel(QWidget *parent);
    void present(const QString &address, bool matched, bool busy, bool loggedIn, int algorithm,
                 const QMap<int, QByteArray> &readings, int changed);
    void setIgnoreAccess(bool enabled, const QString &notice);
    void setWiperDemoAvailable(bool enabled);
    void showStatus(const QString &text);
    void showWarning(const QString &text);
    QSpinBox *velocity, *addressId, *cameraId;
    CameraTools *tools;

  signals:
    void transmissionRequested(int target, const QString &hex, const QString &host);
    void refresh();
    void acquisitionRequested();
    void modify(int code, const QList<int> &values);
    void moveLens(int direction);
    void releaseLens();
    void parameters();
    void overview();
    void regions();
    void fenceRequested();
    void drawFenceRequested();
    void ignoreRequested(bool clear);
    void referenceRequested(bool reset);

  protected:
    bool event(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void hideEvent(QHideEvent *e) override;

  private:
    QTableWidget *readingsTable = nullptr;
    QTableWidget *positions;
    QPushButton *record;
    QLabel *mosaic;
    QLabel *info, *telemetry, *warning, *ignoreStatus;
    QComboBox *mode, *picture;
    QCheckBox *categories[4];
    QSpinBox *wiper;
    QLabel *wiperLabel;
    QPushButton *wiperDemo;
    QPushButton *wiperOn, *wiperOff, *drawIgnore, *clearIgnore;
    QButtonGroup *gate;
    QWidget *disc;
    QPushButton *summary, *query, *fence, *drawFence, *writeMode, *writeClasses, *writePicture, *writeWiper;
    QPushButton *zoomIn, *zoomOut, *focusIn, *focusOut, *reference, *resetReference;
    QString previousAddress;
    int reportedMode = -1;
    bool wasMatched = false;
};
