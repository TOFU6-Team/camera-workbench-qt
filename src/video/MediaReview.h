#pragma once

#include "VideoChannel.h"
#include <QWidget>

class QBoxLayout;
class QCheckBox;
class QComboBox;
class QDateEdit;
class QLabel;
class QPushButton;
class QSlider;
class QTableWidget;

namespace media {

class Review final : public QWidget {
    Q_OBJECT
  public:
    explicit Review(QWidget *parent = nullptr);
    void setFolder(const QString &directory);
    void setTool(const QString &path) { preferred = path; }
    QImage previewFrame() const { return current; }
    void refresh();
    void stop();
    void clearMedia();

  signals:
    void showStatistics();

  private:
    void open(const QString &path);
    void play(qint64 ms);
    void pause();
    void changeRow(int increment);
    void updateTime();
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void draw(const QImage &image);

    Channel channel;
    QProcess probe;
    QString folder, preferred, location;
    QImage current;
    qint64 duration = 0, position = 0;
    bool video = false, exporting = false;
    QBoxLayout *controls;
    QWidget *rail;
    QLabel *path, *surface, *notice, *clock, *end, *total;
    QTableWidget *files;
    QDateEdit *day, *until;
    QCheckBox *byDay;
    QComboBox *kind, *rate, *channelNumber;
    QPushButton *toggle, *save;
    QSlider *progress;
};
} // namespace media
