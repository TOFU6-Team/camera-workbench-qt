#pragma once

#include <QImage>
#include <QTimer>
#include <QWidget>
#include <functional>

class QDialog;
class QLabel;
class QLineEdit;
class QSlider;
class QPushButton;
class QTableWidget;
class QVBoxLayout;
class Panorama;

// Only fixed camera operations enter this controller. The monitor owns no network socket.
class CameraTools final : public QObject {
    Q_OBJECT
  public:
    CameraTools(QWidget *owner, QVBoxLayout *motion, QVBoxLayout *view, QLabel *mosaic, QSlider *speed,
                QLabel *speedText);
    std::function<bool(int, const QByteArray &)> submit;
    std::function<bool(const QByteArray &)> emergencyStop;
    std::function<QImage()> image;
    void refresh(QString ip, int head, int camera, bool ready, QByteArray pose, bool fresh);
    // -1 = no profile direction, 0 = normal, 1 = reverse. Channel changes invalidate old views.
    void setScanDirection(const QString &ip, int channel, int direction);
    bool receive(int code, const QByteArray &data, const QString &error);
    bool busy() const { return active != Idle; }
    void interrupt(bool endSession = false);
    void cancelConfirmation() { ++revision; }
    void setWiper(bool on);

  signals:
    void transmissionRequested(int target, const QString &hex, const QString &host);
    void stateChanged();
    void activity(const QString &message);

  private:
    bool eventFilter(QObject *target, QEvent *event) override;
    enum Operation { Idle, Preset, Calibrate, Query, Speed, Scan, Wiper, FocusMode, PodSetting };
    void makePodDialog();
    bool confirm(const QString &message);
    void dispatch(int code, const QByteArray &data);
    void finish(const QString &message);
    void updateButtons();
    void calibrationStep();
    void restoreRows();
    void showPresetMark(int row);
    QString presetMark(int number) const;
    QWidget *panel;
    QTableWidget *presets, *queryTable;
    QLabel *zoomLabel;
    QLineEdit *feedback;
    QSlider *zoom;
    QPushButton *calibrate, *focusMode;
    QPushButton *diagnostics, *podButton;
    QDialog *pod;
    QLabel *podStatus, *podIdentity;
    QWidget *podFields;
    Panorama *scanner;
    QTimer delay;
    Operation active = Idle;
    QString address, label;
    QString scanAddress;
    int scanChannel = -1, scanDirection = -1;
    int ptzId = -1, lensId = -1, pending = 0, step = 0, confirmedSpeed = 1;
    int presetRow = -1, presetNumber = 0, presetColumn = 0;
    quint64 revision = 0;
    bool enabled = false;
};
