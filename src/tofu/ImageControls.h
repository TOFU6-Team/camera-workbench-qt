#pragma once

#include "ProtocolPanel.h"
#include <QGroupBox>

namespace tofu {

// The selection index sent by TJSON Inspector is not the combined band/category
// code in ImageSetting. Keep this device-side selector independent of local AI.
class ImageControls final : public QGroupBox {
  public:
    using Session = ProtocolPanel::Session;
    ImageControls(QLabel *modelLabel, std::function<Session()> session,
                  std::function<bool(int, const QJsonObject &)> send);
    bool observe(const QJsonObject &report, quint64 packet);
    void reset();
    void cancelRead();
    bool busy() const { return timeout.isActive() || confirming; }

  private:
    const std::function<Session()> current;
    const std::function<bool(int, const QJsonObject &)> transmit;
    QTimer timeout, fresh;
    QComboBox *setting, *choice;
    QLabel *modelLabel, *details, *status;
    QString lastReportTime;
    void clearReadback();
    QPlainTextEdit *preview;
    QPushButton *read, *apply;
    Session source{};
    bool confirming = false;
    int expectedType = 0, expectedValue = -1;
    int reportedModel = -1, reportedPip = -1;
    void options();
    void draft();
    void query();
    void write();
    void pending(bool active);
    int type() const;
    int selection() const;
    int reported() const;
    bool sameSession() const;
    QJsonObject payload() const;
};
} // namespace tofu
