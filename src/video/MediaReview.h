#pragma once

#include "VideoChannel.h"
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDateEdit;
class QLabel;
class QPushButton;
class QSlider;
class QTableWidget;

namespace media {

class Review final : public QWidget {
  public:
    explicit Review(QWidget *parent = nullptr);
    void setFolder(const QString &directory);
    void setTool(const QString &path) { preferred = path; }
    QImage previewFrame() const { return current; }
    void refresh();
    void stop();

  private:
    void open(const QString &path);
    void play(qint64 ms);
    void pause();
    void changeRow(int increment);
    void updateTime();
    void resizeEvent(QResizeEvent *event) override;
    void draw(const QImage &image);

    Channel channel;
    QProcess probe;
    QString folder, preferred, location;
    QImage current;
    qint64 duration = 0, position = 0;
    bool video = false;
    QLabel *path, *surface, *notice, *clock;
    QTableWidget *files;
    QDateEdit *day;
    QCheckBox *byDay;
    QComboBox *kind, *rate;
    QPushButton *toggle;
    QSlider *progress;
};
} // namespace media
