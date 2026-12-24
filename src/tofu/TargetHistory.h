#pragma once

#include "Stream.h"
#include <QtWidgets>
#include <array>
#include <functional>

namespace tofu {
// Device daily totals live only in this window. They are unrelated to per-frame AIInfo.
class TargetHistory final : public QDialog {
    using Row = std::array<int, 4>;
    using Days = QMap<QDate, QList<Row>>;
    QDateEdit *first = new QDateEdit(QDate::currentDate()), *last = new QDateEdit(QDate::currentDate());
    QPushButton *fetch = new QPushButton("读取设备记录"), *save = new QPushButton("导出 CSV…");
    QTableWidget *table = new QTableWidget(0, 6);
    QLabel *note = new QLabel;
    QTimer timeout{this};
    QString host;
    QByteArray csv;
    bool expired = false;

    void clearResult(const QString &text) {
        table->setRowCount(0);
        csv.clear();
        save->setEnabled(false);
        note->setText(text);
    }
    void finish(const QString &text) {
        timeout.stop();
        first->setEnabled(true);
        last->setEnabled(true);
        fetch->setEnabled(!host.isEmpty() && !expired);
        note->setText(text);
    }
    bool parse(const QJsonArray &content, Days &days) const {
        static const QRegularExpression number("^[0-9]{1,10}\\z");
        for (const auto &item : content) {
            const auto object = item.toObject();
            const auto raw = object.value("date").toString();
            const auto date = QDate::fromString(raw, "yyyyMMdd");
            const auto counts = object.value("count").toArray();
            if (!date.isValid() || date.toString("yyyyMMdd") != raw || date < first->date() ||
                date > last->date() || days.contains(date) || counts.size() != 24)
                return false;
            auto &hours = days[date];
            for (const auto &hour : counts) {
                const auto fields = hour.toString().split(',');
                if (fields.size() != 4)
                    return false;
                Row row{};
                for (int i = 0; i < 4; ++i) {
                    const auto text = fields.at(i).trimmed();
                    bool ok = false;
                    row[i] = text.toInt(&ok);
                    if (!ok || !number.match(text).hasMatch())
                        return false;
                }
                hours.append(row);
            }
        }
        return true;
    }

  public:
    TargetHistory(QWidget *parent, std::function<QString()> paired,
                  std::function<bool(const QJsonObject &)> send)
        : QDialog(parent) {
        setObjectName("tofuHistory");
        setWindowTitle("设备历史统计 · 8089");
        resize(700, 475);
        auto *body = new QVBoxLayout(this);
        body->addWidget(new QLabel("按设备日期查看小时计数。原版默认关闭此功能，类别含义由设备定义。"));
        auto *line = new QHBoxLayout;
        first->setObjectName("tofuHistoryStart");
        last->setObjectName("tofuHistoryEnd");
        fetch->setObjectName("tofuHistoryRead");
        save->setObjectName("tofuHistoryExport");
        note->setObjectName("tofuHistoryStatus");
        table->setObjectName("tofuHistoryRows");
        for (auto *edit : {first, last}) {
            edit->setDisplayFormat("yyyy-MM-dd");
            edit->setCalendarPopup(true);
            connect(edit, &QDateEdit::dateChanged, this, [this] {
                if (!host.isEmpty() && !expired)
                    clearResult(host + " · 选择起止日期后读取");
            });
        }
        line->addWidget(first);
        line->addWidget(new QLabel("至"));
        line->addWidget(last);
        line->addStretch();
        line->addWidget(fetch);
        line->addWidget(save);
        body->addLayout(line);
        table->setHorizontalHeaderLabels({"日期", "小时", "Class1", "Class2", "Class3", "Class4"});
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();
        table->setAlternatingRowColors(true);
        body->addWidget(table);
        body->addWidget(note);
        timeout.setObjectName("tofuHistoryTimeout");
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this, [this] {
            // No transaction ID is available to distinguish a late reply on this socket.
            expired = true;
            finish("读取超时。请重连数据通道后重试。");
        });
        connect(fetch, &QPushButton::clicked, this, [this, paired, send] {
            if (host.isEmpty() || host != paired())
                return detach();
            clearResult(host + " · 正在读取…");
            const auto span = first->date().daysTo(last->date());
            if (span < 0 || span >= 366)
                return finish("请按日期顺序选择，单次最多显示 366 天。");
            first->setEnabled(false);
            last->setEnabled(false);
            fetch->setEnabled(false);
            timeout.start(10000);
            if (!send({{"ControlType", "TargetCount"},
                       {"StartDate", first->date().toString("yyyyMMdd")},
                       {"EndDate", last->date().toString("yyyyMMdd")}}))
                finish("发送失败，请检查数据通道。");
        });
        connect(save, &QPushButton::clicked, this, [this] {
            const auto bytes = csv;
            const auto path =
                QFileDialog::getSaveFileName(this, "导出设备小时统计", "device-hourly.csv", "CSV (*.csv)");
            if (!path.isEmpty() && !bytes.isEmpty() && csv == bytes)
                note->setText(writeFile(path, bytes, false) ? "已导出 " + path : "导出失败");
        });
        detach();
    }
    void detach(bool newSocket = false) {
        expired = !newSocket && (expired || timeout.isActive());
        host.clear();
        clearResult({});
        finish("请先通过同一 IP 登录控制通道并联接图像数据。");
    }
    void bind(const QString &address) {
        if (address != host) {
            detach();
            host = address;
            if (!host.isEmpty())
                finish(expired ? "上次查询已中断。请重连数据通道后重试。" : host + " · 选择起止日期后读取");
        }
    }
    void receive(const QString &address, const QJsonObject &obj) {
        if (!timeout.isActive() || host.isEmpty() || address != host)
            return;
        const auto content = obj.value("Content");
        if (!content.isArray() || obj.contains("Error") || obj.contains("Result"))
            return finish("设备拒绝或应答格式不受支持。");
        if (content.toArray().isEmpty())
            return finish("设备未返回记录。");
        Days days;
        if (!parse(content.toArray(), days))
            return finish("记录格式错误。请核对日期和每小时四列计数。");
        csv = "DeviceIP,Date,Hour,Class1,Class2,Class3,Class4\r\n";
        table->setRowCount(int(days.size()) * 24);
        int index = 0;
        for (auto it = days.cbegin(); it != days.cend(); ++it) {
            for (int hour = 0; hour < 24; ++hour) {
                QStringList cells{it.key().toString(Qt::ISODate), QString::number(hour)};
                for (int n : it.value().at(hour))
                    cells << QString::number(n);
                for (int col = 0; col < cells.size(); ++col)
                    table->setItem(index, col, new QTableWidgetItem(cells.at(col)));
                csv += (host + "," + cells.join(',') + "\r\n").toUtf8();
                ++index;
            }
        }
        save->setEnabled(true);
        finish(
            QString("%1 · 本次返回 %2 天，共 %3 行，未写入本机统计。").arg(host).arg(days.size()).arg(index));
    }
};
} // namespace tofu
