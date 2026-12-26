#pragma once
#include <QJsonObject>
#include <QScrollArea>
#include <QTimer>
#include <functional>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QCheckBox;
class QComboBox;

namespace tofu {
class ImageControls;
class ProtocolPanel final : public QScrollArea {
  public:
    struct Session {
        QString endpoint;
        int generation, authorization;
        quint64 fresh;
        bool admin;
    };
    explicit ProtocolPanel(std::function<Session()> session,
                           std::function<bool(int, const QJsonObject &)> send);
    void edit(int target, const QString &hex);
    void reset();
    void onAck(int status);
    void onReport(int type, const QJsonObject &obj, quint64 packet);
    bool vendorTiming() const;

  private:
    std::function<Session()> current;
    std::function<bool(int, const QJsonObject &)> transmit;
    ImageControls *image;
    QTimer expiry, pending, loop;
    int iterations = 0;
    void stopLoop();
    quint64 threshold = 0;
    QCheckBox *vendor;
    QComboBox *route;
    QLineEdit *input, *visible, *infrared;
    QPlainTextEdit *preview;
    QLabel *range, *model, *ack, *status, *readout;
    QPushButton *query, *apply;
    QJsonObject requested;
    QJsonObject serial() const;
    void refresh();
    void sendOnce(int type, const QJsonObject &value);
    void queryFocal();
    void applyFocal();
    void setPending(bool active);
    void hideEvent(QHideEvent *event) override;
};
} // namespace tofu
