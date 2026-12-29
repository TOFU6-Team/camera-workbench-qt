#pragma once

#include "Stream.h"
#ifdef Q_OS_WIN
#include "desk/Language.h"
#endif
#include <QtWidgets>
#include <array>
#include <functional>

namespace tofu {
// One pending TargetCount at a time on the live socket, independent of per-frame AIInfo.
class TargetHistory final : public QDialog {
  public:
    using Row = std::array<int, 4>;
    using Days = QMap<QDate, QList<Row>>;
    using Apply = std::function<QString(const Days &, const std::function<bool()> &)>;

  private:
    QString routeIp;
    int routePort = 0, routeChannel = 0;
    std::function<bool()> valid;
    std::function<bool(const Days &)> store;
    QDate begin, end, presetFrom, presetUntil;
    QCheckBox *range = new QCheckBox("连续日期");
    QLabel *toLabel = new QLabel("至");
    QLabel *context = new QLabel;
#ifdef Q_OS_WIN
    QComboBox *channels = new QComboBox;
#endif
    QDateEdit *first = new QDateEdit(QDate::currentDate()), *last = new QDateEdit(QDate::currentDate());
    QPushButton *fetch = new QPushButton("读取设备记录"), *save = new QPushButton("导出 CSV…");
    QPushButton *apply = new QPushButton("应用到仪表盘…");
    Apply updateReport;
    Days available;
    quint64 revision = 0;
    QTableWidget *table = new QTableWidget(0, 6);
    QLabel *note = new QLabel;
    QTimer timeout{this};
    QString host;
    QByteArray csv;
    bool expired = false;

    bool bound() const {
#ifdef Q_OS_WIN
        if (routeChannel && channels->currentData().toInt() != routeChannel)
            return false;
#endif
        return !routeChannel || (host == routeIp && valid && valid());
    }
    void clearResult(const QString &text) {
        ++revision;
        available.clear();
        apply->setEnabled(false);
        table->setRowCount(0);
        csv.clear();
        save->setEnabled(false);
        note->setText(text);
    }
    void finish(const QString &text) {
        timeout.stop();
        // Invalidate the target, but keep the channel mode until the user explicitly
        // reopens the query. A fresh TCP connection alone cannot verify the route.
        if (routeChannel && (expired || !bound())) {
            valid = {};
            store = {};
            updateReport = {};
            apply->hide();
            routeIp.clear();
            routePort = 0;
            context->clear();
            context->hide();
#ifdef Q_OS_WIN
            channels->setEnabled(false);
#endif
            range->setEnabled(false);
            first->setEnabled(false);
            last->setEnabled(false);
            fetch->setEnabled(false);
            clearResult(
                expired || host.isEmpty()
                    ? "读取条件已失效。请确认控制登录，重新勾选「登录后联接 8089」，再从统计页打开读取窗口。"
                    : "数据通道已连接。请从统计页重新打开读取窗口，核对设备和通道。");
            return;
        }
        range->setEnabled(true);
#ifdef Q_OS_WIN
        channels->setEnabled(routeChannel != 0);
#endif
        first->setEnabled(true);
        last->setEnabled(true);
        fetch->setEnabled(!host.isEmpty() && !expired && bound());
        note->setText(text);
    }
    bool parse(const QJsonArray &content, Days &days) const {
        static const QRegularExpression number("^[0-9]{1,10}\\z");
        for (const auto &item : content) {
            const auto object = item.toObject();
            const auto raw = object.value("date").toString();
            const auto date = QDate::fromString(raw, "yyyyMMdd");
            const auto counts = object.value("count").toArray();
            if (!date.isValid() || date.toString("yyyyMMdd") != raw || date < begin || date > end ||
                days.contains(date) || counts.size() != 24)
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
        body->addWidget(context);
        context->hide();
        auto *line = new QHBoxLayout;
#ifdef Q_OS_WIN
        // Only the statistics read dialog has a channel selector. TargetCount
        // has no channel field, so a different choice can never be relabelled
        // as data from the one currently authenticated session.
        channels->setObjectName("tofuHistoryChannel");
        channels->setAccessibleName(ui::text("通道"));
        channels->hide();
        line->addWidget(channels);
        connect(channels, &QComboBox::currentIndexChanged, this, [this] {
            if (!routeChannel || !channels->isEnabled())
                return;
            if (!valid || !valid() || timeout.isActive())
                return detach();
            if (bound()) {
                clearResult({});
                finish(host + (ui::english() ? " · Select a date to read" : " · 选择日期后读取"));
                return;
            }
            range->setEnabled(false);
            first->setEnabled(false);
            last->setEnabled(false);
            fetch->setEnabled(false);
            clearResult((ui::english() ? QString("Only channel %1 is connected. Select it or connect the other device from the monitor.")
                                       : QString("当前仅接通通道 %1。请选择该通道，或在监控页切换设备后重新打开。"))
                            .arg(routeChannel));
        });
#endif
        first->setObjectName("tofuHistoryStart");
        last->setObjectName("tofuHistoryEnd");
        fetch->setObjectName("tofuHistoryRead");
        save->setObjectName("tofuHistoryExport");
        note->setObjectName("tofuHistoryStatus");
        note->setWordWrap(true);
        context->setObjectName("tofuHistoryContext");
        table->setObjectName("tofuHistoryRows");
        for (auto *edit : {first, last}) {
            edit->setDisplayFormat("yyyy-MM-dd");
            edit->setCalendarPopup(true);
            connect(edit, &QDateEdit::dateChanged, this, [this] {
                if (!host.isEmpty() && !expired && bound())
                    clearResult(host + (routeChannel ? " · 选择日期后读取" : " · 选择起止日期后读取"));
            });
        }
        range->setObjectName("tofuHistoryRange");
        line->addWidget(range);
        range->hide();
        connect(range, &QCheckBox::toggled, this, [this](bool on) {
            if (!routeChannel || !bound())
                return;
            toLabel->setVisible(on);
            last->setVisible(on);
            if (on) {
                first->setDate(presetFrom);
                last->setDate(presetUntil);
            } else {
                last->setDate(first->date());
            }
            clearResult(host + " · 选择日期后读取");
        });
        connect(first, &QDateEdit::dateChanged, this, [this](QDate day) {
            if (routeChannel && !range->isChecked())
                last->setDate(day);
        });
        line->addWidget(first);
        line->addWidget(toLabel);
        line->addWidget(last);
        line->addStretch();
        line->addWidget(fetch);
        line->addWidget(save);
        line->addWidget(apply);
        apply->setObjectName("statisticsApplyDevice");
        apply->hide();
        connect(apply, &QPushButton::clicked, this, [this] {
            if (!isVisible() || !updateReport || available.isEmpty() || !bound())
                return;
            // A session change can discard both the data and callback while the
            // confirmation box runs its nested event loop. Use stable copies.
            const auto original = revision;
            const auto days = available;
            const auto submit = updateReport;
            apply->setEnabled(false);
            auto current = [this, original] { return isVisible() && original == revision && bound(); };
            const auto message = submit(days, current);
            if (current()) {
                note->setText(message);
                apply->setEnabled(true);
            }
        });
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
            if (host.isEmpty() || host != paired() || !bound() ||
                (routeChannel && !range->isChecked() && first->date() != last->date()))
                return detach();
            clearResult(host + " · 正在读取…");
            begin = first->date();
            end = last->date();
            const auto span = begin.daysTo(end);
            if (span < 0 || span >= 366)
                return finish("请按日期顺序选择，单次最多显示 366 天。");
#ifdef Q_OS_WIN
            channels->setEnabled(false);
#endif
            range->setEnabled(false);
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
            if (!bound())
                return detach();
            const auto bytes = csv;
            const auto path =
                QFileDialog::getSaveFileName(this, "导出设备小时统计", "device-hourly.csv", "CSV (*.csv)");
            if (!path.isEmpty() && !bytes.isEmpty() && csv == bytes && bound())
                note->setText(writeFile(path, bytes, false) ? "已导出 " + path : "导出失败");
        });
        detach();
    }
    void openStandalone() {
        if (routeChannel && !timeout.isActive()) {
            routeChannel = routePort = 0;
            updateReport = {};
            apply->hide();
            valid = {};
            store = {};
            context->hide();
            range->hide();
#ifdef Q_OS_WIN
            channels->hide();
#endif
            toLabel->show();
            last->show();
            table->setColumnCount(6);
            table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
            clearResult({});
            finish(expired          ? "读取超时。请重连数据通道后重试。"
                   : host.isEmpty() ? "请先通过同一 IP 登录控制通道并联接图像数据。"
                                    : host + " · 选择起止日期后读取");
        }
        show();
        raise();
    }
    bool openChannel(const QString &ip, int port, int channel, int channelCount, QDate from, QDate until,
                     std::function<bool()> guard, std::function<bool(const Days &)> saveDays,
                     Apply submit = {}) {
        if (timeout.isActive() || expired || ip.isEmpty() || ip != host || channel < 1 ||
            channel > channelCount || !guard())
            return false;
#ifdef Q_OS_WIN
        {
            const QSignalBlocker blocker(channels);
            channels->clear();
            for (int n = 1; n <= channelCount; ++n)
                channels->addItem((ui::english() ? QString("Ch %1") : QString("通道 %1")).arg(n), n);
            channels->setCurrentIndex(channel - 1);
            channels->show();
        }
#endif
        routeIp = ip;
        routePort = port;
        routeChannel = channel;
        valid = std::move(guard);
        store = std::move(saveDays);
        updateReport = std::move(submit);
        apply->setVisible(bool(updateReport));
        // The QDate/QDate/channel overload of showDateSelect uses one day for both bounds.
        presetFrom = from;
        presetUntil = until;
        range->setChecked(false);
        range->show();
        toLabel->hide();
        last->hide();
        first->setDate(QDate::currentDate());
        last->setDate(first->date());
        clearResult({});
        table->setColumnCount(9);
        table->setHorizontalHeaderLabels(
            {"日期", "小时", "Class1", "Class2", "Class3", "Class4", "来源", "数据端口", "通道"});
        table->horizontalHeader()->setSectionResizeMode(6, QHeaderView::ResizeToContents);
        context->setText(
            QString("%1:%2 · 通道 %3 · 默认读取单日，设备记录单独保存。").arg(host).arg(port).arg(channel));
        context->show();
        finish(host + " · 选择日期后读取");
        resize(920, 520);
        show();
        raise();
        return true;
    }
    void hideEvent(QHideEvent *event) override {
        if (routeChannel && timeout.isActive())
            detach();
        QDialog::hideEvent(event);
    }
    void detach(bool newSocket = false) {
        valid = {};
        store = {};
        updateReport = {};
        apply->hide();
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
        if (!bound() || begin != first->date() || end != last->date())
            return detach();
        const auto content = obj.value("Content");
        if (!content.isArray() || obj.contains("Error") || obj.contains("Result"))
            return finish("设备拒绝或应答格式不受支持。");
        if (content.toArray().isEmpty())
            return finish("设备未返回记录。");
        Days days;
        if (!parse(content.toArray(), days))
            return finish("记录格式错误。请核对日期和每小时四列计数。");
        if (routeChannel && (!store || !store(days)))
            return finish("设备历史保存失败，原记录未更改。");
        csv = routeChannel ? "Date,Hour,Class1,Class2,Class3,Class4,DeviceIP,DataPort,Channel\r\n"
                           : "DeviceIP,Date,Hour,Class1,Class2,Class3,Class4\r\n";
        table->setRowCount(int(days.size()) * 24);
        int index = 0;
        for (auto it = days.cbegin(); it != days.cend(); ++it) {
            for (int hour = 0; hour < 24; ++hour) {
                QStringList cells{it.key().toString(Qt::ISODate), QString::number(hour)};
                for (int n : it.value().at(hour))
                    cells << QString::number(n);
                if (routeChannel)
                    cells << host << QString::number(routePort) << QString::number(routeChannel);
                for (int col = 0; col < cells.size(); ++col)
                    table->setItem(index, col, new QTableWidgetItem(cells.at(col)));
                csv += ((routeChannel ? QString() : host + ",") + cells.join(',') + "\r\n").toUtf8();
                ++index;
            }
        }
        save->setEnabled(true);
        if (updateReport) {
            available = days;
            apply->setEnabled(true);
        }
        if (routeChannel)
            return finish(QString("已单独保存 %1 行设备记录，未累加本机统计。").arg(index));
        finish(
            QString("%1 · 本次返回 %2 天，共 %3 行，未写入本机统计。").arg(host).arg(days.size()).arg(index));
    }
};
} // namespace tofu
