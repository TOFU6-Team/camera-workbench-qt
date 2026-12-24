#include "DevicePage.h"
#include "CameraTools.h"
#include "DeviceSettings.h"
#include "DeviceWire.h"
#include "FenceEditor.h"
#include "MonitorPanel.h"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace CameraWire;

namespace {
QLabel *caption(const QString &s) {
    auto *l = new QLabel(s);
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    return l;
}
QPushButton *button(const QString &s) {
    auto *b = new QPushButton(s);
    b->setAutoDefault(false);
    return b;
}
QSpinBox *spin(int low, int high, int value) {
    auto *s = new QSpinBox;
    s->setRange(low, high);
    s->setValue(value);
    return s;
}
QPlainTextEdit *viewer() {
    auto *v = new QPlainTextEdit;
    v->setReadOnly(true);
    v->setMaximumBlockCount(400);
    v->setMinimumHeight(70);
    return v;
}
bool maintenancePayload(int code, const QByteArray &payload, const QString &target) {
    if (code == 0x0E02) {
        if (payload.size() < 16)
            return false;
        const int n = quint8(payload[0]);
        if (n < 7 || n > 15 || payload.size() < n + 4)
            return false;
        const auto address = QString::fromLatin1(payload.mid(1, n));
        const int length = quint8(payload[1 + n]);
        if (canonical(address) != address || payload.size() != n + length + 4 ||
            number(payload, payload.size() - 2) != 5555)
            return false;
        const QHostAddress local(address);
        if (local.isLoopback() || QHostAddress(target).isLoopback()) {
            if (target != "127.0.0.1" || target != address)
                return false;
        } else if (!QNetworkInterface::allAddresses().contains(local))
            return false;
        const auto file = QString::fromLatin1(payload.mid(n + 2, length));
        for (const auto ch : file)
            if (!ch.isPrint() || ch == '/' || ch == '\\' || ch == ':')
                return false;
        return file.size() > 4 && !file.startsWith('.') && !file.contains("..") && file.endsWith(".dev", Qt::CaseInsensitive);
    }
    if (code == 0x0E04 || code == 0x0E03)
        return payload.isEmpty();
    if (code != 0x0B14 || payload.size() != 52 || !payload.endsWith("0.0.0.0"))
        return false;
    quint32 ip[3] = {};
    for (int part = 0; part < 3; ++part) {
        for (int i = 0; i < 4; ++i) {
            const int start = part * 15 + i * 4;
            const auto digits = payload.mid(start, 3);
            const int octet = digits.toInt();
            if (digits != QByteArray::number(octet).rightJustified(3, '0') || octet < 0 || octet > 255 ||
                (i != 3 && payload.at(start + 3) != '.'))
                return false;
            ip[part] = (ip[part] << 8) | quint32(octet);
        }
    }
    const quint32 mask = ip[1], hosts = ~mask;
    if (!mask || hosts < 3 || (hosts & (hosts + 1u)))
        return false;
    auto usable = [&](quint32 address) {
        const quint32 first = address >> 24;
        return first && first < 224 && first != 127 && (address & hosts) && (address & hosts) != hosts;
    };
    return usable(ip[0]) && (!ip[2] || (usable(ip[2]) && ip[2] != ip[0] && (ip[2] & mask) == (ip[0] & mask)));
}
} // namespace

class DevicePanel : public QWidget {
  public:
    std::function<QImage(const QString &)> frameProvider;
    explicit DevicePanel(DevicePage *parent) : QWidget(parent), owner(parent) {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *row = new QHBoxLayout;
        host->setObjectName("deviceIp");
        port->setObjectName("devicePort");
        user->setObjectName("deviceUser");
        password->setObjectName("devicePassword");
        quick->setObjectName("deviceQuery");
        persistent->setObjectName("deviceConnect");
        host->setPlaceholderText("单台相机 IPv4");
        host->setMaxLength(24);
        host->setMinimumWidth(135);
        user->setPlaceholderText("设备账号（可选）");
        user->setMaxLength(255);
        password->setPlaceholderText("密码");
        password->setEchoMode(QLineEdit::Password);
        password->setMaxLength(4096);
        row->addWidget(new QLabel("设备"));
        row->addWidget(host, 3);
        row->addWidget(port);
        row->addWidget(user, 2);
        row->addWidget(password, 2);
        row->addWidget(quick);
        row->addWidget(persistent);
        layout->addLayout(row);
        layout->addWidget(status);
        warning->setObjectName("deviceWarning");
        warning->setStyleSheet("color:#ffdda8; background:#544435; padding:5px 9px");
        warning->hide();
        layout->addWidget(warning);
        layout->addWidget(tabs, 1);
        buildSummary();
        buildParameters();
        buildMotion();
        buildInspector();
        connect(host, &QLineEdit::textChanged, this, [this] {
            user->clear();
            password->clear();
            reset();
        });
        connect(port, &QSpinBox::valueChanged, this, [this] {
            user->clear();
            password->clear();
            reset();
        });
        connect(quick, &QPushButton::clicked, this, [this] { start(false); });
        connect(persistent, &QPushButton::clicked, this, [this] {
            if (!connected)
                start(true);
            else {
                stopMotion();
                userStopped = true;
                session.close();
                enableTools(false);
            }
        });
        for (auto *entry : {host, user, password})
            connect(entry, &QLineEdit::returnPressed, this, [this] {
                if (!connected)
                    start(false);
            });
        connect(&session, &Session::status, this, [this](int code, const QString &text) {
            status->setText(text);
            if (!wasOnline && !userStopped)
                reportStatus(code == 0x0A01 ? "登录中" : "查询中");
        });
        connect(&session, &Session::response, this, &DevicePanel::receive);
        connect(&session, &Session::online, this, [this] {
            wasOnline = true;
            reportStatus(loggedIn ? "已登录" : "匿名会话");
            status->setText("会话已建立    ·    可读取参数。修改设备参数需要逐次确认。");
            enableTools(true);
            for (int q : {0x0B09, 0x0B13, 0x0B34})
                session.request(q);
            if (fromMonitor)
                for (const int code : {0x0B05, 0x0B20, 0x0D08, 0x0B44})
                    fetch(code);
            syncMonitor(-1);
            if (monitor && matches())
                monitor->showStatus("正在读取设备参数");
            if (loggedIn) {
                announced = true;
                emit owner->readyForData(connectedHost);
            }
            if (session.ready())
                emit owner->monitorReady(connectedHost, loggedIn);
        });
        connect(&session, &Session::ended, this, [this] {
            if (firmware) {
                userStopped = true;
                firmware = false;
            }
            if (pendingMaintenance) {
                const int command = pendingMaintenance;
                pendingMaintenance = 0;
                userStopped = true;
                emit owner->maintenanceResult(connectedHost, command, "连接已结束，维护操作未确认。请现场核实。");
            }
            if (moving)
                warn(0x0D0C, "运动中连接中断，无法确认停止，请现场检查。");
            if (pendingQuery && !pendingBand) {
                warn(pendingQuery, commandName(pendingQuery) + "写入未确认，请重新连接并读取。");
                clearReading(pendingQuery);
            }
            moving = false;
            motionTimer.stop();
            if (pendingBand) {
                const int interruptedBand = pendingBand;
                pendingBand = 0;
                clearReading(0x0B1E);
                logLine("会话中断，无法核对目标波段。");
                emit owner->bandResult(connectedHost, interruptedBand, false);
            }
            if (announced) {
                announced = false;
                emit owner->sessionClosed();
            }
            const auto message =
                queryOnly ? (cache.contains(0x0B1E) && cache.contains(0x0E05) ? QString("已读到两项回复")
                             : cache.isEmpty() ? QString("无可用读数")
                                               : QString("部分读数可用"))
                          : QString("会话已结束");
            const bool complete = cache.contains(0x0B1E) && cache.contains(0x0E05);
            if (userStopped)
                reportStatus(wasOnline ? "已断开" : "已取消");
            else if (queryOnly)
                reportStatus(complete ? "查询成功" : cache.isEmpty() ? "查询失败" : "部分读数");
            else
                reportStatus(wasOnline ? "连接中断" : "会话失败");
            status->setText(userStopped ? (wasOnline ? "已断开" : "已取消")
                                        : message + (lastError.isEmpty() ? QString() : "    ·    " + lastError));
            enableTools(false);
            lockHost(false);
            loggedIn = false;
            pendingQuery = 0;
            pendingBand = 0;
            ++generation;
            syncMonitor();
            if (!queryOnly)
                emit owner->monitorEnded(connectedHost, !userStopped && session.retryable());
        });
        connect(tabs, &QTabWidget::currentChanged, this, [this] { stopMotion(); });
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive)
                stopMotion();
        });
        enableTools(false);
    }

    void setHost(const QString &ip) {
        if (!connected && host->text() != ip)
            host->setText(ip);
    }
    void setPort(int value) {
        if (!connected && value > 0 && value <= 65535)
            port->setValue(value);
    }
    QWidget *createMonitor(QWidget *parent) {
        if (monitor)
            return monitor;
        monitor = new MonitorPanel(parent);
        monitor->addressId->setValue(ptzId->value());
        monitor->velocity->setValue(speed->value());
        for (auto pair : {qMakePair(monitor->addressId, ptzId), qMakePair(monitor->velocity, speed)}) {
            connect(pair.first, &QSpinBox::valueChanged, pair.second, &QSpinBox::setValue);
            connect(pair.second, &QSpinBox::valueChanged, pair.first, &QSpinBox::setValue);
        }
        auto *tools = monitor->tools;
        QPointer<DevicePanel> self(this);
        tools->submit = [self](int code, const QByteArray &data) {
            return self && self->matches() && self->loggedIn && self->monitor && self->monitor->isVisible() &&
                   self->cache.contains(0x0D08) && !self->moving && !self->firmware && !self->pendingMaintenance &&
                   !self->pendingQuery && self->session.idle() && self->session.request(code, data);
        };
        tools->image = [self] {
            return self && self->matches() && self->frameProvider ? self->frameProvider(self->connectedHost) : QImage();
        };
        tools->emergencyStop = [self](const QByteArray &data) {
            return self && self->matches() && self->session.control(data);
        };
        connect(tools, &CameraTools::stateChanged, this, [this] { syncMonitor(-1); });
        connect(tools, &CameraTools::activity, this, &DevicePanel::logLine);
        connect(ptzId, &QSpinBox::valueChanged, tools, [this] { syncMonitor(-1); });
        connect(monitor, &MonitorPanel::parameters, this, [this] {
            tabs->setCurrentIndex(1);
            emit owner->parametersRequested();
        });
        connect(monitor, &MonitorPanel::overview, this, [this] {
            if (!matches())
                return;
            tabs->setCurrentIndex(0);
            emit owner->parametersRequested();
        });
        connect(monitor, &MonitorPanel::regions, owner, &DevicePage::regionsRequested);
        connect(monitor, &MonitorPanel::referenceRequested, this, &DevicePanel::setReference);
        connect(monitor, &MonitorPanel::drawFenceRequested, this, [this] {
            if (!matches() || moving || pendingQuery || !session.idle())
                return;
            if (!loggedIn) {
                warn(0x0B17, "修改围栏前请登录设备。匿名会话只能读取围栏。");
                return;
            }
            fenceRequest = generation;
            fetch(0x0B17);
        });
        connect(monitor, &MonitorPanel::fenceRequested, this, [this] {
            if (!matches() || moving || pendingQuery || !session.idle())
                return;
            for (int i = 0; i < catalogList->count(); ++i)
                if (catalogList->item(i)->data(Qt::UserRole).toInt() == 0x0B17)
                    catalogList->setCurrentRow(i);
            tabs->setCurrentIndex(1);
            fetch(0x0B17);
            syncMonitor(-1);
            emit owner->parametersRequested();
        });
        connect(monitor, &MonitorPanel::refresh, this, [this] {
            if (!matches() || moving || pendingQuery || !session.idle())
                return;
            for (int code : {0x0B1E, 0x0B09, 0x0B05, 0x0B20, 0x0D08, 0x0B44})
                fetch(code);
            syncMonitor(-1);
        });
        connect(monitor, &MonitorPanel::modify, this, &DevicePanel::editMonitor);
        connect(monitor, &MonitorPanel::moveLens, this, [this](int direction) {
            if (matches() && cache.contains(0x0D08) && !pendingQuery && session.idle())
                beginMotion(direction);
        });
        connect(monitor, &MonitorPanel::releaseLens, this, &DevicePanel::stopMotion);
        syncMonitor();
        return monitor;
    }

    void target(const QString &ip) {
        const QString dest = canonical(ip);
        if (dest == monitorTarget)
            return;
        stopMotion();
        ++generation;
        monitorTarget = dest;
        syncMonitor();
    }

    bool connectMonitor(const QString &ip, int newPort, const QString &account, const QString &secret) {
        const QString address = canonical(ip);
        if (address.isEmpty() || newPort < 1 || newPort > 65535 ||
            ((!account.isEmpty() || !secret.isEmpty()) && loginPayload(address, account, secret).isEmpty()))
            return false;
        if (connected)
            shutdown();
        setHost(address);
        setPort(newPort);
        user->setText(account);
        password->setText(secret);
        start(true, true);
        return true;
    }

    void requestMaintenance(const QString &ip, int code, const QByteArray &payload) {
        const auto address = canonical(ip);
        auto refuse = [&](const QString &reason) {
            emit owner->maintenanceResult(address.isEmpty() ? ip : address, code, reason);
        };
        if (!code && payload.isEmpty()) {
            if (!address.isEmpty() && address == connectedHost) {
                if (pendingMaintenance == 0x0E02 || pendingMaintenance == 0x0E03) {
                    userStopped = true;
                    session.cancel();
                } else if (firmware) {
                    firmware = false;
                    enableTools(session.ready());
                }
            }
            return;
        }
        if (!maintenancePayload(code, payload, address))
            return refuse("维护命令或网络参数无效，未发送。");
        if (firmware != (code == 0x0E03))
            return refuse("升级会话与请求不匹配，未发送。");
        if (address.isEmpty() || address != connectedHost || !connected || queryOnly || !announced ||
            !loggedIn || !session.ready() || userStopped)
            return refuse("请在同一设备上登录并建立持续会话。");
        if (pendingMaintenance || cameraBusy() || !session.idle() || moving || pendingQuery || (code != 0x0E03 && QApplication::activeModalWidget()))
            return refuse("当前操作尚未结束，未发送维护指令。");
        pendingMaintenance = code;
        if (!session.request(code, payload)) {
            pendingMaintenance = 0;
            return refuse("控制会话不可用，未发送维护指令。");
        }
        if (pendingMaintenance) {
            enableTools(false);
            logLine(commandName(code) + "指令已发送，等待应答。");
        }
    }

    void requestBand(const QString &ip, int requested) {
        const auto address = canonical(ip);
        const auto refuse = [&](const QString &why) {
            logLine(why);
            emit owner->bandResult(address.isEmpty() ? ip : address, requested, false);
        };
        if (requested != 1 && requested != 2) {
            refuse("波段请求未发送，编号应为 1 或 2。");
            return;
        }
        if (address.isEmpty() || address != connectedHost || !connected || queryOnly || !announced ||
            !loggedIn || !session.ready()) {
            refuse("波段请求未发送，请先在相同 IP 上登录并建立持续会话。");
            return;
        }
        if (firmware || pendingMaintenance || cameraBusy() || !session.idle() || moving || pendingQuery || QApplication::activeModalWidget()) {
            refuse("波段请求未发送，当前操作尚未结束。");
            return;
        }
        const auto previous = cache.value(0x0B1E);
        if (previous.size() != 2) {
            refuse("波段请求未发送，请先成功读取设备的模型与波段。");
            return;
        }
        // 0B1F is shared with the model selector. Only the dual-camera caller
        // requests a band, and matching the low model nibble is not a confirmation.
        pendingBand = requested;
        pendingQuery = 0x0B1E;
        expected = QByteArray(1, char(requested));
        if (!session.request(0x0B1F, expected)) {
            pendingBand = 0;
            pendingQuery = 0;
            refuse("波段请求未发送，会话不可用。");
            return;
        }
        enableTools(true);
        logLine("已请求波段 " + band(requested) + "，等待应答。");
    }

    void interruptMotion() {
        ++generation;
        if (monitor)
            monitor->tools->cancelConfirmation();
        stopMotion();
    }

    void shutdown() {
        stopMotion();
        password->clear();
        userStopped = true;
        session.shutdown();
    }

  protected:
    bool event(QEvent *e) override {
        if (e->type() == QEvent::WindowDeactivate)
            stopMotion();
        return QWidget::event(e);
    }

    void hideEvent(QHideEvent *e) override {
        stopMotion();
        QWidget::hideEvent(e);
    }

  private:
    DevicePage *owner;
    Session session;
    QPointer<MonitorPanel> monitor;
    QString monitorTarget;
    bool fromMonitor = false;
    quint64 generation = 0, fenceRequest = 0;
    QLineEdit *host = new QLineEdit, *user = new QLineEdit, *password = new QLineEdit;
    QSpinBox *port = spin(1, 65535, 8888);
    QPushButton *quick = button("查询模型"), *persistent = button("建立会话");
    QLabel *status =
        caption("输入地址后查询模型与版本，或建立持续会话读取其他参数。请仅在可信网络使用设备账号。");
    QLabel *warning = caption("");
    int warningCode = 0;
    QTabWidget *tabs = new QTabWidget;
    QPlainTextEdit *journal = viewer();
    QList<QLabel *> values;
    QMap<int, QByteArray> cache, queryFrames;
    QListWidget *catalogList = new QListWidget;
    QPushButton *read = button("读取此项"), *readAll = button("读取全部"), *apply = button("确认修改…");
    QLabel *note = caption(""), *raw = caption(""), *settingTitle = caption("");
    QFormLayout *fields = new QFormLayout;
    QList<QWidget *> editors;
    Setting current;
    QWidget *pad = new QWidget;
    QList<QPushButton *> motionKeys;
    QPushButton *readSerial = button("读取串口 ID");
    QSpinBox *ptzId = spin(0, 15, 0), *speed = spin(1, 63, 13);
    QTimer motionTimer;
    QPlainTextEdit *source = new QPlainTextEdit, *result = viewer();
    QString connectedHost, lastError;
    bool connected = false, queryOnly = false, moving = false, loggedIn = false, announced = false;
    bool userStopped = false, wasOnline = false;
    int pendingQuery = 0, pendingBand = 0, pendingMaintenance = 0;
    bool firmware = false;
    QByteArray releasePacket;
    QByteArray expected;
    int algorithm = 0;

    void buildSummary() {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *grid = new QGridLayout;
        const QStringList names{"模型选项", "算法版本", "波段", "固件版本", "软件版本 / 设备型号",
                                "设备名称"};
        for (int i = 0; i < names.size(); ++i) {
            auto *box = new QGroupBox(names.at(i));
            auto *inside = new QVBoxLayout(box);
            auto *value = caption("—");
            auto font = value->font();
            font.setBold(true);
            font.setPointSizeF(qMax(12., font.pointSizeF() + 1.));
            value->setFont(font);
            value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            values << value;
            inside->addWidget(value);
            grid->addWidget(box, i / 3, i % 3);
            grid->setColumnStretch(i % 3, 1);
        }
        v->addLayout(grid);
        v->addWidget(
            caption("模型编号和算法版本来自设备回复。当前网络结构、YOLO 代际及权重文件仍需设备端核实。"));
        auto *row = new QHBoxLayout;
        auto *copy = button("复制结果"), *clear = button("清空日志");
        row->addWidget(new QLabel("会话日志"));
        row->addStretch();
        row->addWidget(copy);
        row->addWidget(clear);
        v->addLayout(row);
        v->addWidget(journal, 1);
        connect(clear, &QPushButton::clicked, journal, &QPlainTextEdit::clear);
        connect(copy, &QPushButton::clicked, this, [this] {
            QStringList lines;
            for (int code : {0x0E05, 0x0B1E}) {
                if (!queryFrames.contains(code))
                    continue;
                const auto frame = queryFrames.value(code);
                auto report = inspect(frame);
                report.remove("example");
                lines << pretty(report) << QString::fromLatin1(frame.toHex(' ').toUpper());
            }
            if (!lines.isEmpty()) {
                QApplication::clipboard()->setText(lines.join('\n'));
                status->setText("已复制本次查询字段和原始有效回包");
            }
        });
        tabs->addTab(page, "设备概览");
    }

    void buildParameters() {
        auto *page = new QWidget;
        auto *h = new QHBoxLayout(page);
        for (const auto &item : catalog()) {
            auto *entry =
                new QListWidgetItem(hex(item.code, 4) + "    " + QString::fromUtf8(item.name), catalogList);
            entry->setData(Qt::UserRole, item.code);
        }
        catalogList->setMinimumWidth(178);
        catalogList->setMaximumWidth(230);
        catalogList->setCurrentRow(0);
        h->addWidget(catalogList);
        auto *v = new QVBoxLayout;
        auto *row = new QHBoxLayout;
        row->addWidget(settingTitle, 1);
        row->addWidget(read);
        read->setObjectName("deviceReadItem");
        row->addWidget(readAll);
        row->addWidget(apply);
        v->addLayout(row);
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto *content = new QWidget;
        auto *body = new QVBoxLayout(content);
        body->addWidget(note);
        fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        body->addLayout(fields);
        raw->setTextInteractionFlags(Qt::TextSelectableByMouse);
        body->addWidget(raw);
        body->addStretch();
        scroll->setWidget(content);
        v->addWidget(scroll, 1);
        h->addLayout(v, 1);
        tabs->addTab(page, "参数读写");
        connect(catalogList, &QListWidget::currentRowChanged, this, [this] { showSetting(); });
        connect(read, &QPushButton::clicked, this, [this] { fetch(selected()); });
        connect(readAll, &QPushButton::clicked, this, [this] {
            for (const auto &item : catalog())
                fetch(item.code);
        });
        connect(apply, &QPushButton::clicked, this, &DevicePanel::writeSetting);
        showSetting();
    }

    int selected() const { return catalogList->currentItem()->data(Qt::UserRole).toInt(); }

    void fetch(int code) {
        if (moving || cameraBusy() || pendingMaintenance || firmware || !session.request(code, code == 0x0D08 ? QByteArray(1, 1) : QByteArray()))
            status->setText("请先建立会话，或等已提交的请求完成。");
        syncMonitor(-1);
    }

    void showSetting() {
        editors.clear();
        while (fields->rowCount())
            fields->removeRow(0);
        const int code = selected();
        settingTitle->setText(commandName(code));
        apply->setEnabled(false);
        raw->clear();
        current = {};
        if (!cache.contains(code)) {
            note->setText(session.ready() ? "点击「读取此项」获取当前值。" : "建立会话后可以读取参数。");
            return;
        }
        const auto p = cache.value(code);
        current = decode(code, p, algorithm);
        bool editable = session.ready() && current.writable() && !pendingQuery && !pendingMaintenance && !firmware &&
                        (code != 0x0B05 || !labels(algorithm).isEmpty());
        note->setText(current.detail);
        raw->setText("载荷    " + QString::fromLatin1(p.toHex(' ').toUpper()));
        for (const auto &f : current.fields) {
            QWidget *widget = nullptr;
            if (f.choices.isEmpty())
                widget = spin(qMin(f.low, f.value), qMax(f.high, f.value), f.value);
            else {
                auto *combo = new QComboBox;
                for (auto it = f.choices.constBegin(); it != f.choices.constEnd(); ++it)
                    combo->addItem(it.value(), it.key());
                if (combo->findData(f.value) < 0)
                    combo->addItem("未知值 " + QString::number(f.value), f.value);
                combo->setCurrentIndex(combo->findData(f.value));
                widget = combo;
            }
            widget->setEnabled(editable);
            editors << widget;
            fields->addRow(f.title, widget);
        }
        apply->setEnabled(editable);
    }

    bool matches() const {
        return !monitorTarget.isEmpty() && monitorTarget == connectedHost && connected && session.ready() &&
               !queryOnly && !userStopped;
    }

    bool cameraBusy() const { return monitor && monitor->tools->busy(); }

    void syncMonitor(int code = 0) {
        const bool validId = session.ready() && cache.contains(0x0D08);
        const bool idle = !cameraBusy() && !pendingQuery && !pendingMaintenance && !firmware && session.idle();
        readSerial->setEnabled(idle);
        for (auto *key : motionKeys)
            key->setEnabled(validId && idle);
        ptzId->setEnabled(validId && idle);
        ptzId->setSpecialValueText(validId ? QString() : "—");
        if (!validId)
            ptzId->setValue(0);
        if (monitor) {
            const QSignalBlocker block(monitor->addressId);
            monitor->addressId->setSpecialValueText(validId && matches() ? QString() : "—");
            monitor->addressId->setValue(validId && matches() ? ptzId->value() : 0);
            monitor->present(connected && session.ready() ? connectedHost : QString(), matches(),
                             !idle, loggedIn, algorithm, cache, code);
            monitor->showWarning(monitorTarget == connectedHost ? warning->text() : QString());
            const bool bound = matches() && validId;
            monitor->tools->refresh(bound ? connectedHost : QString(), bound ? ptzId->value() : -1,
                                    bound ? monitor->cameraId->value() : -1, bound && loggedIn && idle,
                                    cache.value(0x0C08), code == 0x0C08);
        }
    }

    void warn(int code, const QString &text) {
        warningCode = code;
        warning->setText(text);
        warning->setVisible(!text.isEmpty());
        if (monitor && monitorTarget == connectedHost)
            monitor->showWarning(text);
    }

    void editMonitor(int code, QList<int> numbers) {
        if (!matches() || !monitor || moving || pendingQuery || !session.idle())
            return;
        const auto original = cache.value(code);
        const auto property = decode(code, original, algorithm);
        if (!property.writable() || property.fields.size() != numbers.size())
            return;
        const quint64 before = generation;
        const bool selecting = code == 0x0B09 && numbers[0] > 3;
        const auto image = selecting && frameProvider ? frameProvider(connectedHost) : QImage();
        if (selecting && !image.isNull()) {
            if (!pickBox(monitor, image, numbers) || before != generation || !matches() ||
                !monitor->isVisible() || !frameProvider || frameProvider(connectedHost).isNull())
                return;
        } else if (selecting) {
            QDialog dialog(monitor);
            dialog.setWindowTitle("确认图像坐标");
            auto *form = new QFormLayout(&dialog);
            form->addRow(caption("请按设备原始图像填写像素坐标。"));
            QList<QSpinBox *> input;
            for (int i = 1; i < 5; ++i) {
                auto *item = spin(i >= 3 ? 1 : 0, 65535, numbers[i]);
                if (i >= 3 && numbers[3] > 0)
                    item->setReadOnly(true);
                input << item;
                form->addRow(property.fields[i].title, item);
            }
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
            form->addRow(buttons);
            connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            if (dialog.exec() != QDialog::Accepted || before != generation || !matches())
                return;
            for (int i = 1; i < 5; ++i)
                numbers[i] = input[i - 1]->value();
        } else if (code == 0x0B09) {
            numbers = {numbers[0], 0, 0, 0, 0};
        }
        QStringList changes;
        for (int i = 0; i < numbers.size(); ++i) {
            const auto &field = property.fields[i];
            const auto n = numbers[i];
            if (n < field.low || n > field.high || (!field.choices.isEmpty() && !field.choices.contains(n)))
                return;
            if (n != field.value || selecting) {
                const auto text = [&](int v) { return field.choices.value(v, QString::number(v)); };
                changes << field.title + "    " + text(field.value) + " → " + text(n);
            }
        }
        if (changes.isEmpty()) {
            monitor->showStatus("参数没有变化");
            return;
        }
        submit(code, property.writeCode, original, numbers, changes, true);
    }

    void setReference(bool reset) {
        const auto revision = generation;
        const auto ready = [&] {
            return revision == generation && matches() && loggedIn && !moving && !cameraBusy() &&
                   !pendingQuery && !firmware && !pendingMaintenance && session.idle() &&
                   monitor && monitor->isVisible();
        };
        if (!ready())
            return;
        QPoint point;
        if (!reset) {
            const QImage snapshot = frameProvider ? frameProvider(connectedHost) : QImage();
            if (snapshot.isNull())
                return warn(0x0B36, "请先打开同一设备的视频，再校正基准点。");
            if (!pickReference(monitor, snapshot, point) || !ready())
                return;
        }
        const QString task = reset ? "基准复位" : QString("基准点校正为 (%1, %2)").arg(point.x()).arg(point.y());
        if (QMessageBox::question(monitor, "核对基准点", connectedHost + "   " + task +
                                  "\n此操作将改变设备的参考位置，无法通过该命令读回。是否继续？",
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        if (!ready() || (!reset && (!frameProvider || frameProvider(connectedHost).isNull())))
            return logLine("连接或画面已变化，未提交基准点。");
        if (!session.request(0x0B36, be16(point.x()) + be16(point.y())))
            return warn(0x0B36, "基准点请求未提交。");
        syncMonitor(-1);
        logLine(task + "，等待设备应答。");
    }

    void openFence(quint64 revision) {
        auto ready = [&] {
            return revision == generation && matches() && loggedIn && monitor && monitor->isVisible() &&
                   !moving && !pendingQuery && session.idle();
        };
        if (!ready())
            return;
        const auto previous = cache.value(0x0B17);
        QPolygon original;
        if (!singleFence(previous, original)) {
            warn(0x0B17, "多组围栏或未识别的区域数据。已保留原设置，只允许查看。");
            return;
        }
        const auto image = frameProvider ? frameProvider(connectedHost) : QImage();
        if (image.isNull()) {
            warn(0x0B17, "请先打开同一设备的视频，再绘制围栏。");
            return;
        }
        QString change;
        const auto payload = editFence(monitor, connectedHost, image, original, change);
        if (payload.isEmpty() || !ready() || cache.value(0x0B17) != previous)
            return;
        confirm(0x0B17, 0x0B16, previous, payload, {change}, true);
    }

    void writeSetting() {
        if (!session.ready() || !current.writable() || pendingQuery)
            return;
        if (!session.idle()) {
            status->setText("读取进行中，请等待本轮读取完毕再提交。");
            return;
        }
        const int code = selected(), writeCode = current.writeCode;
        const auto original = cache.value(code);
        QList<int> numbers;
        QStringList changes;
        for (int i = 0; i < editors.size(); ++i) {
            auto *s = qobject_cast<QSpinBox *>(editors.at(i));
            auto *c = qobject_cast<QComboBox *>(editors.at(i));
            int n = s ? s->value() : c->currentData().toInt();
            numbers << n;
            const auto &f = current.fields.at(i);
            if (n != f.value)
                changes << f.title + "    " + QString::number(f.value) + " → " + QString::number(n);
        }
        if (changes.isEmpty()) {
            status->setText("参数没有变化。");
            return;
        }
        submit(code, writeCode, original, numbers, changes, false);
    }

    void submit(int code, int writeCode, const QByteArray &original, const QList<int> &numbers,
                const QStringList &changes, bool front) {
        const auto payload = pack(code, original, numbers);
        if (payload.isEmpty()) {
            status->setText("参数组合无效，请检查范围与顺序。");
            return;
        }
        confirm(code, writeCode, original, payload, changes, front);
    }

    void confirm(int code, int writeCode, const QByteArray &original, const QByteArray &payload,
                 const QStringList &changes, bool front) {
        const auto before = generation;
        const auto modelId = algorithm;
        if (QMessageBox::question(
                front ? static_cast<QWidget *>(monitor.data()) : this, "确认修改设备参数",
                QString("%1  ·  %2\n\n%3\n\n将写入设备并请求读回。请确认设备型号与参数含义。")
                    .arg(connectedHost, commandName(code), changes.join('\n')),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        if (before != generation || !session.idle() || moving || cameraBusy() || firmware || cache.value(code) != original ||
            (code == 0x0B17 && (!loggedIn || !monitor || !monitor->isVisible() ||
                                !frameProvider || frameProvider(connectedHost).isNull())) ||
            (front && (!matches() || !monitor)) || (code == 0x0B05 && modelId != algorithm)) {
            logLine("会话或读数已变化，请重新读取。");
            return;
        }
        pendingQuery = code;
        expected = payload;
        if (!session.request(writeCode, payload)) {
            pendingQuery = 0;
            logLine("本次修改未发送，请检查设备连接。");
        } else if (session.ready()) {
            enableTools(true);
        }
    }

    void buildMotion() {
        auto *page = new QWidget;
        auto *body = new QVBoxLayout(page);
        auto *h = new QHBoxLayout(pad);
        auto *grid = new QGridLayout;
        const QStringList titles{"↖", "↑", "↗", "←", "停止", "→", "↙", "↓", "↘", "变倍 +", "变倍 −", "聚焦 +", "聚焦 −"};
        const QList<int> codes{12, 8, 10, 4, 0, 2, 20, 16, 18, 32, 64, 256, 128};
        for (int i = 0; i < titles.size(); ++i) {
            auto *key = button(titles.at(i));
            key->setMinimumSize(70, 40);
            grid->addWidget(key, i < 9 ? i / 3 : 3 + (i - 9) / 2, i < 9 ? i % 3 : ((i - 9) % 2) * 2);
            const int direction = codes.at(i);
            key->setObjectName("deviceMotion" + QString::number(direction));
            key->setFocusPolicy(Qt::NoFocus);
            motionKeys << key;
            connect(key, &QPushButton::pressed, this, [this, direction] { beginMotion(direction); });
            connect(key, &QPushButton::released, this, &DevicePanel::stopMotion);
        }
        motionTimer.setSingleShot(true);
        connect(&motionTimer, &QTimer::timeout, this, &DevicePanel::stopMotion);
        h->addLayout(grid);
        auto *options = new QFormLayout;
        ptzId->setObjectName("devicePtzId");
        options->addRow("云台 ID", ptzId);
        options->addRow("速度", speed);
        connect(readSerial, &QPushButton::clicked, this, [this] { fetch(0x0D08); });
        options->addRow(readSerial);
        options->addRow(caption("普通 Pelco-D • TCP 8888\n请先读取串口 ID。按住方向、变倍或聚焦键，松开时发送停止。一次最长 2 "
                                "秒。请先确认设备支持该格式，保持设备现场可安全停机。"));
        h->addLayout(options, 1);
        body->addWidget(pad);
        body->addStretch();
        tabs->addTab(page, "云台与镜头");
    }

    void beginMotion(int direction) {
        stopMotion();
        if (firmware || pendingMaintenance || pendingQuery || !session.idle() || !cache.contains(0x0D08))
            return;
        const int id = ptzId->value();
        const int camera = quint8(cache.value(0x0D08).at(5)) >> 4;
        QByteArray packet;
        if (direction == 32 || direction == 64) {
            packet = lensCommand(id, camera, direction == 32 ? Lens::ZoomIn : Lens::ZoomOut);
            releasePacket = lensCommand(id, camera, Lens::ZoomStop);
        } else if (direction == 256 || direction == 128) {
            packet = lensCommand(id, camera, direction == 256 ? Lens::FocusIn : Lens::FocusOut);
            releasePacket = lensCommand(id, camera, Lens::FocusStop);
        } else {
            packet = pelco(id, direction, speed->value());
            releasePacket = pelco(id, 0, 0);
        }
        if (session.control(packet)) {
            moving = (direction != 0);
            if (moving)
                motionTimer.start(2000);
        } else
            warn(0x0D0C, "控制指令发送失败，请检查连接和设备状态。");
    }

    void stopMotion() {
        if (cameraBusy())
            monitor->tools->interrupt();
        if (!moving)
            return;
        moving = false;
        motionTimer.stop();
        if (!session.control(releasePacket))
            warn(0x0D0C, "停止指令未发送，请现场检查。");
    }

    void buildInspector() {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *row = new QHBoxLayout;
        row->addWidget(caption("仅本地解析一帧 8888 回包"), 1);
        for (int code : {0x0B1E, 0x0E05}) {
            auto *sample = button(hex(code, 4) + " 示例");
            row->addWidget(sample);
            connect(sample, &QPushButton::clicked, this, [this, code] {
                source->setPlainText(QString::fromLatin1(example(code).toHex(' ').toUpper()));
                result->setPlainText(pretty(inspect(example(code))));
            });
        }
        auto *go = button("解析");
        row->addWidget(go);
        connect(go, &QPushButton::clicked, this,
                [this] { result->setPlainText(pretty(inspect(fromHex(source->toPlainText())))); });
        source->setPlaceholderText("粘贴十六进制文本，允许空格和换行。支持 0B 1E 与 0E 05。");
        connect(source, &QPlainTextEdit::textChanged, result, &QPlainTextEdit::clear);
        v->addLayout(row);
        v->addWidget(source, 1);
        v->addWidget(result, 2);
        tabs->addTab(page, "离线解析");
    }

    void lockHost(bool lock) {
        connected = lock;
        host->setEnabled(!lock);
        port->setEnabled(!lock);
        user->setEnabled(!lock);
        password->setEnabled(!lock);
        quick->setEnabled(!lock);
        persistent->setText(lock ? "断开 / 取消" : "建立会话");
    }

    void enableTools(bool yes) {
        read->setEnabled(yes && !pendingQuery);
        readAll->setEnabled(yes && !pendingQuery);
        pad->setEnabled(yes);
        showSetting();
        syncMonitor(-1);
    }

    void reset() {
        cache.clear();
        queryFrames.clear();
        lastError.clear();
        fenceRequest = 0;
        warn(0, {});
        speed->setValue(13);
        algorithm = 0;
        for (auto *l : values)
            l->setText("—");
        for (int i = 0; i < catalogList->count(); ++i) {
            const auto code = catalogList->item(i)->data(Qt::UserRole).toInt();
            catalogList->item(i)->setText(hex(code, 4) + "    " + commandName(code));
        }
        showSetting();
        status->setText("等待查询");
    }

    void start(bool keep, bool viaMonitor = false) {
        if (connected)
            return;
        connectedHost = canonical(host->text());
        if (connectedHost.isEmpty()) {
            status->setText("请输入单台相机的 IPv4 地址。");
            return;
        }
        QByteArray login;
        if (!user->text().isEmpty() || !password->text().isEmpty()) {
            login = loginPayload(connectedHost, user->text(), password->text());
            if (login.isEmpty()) {
                status->setText("账号和密码需同时填写，并可用 Latin-1 表示。");
                return;
            }
        }
        reset();
        ++generation;
        fromMonitor = viaMonitor;
        userStopped = wasOnline = false;
        queryOnly = !keep;
        loggedIn = false;
        password->clear();
        lockHost(true);
        emit owner->hostChanged(connectedHost);
        reportStatus("连接中");
        status->setText("正在连接 " + connectedHost);
        session.start(connectedHost, quint16(port->value()), login, keep);
    }

    void reportStatus(const QString &message) {
        emit owner->controlStatus(connectedHost, port->value(), message);
    }

    void logLine(const QString &message) {
        journal->appendPlainText(QTime::currentTime().toString("HH:mm:ss") + "    " + connectedHost + "    " +
                                 message);
        status->setText(message);
        if (monitor && matches())
            monitor->showStatus(message);
        emit owner->activity(message);
    }

    void clearReading(int code) {
        cache.remove(code);
        queryFrames.remove(code);
        for (int i = 0; i < catalogList->count(); ++i) {
            auto *item = catalogList->item(i);
            if (item->data(Qt::UserRole).toInt() == code)
                item->setText(hex(code, 4) + "    " + commandName(code) + "   !");
        }
        if (code == 0x0B1E) {
            values[0]->setText("—");
            values[2]->setText("—");
            algorithm = 0;
            if (cache.contains(0x0B05))
                clearReading(0x0B05);
        }
        if (code == 0x0E05)
            for (auto index : {1, 3, 4, 5})
                values[index]->setText("—");
        if (selected() == code || (code == 0x0B1E && selected() == 0x0B05))
            showSetting();
    }

    void receive(int code, const QByteArray &p, const QString &err, const QByteArray &frame) {
        const auto name = commandName(code);
        if (monitor && monitor->tools->receive(code, p, err)) {
            syncMonitor(code);
            return;
        }
        if (code == 0x0B36) {
            const QString message = err.isEmpty() ? "基准点命令已应答，请核对实际画面。" : "基准点未确认，" + err;
            if (!err.isEmpty() || warningCode == code)
                warn(code, err.isEmpty() ? QString() : message);
            logLine(message);
            syncMonitor(code);
            return;
        }
        if (code == 0x0D0B) {
            syncMonitor(code);
            return;
        }
        if (pendingMaintenance && code == pendingMaintenance) {
            pendingMaintenance = 0;
            if (code == 0x0E02 || code == 0x0E03) {
                firmware = code == 0x0E02 && err.isEmpty();
                enableTools(!firmware && session.ready());
                logLine(name + (err.isEmpty() ? "已应答" : "未确认，" + err));
                emit owner->maintenanceResult(connectedHost, code, err);
                return;
            }
            // The address or device state may have changed. Do not reconnect or queue more writes.
            const quint64 revision = generation;
            userStopped = true;
            logLine(name + (err.isEmpty() ? "已应答，需重新连接核实。" : "未确认，" + err));
            emit owner->maintenanceResult(connectedHost, code, err);
            if (revision == generation)
                session.cancel();
            return;
        }
        const bool writing = pendingQuery == 0x0B17 ? code == 0x0B16
                             : pendingQuery && decode(pendingQuery, cache.value(pendingQuery), algorithm).writeCode == code;
        bool verified = true;
        if (!err.isEmpty()) {
            if (pendingBand && (writing || code == pendingQuery)) {
                lastError = "波段 " + band(pendingBand) + (writing ? " 设置未确认，" : " 读回失败，") + err;
            } else if (pendingQuery && (writing || code == pendingQuery)) {
                lastError = commandName(pendingQuery) + (writing ? "写入未确认，" : "读回失败，") + err;
            } else
                lastError = (code ? name + "    " : QString()) + err;
            if (code == 0x0A01)
                lastError += "，请核对账号、设备权限和控制端口";
            logLine(lastError);
            if (pendingQuery && (writing || code == pendingQuery)) {
                const int failedBand = pendingBand;
                warn(pendingQuery, lastError + "。请重新读取。");
                clearReading(pendingQuery);
                pendingQuery = 0;
                pendingBand = 0;
                enableTools(session.ready());
                if (failedBand)
                    emit owner->bandResult(connectedHost, failedBand, false);
            } else if (cache.contains(code))
                clearReading(code);
        } else if (code == 0x0A01) {
            loggedIn = true;
            logLine("登录成功");
        } else if (code == 0x0C01) {
            logLine("收到设备告警");
            emit owner->alarm(connectedHost);
        } else if (code == 0x0C02 || code == 0x0C08) {
            cache[code] = p;
            logLine(name + "    " + decode(code, p, algorithm).detail);
        } else if (code == 0x0D0C) {
            logLine("云台控制收到应答");
        } else if (writing) {
            if (pendingBand)
                logLine("波段切换已应答，正在复核设备波段与模型。");
            else
                logLine(name + " 已应答，准备读回");
            fetch(pendingQuery);
        } else {
            if (code == warningCode)
                warn(0, {});
            const int previousAlgorithm = algorithm;
            cache[code] = p;
            if (code == 0x0E05 || code == 0x0B1E)
                queryFrames[code] = frame;
            if (code == 0x0E05) {
                auto list = inspect(encode(code, p)).value("versions").toArray();
                for (int i = 0; i < 4; ++i)
                    values[QList<int>{3, 4, 1, 5}.at(i)]->setText(list.at(i).toString());
            }
            if (code == 0x0B1E) {
                algorithm = quint8(p.at(1)) & 15;
                // The mask is indexed by this model's menu. Never reuse it for a different model.
                if (algorithm != previousAlgorithm && cache.contains(0x0B05))
                    clearReading(0x0B05);
                values[0]->setText(model(algorithm));
                values[2]->setText(band(quint8(p.at(1)) >> 4));
                if (selected() == 0x0B05)
                    showSetting();
            }
            if (code == 0x0D08)
                ptzId->setValue(quint8(p.at(5)) & 15);
            if (pendingBand && code == 0x0B1E) {
                const int actual = quint8(p.at(1)) >> 4;
                QString verification = actual == pendingBand
                                           ? "波段读回一致，"
                                           : "波段读回不符，请求 " + band(pendingBand) + "，";
                verification += "实际 " + band(actual) + "。";
                if (previousAlgorithm != algorithm)
                    verification += " 模型编号也已变化，" + hex(previousAlgorithm) + " → " + hex(algorithm) +
                                    "，请确认固件含义。";
                logLine(verification);
                verified = actual == pendingBand;
                if (!verified)
                    warn(code, verification);
                const int completedBand = pendingBand;
                pendingQuery = 0;
                pendingBand = 0;
                enableTools(session.ready());
                emit owner->bandResult(connectedHost, completedBand, actual == completedBand);
            } else if (code == pendingQuery) {
                QList<int> now;
                const auto setting = decode(code, p, algorithm);
                for (const auto &f : setting.fields)
                    now << f.value;
                const bool equal = code == 0x0B09   ? p.at(1) == expected.at(0)
                                   : (code == 0x0B10 || code == 0x0B17) ? p.mid(1) == expected
                                                    : pack(code, p, now) == expected;
                logLine(name + (equal ? " 读回一致" : " 读回与发送值不同，请核实"));
                verified = equal;
                if (!equal)
                    warn(code, name + "读回与发送值不同，已显示实际读数，请核实。");
                pendingQuery = 0;
                enableTools(session.ready());
            } else
                logLine(name + " 已读取");
            if (selected() == code)
                showSetting();
        }
        syncMonitor(code);
        if (code == 0x0B17 && fenceRequest) {
            const auto revision = fenceRequest;
            fenceRequest = 0;
            if (err.isEmpty())
                QTimer::singleShot(0, this, [this, revision] { openFence(revision); });
            else
                warn(code, "未能读取围栏，未启动绘制。");
        }
        if (err.isEmpty() && (code == 0x0E05 || code == 0x0B1E || code == 0x0B13))
            emit owner->controlReading(connectedHost, code, p);
        for (int i = 0; i < catalogList->count(); ++i) {
            auto *item = catalogList->item(i);
            if (item->data(Qt::UserRole).toInt() == code)
                item->setText(hex(code, 4) + "    " + name + (err.isEmpty() && verified ? "   ✓" : "   !"));
        }
    }
};

DevicePage::DevicePage(QWidget *parent) : QWidget(parent), panel(new DevicePanel(this)) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(panel);
}
DevicePage::~DevicePage() {
    panel->shutdown();
}
void DevicePage::setHost(const QString &ip) {
    panel->setHost(ip);
}
void DevicePage::setPort(int value) {
    panel->setPort(value);
}
QWidget *DevicePage::createMonitorPanel(QWidget *parent) {
    return panel->createMonitor(parent);
}
bool DevicePage::connectFromMonitor(const QString &ip, int port, const QString &user, const QString &password) {
    return panel->connectMonitor(ip, port, user, password);
}
void DevicePage::setMonitorTarget(const QString &ip) {
    panel->target(ip);
}
void DevicePage::setMonitorFrameProvider(std::function<QImage(const QString &)> provider) {
    panel->frameProvider = std::move(provider);
}
void DevicePage::requestBand(const QString &ip, int band) {
    panel->requestBand(ip, band);
}
void DevicePage::requestMaintenance(const QString &ip, int code, const QByteArray &payload) {
    panel->requestMaintenance(ip, code, payload);
}
void DevicePage::stopMotion() {
    panel->interruptMotion();
}
void DevicePage::stopAll() {
    panel->shutdown();
}
