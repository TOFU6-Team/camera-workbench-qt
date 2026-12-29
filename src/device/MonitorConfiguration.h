#pragma once

#include "DevicePage.h"
#include "DeviceWire.h"
#include "desk/Language.h"
#include <QtWidgets>
#include <functional>

// The monitor window and the standalone editor share one session. This view
// only displays confirmed replies. Opening a section must not submit a query.
class MonitorConfiguration final : public QScrollArea {
  public:
    MonitorConfiguration(DevicePage *live, const std::function<void(int)> &open) : controller(live) {
        setObjectName("monitorSettingsCatalog");
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        auto *body = new QWidget;
        grid = new QGridLayout(body);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(8);
        grid->setSizeConstraint(QLayout::SetMinimumSize);
        const bool en = ui::english();
        const QList<QPair<QString, QList<int>>> sections = {
            {en ? "PTZ and tracking" : "云台与跟踪", {0x0D08, 0x0B11, 0x0B0D, 0x0B23, 0x0B42, 0x0B17}},
            {en ? "Encoding and network" : "编码与网络", {0x0E0E, 0x0B13, 0x0B29, 0x0B38, 0x0B31}},
            {en ? "Image and detection" : "图像与识别", {0x0B09, 0x0B20, 0x0B40, 0x0B27, 0x0B1E, 0x0B05, 0x0B34}},
            {en ? "System and calibration" : "系统与校准", {0x0E05, 0x0B10, 0x0B44, 0x0B25, 0x0B21}}};
        for (const auto &section : sections) {
            auto *column = new QGroupBox(section.first);
            columns.append(column);
            auto *layout = new QVBoxLayout(column);
            layout->setContentsMargins(8, 14, 8, 8);
            layout->setSpacing(5);
            for (int code : section.second) {
                const auto id = CameraWire::hex(code, 4);
                const auto title = ui::text(CameraWire::commandName(code));
                auto *link = new QPushButton(title);
                link->setObjectName("monitorParameter" + id);
                link->setAutoDefault(false);
                link->setEnabled(live != nullptr);
                link->setToolTip(id + "   " + title);
                link->setStyleSheet("text-align:left; padding:4px 8px");
                layout->addWidget(link);
                connect(link, &QPushButton::clicked, this, [open, code] { open(code); });
                if (!live)
                    continue;
                auto *label = new QLabel;
                label->setObjectName("monitorValue" + id);
                label->setTextFormat(Qt::PlainText);
                label->setIndent(6);
                label->setWordWrap(true);
                label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                label->setTextInteractionFlags(Qt::TextSelectableByMouse);
                readings.insert(code, label);
                layout->addWidget(label);
            }
            layout->addStretch();
        }
        reflow(4);
        setWidget(body);
        if (live) {
            connect(live, &DevicePage::settingsReadbackChanged, this, [this](int code) {
                if (isVisible() && readings.contains(code))
                    updateReading(code);
            });
        }
    }

  protected:
    void showEvent(QShowEvent *event) override {
        QScrollArea::showEvent(event);
        for (int code : readings.keys())
            updateReading(code);
    }

    void resizeEvent(QResizeEvent *event) override {
        QScrollArea::resizeEvent(event);
        const int minimum = ui::english() ? 247 : 217;
        const int available = width() - verticalScrollBar()->sizeHint().width();
        reflow(available >= 4 * minimum ? 4 : available >= 2 * minimum ? 2 : 1);
    }

  private:
    void updateReading(int code) {
        const auto values = controller->settingReadback(code);
        readings.value(code)->setText(values.isEmpty() ? (ui::english() ? "Not read" : "未读取")
                                                      : values.join('\n'));
    }
    void reflow(int count) {
        if (across == count)
            return;
        across = count;
        for (int i = 0; i < columns.size(); ++i) {
            grid->removeWidget(columns.at(i));
            grid->setColumnStretch(i, i < count ? 1 : 0);
            grid->addWidget(columns.at(i), i / count, i % count);
        }
    }
    DevicePage *controller;
    QGridLayout *grid;
    QList<QGroupBox *> columns;
    QMap<int, QLabel *> readings;
    int across = 0;
};
