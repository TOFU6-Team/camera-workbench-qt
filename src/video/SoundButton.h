#pragma once

#include <QToolButton>

class QCheckBox;
class QFrame;
class QLabel;
class QPushButton;
class QSlider;

namespace media {
class SoundButton final : public QToolButton {
    Q_OBJECT
  public:
    explicit SoundButton(const QString &name, QWidget *parent);
    int level() const;
    void setChannel(bool active, bool enabled, bool recording);
    void setInfo(const QString &text);
    void dismiss();

  signals:
    void levelChanged(int value);
    void channelToggled(bool on);

  protected:
    void paintEvent(QPaintEvent *event) override;

  private:
    void updateLevel();
    QString key;
    QFrame *popup;
    QSlider *volume;
    int gain = 100;
    QPushButton *mute;
    QLabel *value, *info;
    QCheckBox *channel = nullptr;
};
} // namespace media
