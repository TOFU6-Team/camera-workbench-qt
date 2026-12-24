#pragma once
#include <QMap>
#include <QScrollArea>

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
    void present(const QString &address, bool matched, bool busy, int algorithm,
                 const QMap<int, QByteArray> &readings, int changed);
    void showStatus(const QString &text);
    void showWarning(const QString &text);
    QSpinBox *velocity, *addressId;

  signals:
    void refresh();
    void modify(int code, const QList<int> &values);
    void moveLens(int direction);
    void releaseLens();
    void parameters();
    void overview();
    void regions();
    void fenceRequested();
    void drawFenceRequested();

  protected:
    bool event(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void hideEvent(QHideEvent *e) override;

  private:
    QTableWidget *readingsTable = nullptr;
    QTableWidget *positions;
    QPushButton *record;
    QLabel *mosaic;
    QLabel *info, *telemetry, *warning;
    QComboBox *mode, *picture;
    QCheckBox *categories[4];
    QSpinBox *wiper;
    QButtonGroup *gate;
    QWidget *disc;
    QPushButton *summary, *query, *fence, *drawFence, *writeMode, *writeClasses, *writePicture, *writeWiper;
    QPushButton *zoomIn, *zoomOut;
    QString previousAddress;
    bool wasMatched = false;
};
