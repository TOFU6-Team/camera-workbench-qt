#pragma once
#include "PanoramaStrip.h"
#include <QDialog>
#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QVariant>
#include <functional>

class QSpinBox;
class QCheckBox;
class QDoubleSpinBox;
class QComboBox;
class QLabel;
class QPushButton;

class Panorama final : public QDialog {
    Q_OBJECT
  public:
    explicit Panorama(QWidget *parent, QLabel *thumbnail);
    std::function<QImage()> image;
    bool running() const { return state != Idle; }
    void setReady(bool ready);
    void telemetry(const QByteArray &pose);
    void clearDevice(int direction = -1);
    bool canBegin() const;
    void acknowledge();
    void stop(const QString &message, bool acknowledged = false);
    void begin(int head);
    bool canAim() const;
    void aim(int heading);

  signals:
    void aimRequested(int heading);
    void startRequested(const QString &parameters);
    void packet(const QByteArray &bytes);
    void stopped(const QString &message, bool acknowledged);

  protected:
    void hideEvent(QHideEvent *event) override;
    bool event(QEvent *event) override;
    bool eventFilter(QObject *target, QEvent *event) override;

  private:
    enum State { Idle, AlignPan, AlignTilt, Settling, Sweeping, Braking, Pointing };
    void tick();
    double scope() const;
    bool fresh() const;
    QVariantList scanSettings() const;
    QVariantList confirming;
    void updateControls();
    void drawPreview();
    void selectPoint(const QPointF &position);
    bool completed = false, capturedReverse = false;
    double origin = 0, capturedFov = 0, capturedPitch = 0, capturedScope = 0;
    int destination = 0;
    quint64 observations = 0, beforePoint = 0;
    QComboBox *clickMode;
    void position();
    void move(State phase, const QByteArray &payload);
    bool capture(double angle);
    State state = Idle;
    int head = 0, zoom = 0, startZoom = 0, frameCount = 0, cycles = 0;
    double pan = 0, tilt = 0, lastPan = 0, travel = 0, lastCapture = 0, singleArc = 360;
    QElapsedTimer poseTime, timeout, motion, interval;
    QTimer pulse;
    PanoramaStrip strip;
    double lapOffset = 0;
    bool seamSeen = false;
    QSize frameSize, inputSize;
    QWidget *options;
    QLabel *preview, *thumbnail, *status;
    QDoubleSpinBox *pitch, *yaw, *rate, *fov, *arc;
    QSpinBox *speed, *overlap;
    QComboBox *mode;
    QCheckBox *reverse;
    QPushButton *start, *halt, *save, *current;
    bool ready = false, waiting = false;
};
