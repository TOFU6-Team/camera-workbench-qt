#include "DevicePage.h"
#include "desk/ClientDefaults.h"
#include <QSettings>
#include "AccountDialog.h"
#include <QCryptographicHash>
#include "CameraTools.h"
#include "DeviceSettings.h"
#include "ParameterFile.h"
#include "DeviceWire.h"
#include "FenceEditor.h"
#include "AcquisitionSetup.h"
#include "desk/Language.h"
#include "MonitorPanel.h"
#include "NetworkSettings.h"
#include "LensTablePage.h"
#include "MainMaintenance.h"
#include "PtzFormats.h"
#include <QCheckBox>
#include <QElapsedTimer>
#include <QSlider>
#include <QStandardItemModel>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFileDialog>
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
#include <QScreen>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

using namespace CameraWire;

namespace {
#ifdef Q_OS_WIN
QString bitRateChange(int reading, const QString &proposed) {
    return (ui::english() ? QString("Bit rate    Device reading %1 → Proposed %2")
                          : QString("码率    设备读数 %1 → 拟提交 %2"))
        .arg(reading)
        .arg(proposed);
}
#endif

// Translate only generated captions. Device-supplied names, versions and bytes remain verbatim.
QString inspectorText(const QByteArray &frame) {
    const auto report = inspect(frame);
    if (!ui::english())
        return pretty(report);
    if (report.contains("issue"))
        return ui::text(report.value("issue").toString());
    QStringList lines;
    if (report.value("example").toBool())
        lines << ui::text("合成示例");
    const auto code = number(frame, 5);
    lines << hex(code, 4) + "  ·  " + ui::text(commandName(code)) + ui::text("  ·  XOR 通过");
    for (const auto &entry : report.value("fields").toArray()) {
        const auto field = entry.toObject();
        auto value = field.value("value").toString();
        if (code == 0x0B1E)
            value = ui::codedCaption(value);
        lines << ui::text(field.value("name").toString()) + "    " + value;
    }
    lines << ui::text(report.value("limit").toString());
    return lines.join('\n');
}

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
// The main client uses the first seven-byte field of 0E05. Unknown formats
// must not reopen a stream after a device-side encoding change.
bool supports2139(const QByteArray &version) {
    if (version.size() != 51)
        return false;
    int value = 0;
    for (int i = 1; i < 8; i += 2) {
        if ((i > 1 && version[i - 1] != '.') || version[i] < '0' || version[i] > '9')
            return false;
        value = value * 10 + version[i] - '0';
    }
    return value >= 2139;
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
    bool proportional = QSettings().value("desktop/proportionalSpeed", true).toBool();
    void setProportionalSpeed(bool enabled) {
        if (proportional == enabled)
            return;
        // End the original motion with its own stop packets before changing the speed policy.
        if (extended && moving)
            stopMotion();
        proportional = enabled;
        QSettings().setValue("desktop/proportionalSpeed", enabled);
        syncProportionalSpeed();
        emit owner->proportionalSpeedChanged(enabled);
    }
    void syncProportionalSpeed() {
        const QSignalBlocker guard(scale);
        scale->setChecked(extended && proportional);
        if (!scale->isChecked() && warningCode == 0x0C08)
            warn(0, {});
    }
    void setMaintenanceAdmin(bool enabled) {
        maintenanceAdmin = enabled;
        if (monitor)
            monitor->setWiperDemoAvailable(enabled);
        if (!enabled && maintenance->online())
            maintenance->disconnected();
        maintenance->refresh();
    }
    std::function<QImage(const QString &)> frameProvider;
    explicit DevicePanel(DevicePage *parent) : QWidget(parent), owner(parent) {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *row = new QHBoxLayout(connectionBar);
        row->setContentsMargins(0, 0, 0, 0);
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
        layout->addWidget(connectionBar);
        layout->addWidget(status);
        warning->setObjectName("deviceWarning");
        warning->setStyleSheet("color:#ffdda8; background:#544435; padding:5px 9px");
        warning->hide();
        layout->addWidget(warning);
        encodingStatus->setObjectName("deviceEncodingStatus");
        encodingStatus->hide();
        layout->addWidget(encodingStatus);
        encodingTimer.setTimerType(Qt::PreciseTimer);
        connect(&encodingTimer, &QTimer::timeout, this, &DevicePanel::encodingProgress);
        layout->addWidget(tabs, 1);
        buildSummary();
        buildParameters();
        buildMotion();
        buildInspector();
        networkScroll->setWidgetResizable(true);
        networkScroll->setWidget(network);
        tabs->addTab(networkScroll, "网络设置");
        auto *tableScroll = new QScrollArea;
        tableScroll->setWidgetResizable(true);
        tableScroll->setWidget(tables);
        tabs->addTab(tableScroll, "倍率表更新");
        auto *serviceScroll = new QScrollArea;
        serviceScroll->setWidgetResizable(true);
        serviceScroll->setWidget(maintenance);
        tabs->addTab(serviceScroll, "设备维护");
        connect(maintenance->findChild<QPushButton *>("btnModifyPw"), &QPushButton::clicked, this,
                &DevicePanel::changePassword);
        maintenance->defaultsApplied = [this] {
            if (!extended && speed->maximum() >= 8)
                speed->setValue(8);
        };
        maintenance->session = [this] {
            const bool active =
                connected && session.ready() && loggedIn && announced && !queryOnly && !userStopped;
            const bool ready = active && session.idle() && !cameraBusy() && !moving && !pendingQuery &&
                               !pendingMaintenance && !firmware && !editingFence && !fenceRequest &&
                               !encodingTimer.isActive();
            return MainMaintenance::Session{active ? connectedHost : QString(), cache.value(0x0E05),
                                            generation, maintenanceAdmin, ready};
        };
        maintenance->request = [this](int code, const QByteArray &payload) {
            const bool displayRead = (code == 0x0B20 || code == 0x0B27) && payload.isEmpty();
            const bool displayWrite = (code == 0x0B1B || code == 0x0B28) && payload == QByteArray(1, 0);
            const bool service = (code == 0x0E02 || code == 0x0E03 || code == 0x0E04) &&
                                 maintenancePayload(code, payload, connectedHost);
            const bool group = maintenance->factoryActive();
            if ((group ? !maintenance->expectedFactoryRequest(code, payload)
                       : !service && !displayRead && !displayWrite) ||
                !maintenanceAdmin || !maintenance->online() || !session.idle() || !connected || queryOnly ||
                !loggedIn || !announced || userStopped || firmware || pendingQuery || moving ||
                cameraBusy() || editingFence || (pendingMaintenance && !mainDispatch) ||
                (code == 0x0E03 && pendingMaintenance != 0x0E02))
                return false;
            mainDispatch = true;
            pendingMaintenance = code;
            if (group && code == 0x0D09) {
                for (int query : factory::queries())
                    clearReading(query);
                clearReading(0x0B05);
            } else if (displayWrite)
                clearReading(code == 0x0B1B ? 0x0B20 : 0x0B27);
            enableTools(false);
            return session.request(code, payload);
        };
        maintenance->complete = [this](const QString &text, bool close, bool stopVideo) {
            if (!mainDispatch)
                return;
            mainDispatch = false;
            pendingMaintenance = 0;
            logLine(text);
            if (close || !session.idle()) {
                userStopped = true;
                if (stopVideo)
                    emit owner->maintenancePreviewStopped(connectedHost);
                session.cancel();
            } else {
                enableTools(session.ready());
            }
        };
        connect(
            tables, &LensTablePage::request, this, [this](const QString &ip, int code, const QByteArray &p) {
                const bool begin = code == 0x0D0F && !pendingMaintenance && tables->isVisible() && !moving &&
                                   !cameraBusy() && !editingFence && !QApplication::activeModalWidget();
                const bool end = code == 0x0D10 && pendingMaintenance == 0x0D0F && p.isEmpty();
                if ((!begin && !end) || !tables->sending() || !session.idle() || ip.isEmpty() ||
                    ip != connectedHost || !loggedIn || !announced || queryOnly || userStopped ||
                    !connected || firmware || pendingQuery)
                    return tables->result(code, "会话已变化或忙碌，未发送倍率表请求。");
                pendingMaintenance = code;
                if (!session.request(code, p))
                    return tables->result(code, "无法提交倍率表请求。");
                if (pendingMaintenance == code)
                    enableTools(false);
            });
        connect(tables, &LensTablePage::complete, this, [this](const QString &text) {
            if (pendingMaintenance != 0x0D0F && pendingMaintenance != 0x0D10)
                return;
            pendingMaintenance = 0;
            logLine("倍率表  " + text);
            if (!session.idle()) {
                userStopped = true;
                session.cancel();
            } else
                enableTools(session.ready());
        });
        network->dispatch = [this](int code, const QByteArray &data) { requestNetwork(code, data); };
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
                finishEncoding(false);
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
            status->setText(ui::english() && text == "发送 " + commandName(code)
                                ? ui::text("发送 ") + ui::text(commandName(code))
                                : ui::text(text));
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
                armMixRead();
                emit owner->readyForData(connectedHost);
            }
            if (session.ready())
                emit owner->monitorReady(connectedHost, loggedIn);
        });
        connect(&session, &Session::ended, this, [this] {
            areaNotice.clear();
            ++areaRevision;
            mixTimer.stop();
            sessionProof.clear();
            sessionAccount.clear();
            if (pendingMaintenance == 0x0A04) {
                pendingMaintenance = 0;
                userStopped = true;
                warn(0x0A04, "未获得改密结果。请先核对设备，不会自动重试。");
            }
            if (pendingMaintenance == 0x0B33) {
                pendingMaintenance = 0;
                userStopped = true;
                warn(0x0B33, "连接已中断，屏蔽区操作未确认。请核对设备画面。");
            }
            finishEncoding(false);
            if (mainDispatch) {
                userStopped = true;
                maintenance->disconnected();
            }
            if (pendingMaintenance == 0x0D0F || pendingMaintenance == 0x0D10) {
                pendingMaintenance = 0;
                userStopped = true;
            }
            tables->sessionEnded();
            if (networkWrite) {
                networkWrite = pendingMaintenance = 0;
                userStopped = true;
                network->result("连接已中断，未确认网络设置。请先核对当前地址。");
            }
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
            secondAxis.stop();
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
            discardDrafts();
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
        mixTimer.setSingleShot(true);
        mixTimer.setTimerType(Qt::PreciseTimer);
        connect(&mixTimer, &QTimer::timeout, this, [this] {
            if (!canReadMix())
                return;
            if (!session.idle() || cameraBusy() || moving || editingFence || pendingQuery ||
                pendingMaintenance || firmware || QApplication::activeModalWidget()) {
                mixTimer.start(100);
                return;
            }
            fetch(0x0B21);
        });
        connect(tabs, &QTabWidget::currentChanged, this, [this] {
            stopMotion();
            armMixRead();
        });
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
        monitor->setWiperDemoAvailable(maintenanceAdmin);
        updateVelocity();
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
#ifdef Q_OS_WIN
            // The TVMS monitor shortcut needs a selected device. Keep the
            // standalone parameter page accessible for offline inspection.
            if (monitorTarget.isEmpty()) {
                auto *prompt = new QMessageBox(QMessageBox::Information, {},
                                               ui::english() ? "Select a device before opening its settings."
                                                             : "请先选择设备再打开参数设置。",
                                               QMessageBox::Ok, monitor);
                prompt->setAttribute(Qt::WA_DeleteOnClose);
                prompt->setObjectName("monitorSelectDevice");
                auto *timer = new QTimer(prompt);
                auto tick = [prompt, left = 4]() mutable {
                    if (left == 0)
                        return prompt->accept();
                    prompt->setWindowTitle((ui::english() ? QString("Prompt · %1 s") : QString("提示 · %1 秒"))
                                               .arg(left--));
                };
                tick();
                connect(timer, &QTimer::timeout, prompt, tick);
                timer->start(1000);
                prompt->open();
                return;
            }
#endif
            tabs->setCurrentIndex(1);
            emit owner->parametersRequested(true);
        });
        connect(monitor, &MonitorPanel::overview, this, [this] {
            if (!matches())
                return;
            tabs->setCurrentIndex(0);
            emit owner->parametersRequested();
        });
        connect(monitor, &MonitorPanel::regions, owner, &DevicePage::regionsRequested);
        connect(monitor, &MonitorPanel::transmissionRequested, owner, &DevicePage::transmissionRequested);
        connect(monitor, &MonitorPanel::ignoreRequested, this, &DevicePanel::changeIgnore);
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
        connect(monitor, &MonitorPanel::acquisitionRequested, this, [this] {
            if (matches() && !moving && !pendingQuery && session.idle())
                emit owner->acquisitionRequested(connectedHost);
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
        discardDrafts();
        monitorTarget = dest;
        resetAreaSelection();
        syncMonitor();
    }

    void setMonitorSettingsMode(bool enabled) {
        // The monitor owns the session. Do not offer a second login or
        // disconnect action inside its settings window.
        connectionBar->setVisible(!enabled);
    }

    bool selectMonitorParameter(int code) {
        return matches() && loggedIn && announced && openParameter(code, false);
    }

    QStringList settingReadback(int code) const {
        if (!matches() || !loggedIn || !announced || !cache.contains(code))
            return {};
        const auto bytes = cache.value(code);
        if (code == 0x0E05) {
            const auto data = inspect(encode(code, bytes)).value("versions").toArray();
            QStringList result;
            const QStringList names = ui::english() ? QStringList{"Firmware", "Software", "Algorithm", "Device"}
                                                     : QStringList{"固件", "软件", "算法", "设备"};
            for (int i = 0; i < 4; ++i)
                result << names.at(i) + "   " + data.at(i).toString().simplified();
            return result;
        }
        if (code == 0x0B10)
            return {QString::fromLatin1(bytes.mid(1, 14))};
        const auto setting = decode(code, bytes, algorithm);
        if (setting.fields.isEmpty())
            return setting.detail.split('\n', Qt::SkipEmptyParts);
        QStringList result;
        for (const auto &field : setting.fields) {
            const auto value = field.choices.value(field.value, QString::number(field.value));
            const auto text = code == 0x0B1E ? ui::codedCaption(value) : ui::text(value);
            result << (setting.fields.size() == 1 ? text : ui::text(field.title) + "   " + text);
            // The four coordinates are input placeholders, not a device reply.
            if (code == 0x0B09)
                break;
        }
        if (code == 0x0B1E)
            result << setting.detail.section('\n', 0, 0);
        return result;
    }

    void resetAreaSelection() {
        ++areaRevision;
        areaNotice.clear();
        if (warningCode == 0x0B33)
            warn(0x0B33, {});
    }

    void setMonitorDeviceType(const QString &ip, const QString &type, int channel, int direction) {
        const auto address = canonical(ip);
        if (monitor)
            monitor->tools->setScanDirection(address, channel, direction);
        if (address == areaIp && type == areaType && channel == areaChannel)
            return;
        resetAreaSelection();
        areaIp = address;
        areaType = type;
        areaChannel = channel;
        syncMonitor(-1);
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
        if (mainDispatch) {
            if (code)
                refuse("当前操作尚未结束，未发送维护指令。");
            return;
        }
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

    bool showThresholdDetails(const QString &ip) {
        if (!connected || userStopped || !loggedIn || !announced || queryOnly || connectedHost.isEmpty() ||
            canonical(ip) != connectedHost || !session.idle() || pendingMaintenance || pendingQuery || firmware ||
            moving || cameraBusy() || editingFence || QApplication::activeModalWidget())
            return false;
        return openParameter(0x0B34);
    }

    std::function<bool()> captureSetup(int channel, std::function<bool()> validPreview) {
        const auto revision = generation, selection = areaRevision;
        const QString ip = connectedHost;
        return [this, revision, selection, ip, channel, validPreview] {
            auto unchanged = [&] {
                return revision == generation && selection == areaRevision && ip == connectedHost &&
                       channel == areaChannel && maintenanceAdmin && monitor && monitor->isVisible() &&
                       !captureCommand && ignoreAccess() && validPreview();
            };
            const auto serial = cache.value(0x0D08);
            const int address = serial.size() == 7 ? (quint8(serial.at(5)) >> 4) : 0;
            if (editingFence || !address || !unchanged()) {
                QMessageBox::warning(
                    monitor, ui::text("数据采集"),
                    ui::text(
                        "请由管理员登录已绑定的 AI-Camera 或 Littro-IPC，确认通道、视频和镜头地址后重试。"));
                return false;
            }
            AcquisitionResult result;
            {
                QScopedValueRollback<bool> busy(editingFence, true);
                result = prepareCapture(monitor, session, ip, channel, address, captureCommand, unchanged);
            }
            if (result.sent && revision == generation && ip == connectedHost && session.ready()) {
                for (int code : {0x0B17, 0x0B27, 0x0B09}) {
                    if (result.readings.contains(code))
                        receive(code, result.readings.value(code), {}, {});
                    else
                        clearReading(code);
                }
                if (selection == areaRevision)
                    areaNotice =
                        result.ignoreCleared ? ui::text("设备已应答清空屏蔽区，未读回区域。") : QString();
            }
            if (!result.message.isEmpty())
                logLine(result.message);
            syncMonitor(-1);
            return result.ready && unchanged();
        };
    }

    bool canDragVideo() const {
        if (editingFence || fenceRequest || moving || cameraBusy() || pendingQuery || pendingMaintenance ||
            firmware)
            return false;
        if (!connected)
            return true;
        const auto mode = cache.value(0x0B09);
        return session.idle() && !userStopped && !(mode.size() == 2 && quint8(mode[1]) == 2);
    }

    void interruptMotion() {
        ++generation;
        discardDrafts();
        if (monitor)
            monitor->tools->cancelConfirmation();
        stopMotion();
    }

    void shutdown() {
        stopMotion();
        password->clear();
        userStopped = true;
        finishEncoding(false);
        session.shutdown();
    }

  protected:
    bool event(QEvent *e) override {
        if (e->type() == QEvent::WindowDeactivate)
            stopMotion();
        return QWidget::event(e);
    }

    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        armMixRead();
    }

    void hideEvent(QHideEvent *e) override {
        mixTimer.stop();
        stopMotion();
        QWidget::hideEvent(e);
    }

  private:
    DevicePage *owner;
    QWidget *connectionBar = new QWidget;
    Session session;
    QPointer<MonitorPanel> monitor;
    QString monitorTarget, areaIp, areaType;
    int areaChannel = -1;
    quint64 areaRevision = 0;
    // 0B33 reports a command status only. Never cache a draft as device geometry.
    quint64 sentAreaRevision = 0;
    QString areaNotice, sentAreaAction;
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
    ParameterFile::Groups drafts;
    QPushButton *saveGroups = button(ui::english() ? "Save settings…" : "保存配置…");
    QPushButton *loadGroups = button(ui::english() ? "Load settings…" : "载入配置…");
    QPushButton *discard = button(ui::english() ? "Discard drafts" : "清除待确认项");
    QPushButton *read = button("读取此项"), *readAll = button("读取全部"), *apply = button("确认修改…");
    QLabel *note = caption(""), *raw = caption(""), *settingTitle = caption("");
    QMap<int, QToolButton *> parameterGroups;
    QScrollArea *parameterScroll = new QScrollArea;
    bool folded = false;
    QLabel *encodingStatus = caption("");
    QString encodingHost;
    QTimer encodingTimer, mixTimer;
    bool mixRequested = false;
    QElapsedTimer encodingClock;
    bool encodingConfirmed = false, resumeAttempted = false;
    QFormLayout *fields = new QFormLayout;
    QList<QWidget *> editors;
    Setting current;
    QWidget *pad = new QWidget;
    QList<QPushButton *> motionKeys;
    QPushButton *readSerial = button("读取串口 ID");
    QSpinBox *ptzId = spin(0, 15, 0), *speed = spin(1, 63, clientDefaults::handSpeed);
    QTimer motionTimer;
    QTimer secondAxis;
    QByteArray secondStart, secondStop;
    QElapsedTimer zoomAge;
    QComboBox *format = new QComboBox;
    QSpinBox *step = spin(1, 63, 1), *limit = spin(1, 63, 63);
    QCheckBox *scale = new QCheckBox("按变倍降低速度");
    bool extended = false;
    QPlainTextEdit *source = new QPlainTextEdit, *result = viewer();
    QString connectedHost, lastError, sessionAccount;
    QByteArray sessionProof;
    bool connected = false, queryOnly = false, moving = false, loggedIn = false, announced = false;
    bool userStopped = false, wasOnline = false;
    int pendingQuery = 0, pendingBand = 0, pendingMaintenance = 0;
    NetworkSettings *network = new NetworkSettings;
    LensTablePage *tables = new LensTablePage;
    MainMaintenance *maintenance = new MainMaintenance;
    bool maintenanceAdmin = false, mainDispatch = false;
    QScrollArea *networkScroll = new QScrollArea;
    int networkWrite = 0;
    QString expectedPeripheral;
    bool editingFence = false;
    int captureCommand = 0;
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
            // These are values, even when a reported name matches a translated button.
            value->setObjectName("deviceReading" + QString::number(i));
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
        catalogList->setObjectName("deviceCatalog");
        settingTitle->setObjectName("deviceParameterTitle");
        for (const auto &item : catalog()) {
            const auto title = ui::text(QString::fromUtf8(item.name));
            auto *entry = new QListWidgetItem(hex(item.code, 4) + "    " + title, catalogList);
            entry->setToolTip(title);
            entry->setData(Qt::UserRole, item.code);
        }
        catalogList->setMinimumWidth(ui::english() ? 240 : 178);
        catalogList->setMaximumWidth(ui::english() ? 280 : 230);
        catalogList->setCurrentRow(0);
        auto *side = new QVBoxLayout;
        auto *actions = new QHBoxLayout;
        saveGroups->setObjectName("deviceSaveGroups");
        loadGroups->setObjectName("deviceLoadGroups");
        discard->setObjectName("deviceDiscardGroups");
        discard->hide();
        actions->addWidget(saveGroups);
        actions->addWidget(loadGroups);
        side->addLayout(actions);
        side->addWidget(discard);
        side->addWidget(catalogList, 1);
        h->addLayout(side);
        connect(saveGroups, &QPushButton::clicked, this, [this] { parameterFile(true); });
        connect(loadGroups, &QPushButton::clicked, this, [this] { parameterFile(false); });
        connect(discard, &QPushButton::clicked, this, [this] { discardDrafts(); });
        auto *v = new QVBoxLayout;
        auto *groups = new QHBoxLayout;
        auto addGroup = [this, groups](int code, const QString &name, const QString &title) {
            auto *group = new QToolButton;
            group->setObjectName(name);
            group->setText(title);
            group->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            group->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            parameterGroups[code] = group;
            groups->addWidget(group);
            connect(group, &QToolButton::clicked, this, [this, code] {
                if (code == selected() && !folded && code != 0x0E0E) {
                    folded = true;
                    updateGroup();
                } else
                    openParameter(code);
            });
        };
        addGroup(0x0E0E, "deviceImageConfig", "图像配置");
        addGroup(0x0B34, "deviceCustomParameters", "自定义参数");
        addGroup(0x0B21, "deviceImageMix", "画面融合");
        v->addLayout(groups);
        auto *row = new QHBoxLayout;
        row->addWidget(settingTitle, 1);
        row->addWidget(read);
        read->setObjectName("deviceReadItem");
        row->addWidget(readAll);
        row->addWidget(apply);
        apply->setObjectName("deviceWriteItem");
        v->addLayout(row);
        auto *scroll = parameterScroll;
        scroll->setWidgetResizable(true);
        auto *content = new QWidget;
        auto *body = new QVBoxLayout(content);
        body->addWidget(note);
        auto *networkLink = button("打开网络设置");
        networkLink->setObjectName("deviceNetworkSettings");
        body->addWidget(networkLink, 0, Qt::AlignLeft);
        connect(networkLink, &QPushButton::clicked, this, [this] { tabs->setCurrentWidget(networkScroll); });
        connect(catalogList, &QListWidget::currentRowChanged, this, [this, networkLink] {
            networkLink->setVisible(selected() == 0x0B13 || selected() == 0x0B29 || selected() == 0x0B31 ||
                                    selected() == 0x0B38);
        });
        networkLink->hide();
        fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        body->addLayout(fields);
        raw->setTextInteractionFlags(Qt::TextSelectableByMouse);
        body->addWidget(raw);
        body->addStretch();
        scroll->setWidget(content);
        v->addWidget(scroll, 1);
        h->addLayout(v, 1);
        tabs->addTab(page, "参数读写");
        connect(catalogList, &QListWidget::currentRowChanged, this, [this] {
            folded = false;
            showSetting();
        });
        connect(catalogList, &QListWidget::itemClicked, this, [this] {
            if (folded)
                openParameter(selected());
        });
        connect(read, &QPushButton::clicked, this, [this] {
            folded = false;
            updateGroup();
            fetch(selected());
        });
        connect(readAll, &QPushButton::clicked, this, [this] {
            for (const auto &item : catalog())
                fetch(item.code);
        });
        connect(apply, &QPushButton::clicked, this, &DevicePanel::writeSetting);
        showSetting();
    }

    int selected() const { return catalogList->currentItem()->data(Qt::UserRole).toInt(); }

    void markDrafts() {
        discard->setVisible(!drafts.isEmpty());
        for (int i = 0; i < catalogList->count(); ++i) {
            auto *item = catalogList->item(i);
            const auto code = item->data(Qt::UserRole).toInt();
            const bool staged = drafts.contains(code);
            item->setData(Qt::BackgroundRole, staged ? QVariant(QColor("#ffe3a2")) : QVariant());
            item->setData(Qt::ForegroundRole, staged ? QVariant(QColor("#42300b")) : QVariant());
            auto font = item->font();
            font.setBold(staged);
            item->setFont(font);
            item->setToolTip(ui::text(commandName(code)) +
                             (staged ? (ui::english() ? " · Pending" : " · 待确认") : ""));
        }
    }

    void discardDrafts(int code = 0) {
        if (drafts.isEmpty() || (code && !drafts.contains(code)))
            return;
        if (code)
            drafts.remove(code);
        else
            drafts.clear();
        markDrafts();
        if (!code || code == selected())
            showSetting();
    }

    void parameterFile(bool saving) {
        const bool en = ui::english();
        const auto revision = generation;
        auto available = [&] {
            return revision == generation && connected && !queryOnly && loggedIn && announced &&
                   !userStopped && session.idle() && !pendingMaintenance && !pendingQuery &&
                   !moving && !cameraBusy() && !firmware && !editingFence;
        };
        if (!available()) {
            status->setText(en ? "Log in and wait for the current operation to finish." :
                                 "请登录设备，等待当前操作完成。");
            return;
        }
        const auto before = cache;
        auto groups = ParameterFile::snapshot(before);
        if (groups.isEmpty()) {
            status->setText(en ? "Read device settings first." : "请先读取需要保存或比对的参数。");
            return;
        }
        auto choose = [&] {
            QFileDialog file(this, saving ? saveGroups->text() : loadGroups->text());
            file.setOption(QFileDialog::DontUseNativeDialog);
            file.setAcceptMode(saving ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
            file.setFileMode(saving ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
            file.setNameFilter("TOFU6 (*.json)");
            file.setDefaultSuffix("json");
            const auto area = file.screen()->availableGeometry().size();
            file.resize(file.size().boundedTo(area - QSize(38, 56)));
            if (saving)
                file.selectFile("TOFU6-parameters.json");
            return file.exec() == QDialog::Accepted ? file.selectedFiles().value(0) : QString();
        };
        if (!saving) {
            const auto path = choose();
            if (path.isEmpty())
                return;
            groups = ParameterFile::load(path);
            if (groups.isEmpty()) {
                status->setText(en ? "Unable to read a TOFU6 configuration file." :
                                     "无法读取配置。请使用 TOFU6 导出的 JSON 文件。");
                return;
            }
        }
        auto unchanged = [&] {
            if (available() && std::all_of(groups.keyBegin(), groups.keyEnd(), [&](int code) {
                    return before.value(code) == cache.value(code);
                }))
                return true;
            status->setText(en ? "Session or readings changed. Read again." : "会话或读数已变化，请重新读取。");
            return false;
        };
        if (!unchanged())
            return;
        const auto selection = ParameterFile::select(this, before, groups, saving);
        if (selection.isEmpty() || !unchanged())
            return;
        if (saving) {
            const auto path = choose();
            if (!path.isEmpty() && unchanged())
                status->setText(ParameterFile::save(path, selection)
                    ? (en ? QString("Saved %1 groups. ") : QString("已保存 %1 组参数。")).arg(selection.size()) + path
                    : (en ? "Could not save the file." : "保存失败，请检查文件路径和写入权限。"));
            return;
        }
        drafts = selection;
        markDrafts();
        openParameter(drafts.firstKey());
        showSetting();
        status->setText((en ? QString("%1 drafts. Confirm each highlighted group and check the readback.")
                            : QString("已载入 %1 组草稿，请逐组确认高亮项并核对读回。")).arg(drafts.size()));
    }

    bool openParameter(int code, bool readMissing = true) {
        for (int row = 0; row < catalogList->count(); ++row) {
            if (catalogList->item(row)->data(Qt::UserRole).toInt() != code)
                continue;
            tabs->setCurrentIndex(1);
            catalogList->setCurrentRow(row);
            folded = false;
            updateGroup();
            if (readMissing && !cache.contains(code) && session.idle() && !pendingQuery && !pendingMaintenance && !firmware)
                fetch(code);
            return true;
        }
        return false;
    }

    bool editableSetting() const {
        return session.ready() && current.writable() && !pendingQuery && !pendingMaintenance && !firmware &&
               (selected() != 0x0B05 || !labels(algorithm).isEmpty()) &&
               ((selected() != 0x0E0E && selected() != 0x0B44) || (loggedIn && announced && !userStopped));
    }

    void updateGroup() {
        for (auto it = parameterGroups.cbegin(); it != parameterGroups.cend(); ++it) {
            const bool active = selected() == it.key() && !folded;
            it.value()->setArrowType(active ? Qt::DownArrow : Qt::RightArrow);
            it.value()->setToolTip(active && it.key() != 0x0E0E
                                       ? ui::text("收起当前参数")
                                       : ui::text("打开%1").arg(ui::text(commandName(it.key()))));
        }
        parameterScroll->setVisible(!folded);
        apply->setEnabled(!folded && editableSetting());
    }

    bool canReadMix() const {
        return isVisible() && tabs->currentIndex() == 1 && !queryOnly && session.ready() && loggedIn &&
               announced && !userStopped && supports2139(cache.value(0x0E05)) && !mixRequested;
    }

    void armMixRead() {
        mixTimer.stop();
        if (canReadMix())
            mixTimer.start(50);
    }

    void fetch(int code) {
        if (moving || cameraBusy() || pendingMaintenance || firmware || !session.request(code, code == 0x0D08 ? QByteArray(1, 1) : QByteArray()))
            status->setText("请先建立会话，或等已提交的请求完成。");
        else if (code == 0x0B21) {
            mixRequested = true;
            mixTimer.stop();
        }
        syncMonitor(-1);
    }

    void requestNetwork(int code, const QByteArray &data) {
        if (!session.idle() || !connected || queryOnly || userStopped || firmware || pendingMaintenance ||
            pendingQuery || moving || cameraBusy() || editingFence || QApplication::activeModalWidget())
            return network->result("会话正忙或已断开，未发送。");
        if (!code) {
            fetch(0x0B13);
            fetch(0x0B29);
            fetch(0x0B31);
            fetch(0x0B38);
            return;
        }
        const int query = NetworkSettings::readbackCode(code);
        if (!loggedIn || !announced || !network->isVisible() ||
            !(((code == 0x0B14 || query) && data.size() == 60) ||
              (code == 0x0B18 && !data.isEmpty() && data.size() <= 2048)))
            return network->result("请在已登录的设备上核对网络参数。");
        networkWrite = pendingMaintenance = code;
        expectedPeripheral = query ? canonical(QString::fromLatin1(data.left(15))) : QString();
        if (!session.request(code, data)) {
            networkWrite = pendingMaintenance = 0;
            return network->result("无法发送网络设置。请检查控制会话。");
        }
        if (networkWrite) {
            enableTools(false);
            network->result("已提交，等待设备应答…");
        }
        if (!query)
            emit owner->networkRestartRequested(connectedHost);
    }

    void networkReply(int code, const QByteArray &p, const QString &error) {
        QString issue = error;
        if (issue.isEmpty() && p.size() != 1)
            issue = "应答长度不符";
        const int query = NetworkSettings::readbackCode(code);
        if (query && issue.isEmpty()) {
            pendingMaintenance = query;
            network->result("已应答，正在读回" + NetworkSettings::peripheralName(query) + "…");
            if (session.request(query))
                return;
            issue = "无法读回";
        }
        networkWrite = pendingMaintenance = 0;
        const bool disconnect = !query || p.isEmpty();
        if (disconnect)
            userStopped = true;
        const QString name = code == 0x0B18   ? "设备拉流地址"
                             : code == 0x0B14 ? "设备地址"
                                              : NetworkSettings::peripheralName(query);
        const auto message = name + (issue.isEmpty() ? "已应答，需重新连接核实。" : "更新未确认，" + issue);
        if (query) {
            clearReading(query);
            network->updateReading(query, {});
        }
        network->result(message);
        logLine(message);
        if (disconnect)
            session.cancel();
        else
            enableTools(session.ready());
    }

    void showSetting() {
        editors.clear();
        while (fields->rowCount())
            fields->removeRow(0);
        const int code = selected();
        settingTitle->setText(ui::text(commandName(code)));
        apply->setEnabled(false);
        raw->clear();
        current = {};
        updateGroup();
        if (!cache.contains(code)) {
            note->setText(
                ui::text(session.ready() ? "点击「读取此项」获取当前值。" : "建立会话后可以读取参数。"));
            return;
        }
        const auto p = cache.value(code);
        current = decode(code, p, algorithm);
        const bool editable = editableSetting();
        note->setText(code == 0x0E05 && ui::english() ? inspectorText(encode(code, p)) : ui::text(current.detail));
        if (code == 0x0E0E)
            note->setText(ui::text(!loggedIn ? "请登录设备后修改视频编码。"
                          : supports2139(cache.value(0x0E05))
                              ? "更新将结束预览和录像。读回一致时约 10 秒后尝试恢复原预览，录像需手动恢复。"
                              : "固件较旧或版本未知。更新后请手动恢复预览和录像。"));
        if (code == 0x0B44 && !loggedIn)
            note->setText("请登录设备后修改雨刷模式。");
        const auto staged = drafts.value(code);
        if (!staged.isEmpty())
            note->setText((ui::english() ? QString("Draft from file. Reading again discards it.\n")
                                         : QString("文件草稿，尚未写入。重新读取将清除此项。\n")) + note->text());
        raw->setText(ui::text("载荷    ") + QString::fromLatin1(p.toHex(' ').toUpper()));
        for (const auto &f : current.fields) {
            QWidget *widget = nullptr;
            if (code == 0x0E0E) {
                auto *combo = new QComboBox;
                const int index = editors.size();
                combo->setObjectName(index == 0   ? "deviceResolution"
                                     : index == 1 ? "deviceBitRate"
                                                  : "deviceCodec");
                if (index == 1) {
#ifdef Q_OS_WIN
                    // TVMS also displays 4M for unrecognised readings. Only an explicit
                    // choice of the 4M preset should replace those two bytes with 4096.
                    const QList<QPair<int, QString>> presets = {
                        {4096, "4M"}, {2048, "2M"}, {1536, "1.5M"}, {1024, "1M"}, {512, "0.5M"}};
                    for (const auto &preset : presets)
                        combo->addItem(QString("%1 (%2)").arg(preset.second).arg(preset.first), preset.first);
                    if (combo->findData(f.value) < 0)
                        combo->addItem((ui::english() ? QString("Keep %1 (TVMS shows 4M)")
                                                      : QString("保留原值 %1（原厂显示 4M）"))
                                           .arg(f.value),
                                       f.value);
                    connect(combo, &QComboBox::currentTextChanged, combo,
                            [this, combo, reading = f.value, hint = note->text()](const QString &text) {
                                note->setText(combo->currentData().toInt() == reading
                                                  ? hint
                                                  : hint + "\n" + bitRateChange(reading, text));
                            });
#else
                    for (int kb : {4096, 2048, 1536, 1024, 512})
                        combo->addItem(QString::number(kb / 1024.) + "M", kb);
#endif
                } else {
                    const QList<int> order = index == 0 ? QList<int>{3, 0, 1, 2} : QList<int>{0, 1};
                    for (int key : order) {
                        auto label = f.choices.value(key);
#ifdef Q_OS_WIN
                        if (index == 2)
                            label.remove('.');
#endif
                        combo->addItem(label, key);
                    }
                }
                if (combo->findData(f.value) < 0)
                    combo->addItem(ui::text("设备原值 ") + QString::number(f.value), f.value);
                combo->setCurrentIndex(combo->findData(f.value));
                widget = combo;
            } else if (f.choices.isEmpty())
                widget = spin(qMin(f.low, f.value), qMax(f.high, f.value), f.value);
            else {
                auto *combo = new QComboBox;
                for (auto it = f.choices.constBegin(); it != f.choices.constEnd(); ++it)
                    combo->addItem(code == 0x0B1E ? ui::codedCaption(it.value()) : it.value(), it.key());
                if (combo->findData(f.value) < 0)
                    combo->addItem(ui::text("未知值 ") + QString::number(f.value), f.value);
                combo->setCurrentIndex(combo->findData(f.value));
                widget = combo;
            }
            if (!staged.isEmpty()) {
                const int n = staged.at(editors.size());
                if (auto *combo = qobject_cast<QComboBox *>(widget))
                    combo->setCurrentIndex(combo->findData(n));
                else
                    qobject_cast<QSpinBox *>(widget)->setValue(n);
            }
            widget->setEnabled(editable);
            editors << widget;
#ifdef Q_OS_WIN
            // The Windows form puts codec before bit rate. Keep editors in wire/file order.
            if (code == 0x0E0E && editors.size() == 3) {
                fields->insertRow(1, ui::text(f.title), widget);
                QWidget::setTabOrder(editors.at(0), widget);
                QWidget::setTabOrder(widget, editors.at(1));
                continue;
            }
#endif
            fields->addRow(ui::text(f.title), widget);
        }
        updateGroup();
    }

    bool matches() const {
        return !monitorTarget.isEmpty() && monitorTarget == connectedHost && connected && session.ready() &&
               !queryOnly && !userStopped;
    }

    bool cameraBusy() const { return monitor && monitor->tools->busy(); }

    void syncMonitor(int code = 0) {
        maintenance->refresh();
        const bool validId = session.ready() && cache.contains(0x0D08);
        const bool idle = !cameraBusy() && !pendingQuery && !pendingMaintenance && !firmware && session.idle();
        tables->setSession(
            connected && session.ready() && loggedIn && announced && !userStopped ? connectedHost : QString(),
            cache.value(0x0E05), idle && !moving && !editingFence);
        network->updateAccess(connected && session.ready() && !userStopped ? connectedHost : QString(),
                              loggedIn && announced, idle && !moving && !editingFence && !userStopped);
        readSerial->setEnabled(idle);
        format->setEnabled(idle && !moving && loggedIn && validId && !editingFence);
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
            monitor->setIgnoreAccess(ignoreAccess() && !editingFence, matches() ? areaNotice : QString());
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
        if (code == 0x0B44 && (!loggedIn || !announced || userStopped))
            return;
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
                const auto text = [&](int v) {
                    return ui::codedCaption(field.choices.value(v, QString::number(v)));
                };
                changes << ui::text(field.title) + "    " + text(field.value) + " → " + text(n);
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

    bool ignoreAccess() const {
        return matches() && loggedIn && announced && areaIp == connectedHost && areaChannel >= 0 &&
               (areaType == "AI-Camera" || areaType == "Littro-IPC") && !moving && !cameraBusy() &&
               !pendingQuery && !pendingMaintenance && !firmware && !fenceRequest && session.idle();
    }

    void changePassword() {
        const quint64 stamp = generation;
        const auto ip = connectedHost;
        const auto account = sessionAccount;
        const int endpoint = port->value();
        auto valid = [&] {
            return generation == stamp && !account.isEmpty() && sessionAccount == account &&
                   user->text() == account && connectedHost == ip && endpoint == port->value() &&
                   maintenanceAdmin && maintenance->isVisible() && !maintenance->online() &&
                   maintenance->session().ready;
        };
        if (!valid())
            return;
        const auto payload =
            confirmDevicePassword(maintenance, ip, endpoint, account, valid, [&](const QString &old) {
                const auto login = loginPayload(ip, account, old);
                return !login.isEmpty() &&
                       QCryptographicHash::hash(login, QCryptographicHash::Sha256) == sessionProof;
            });
        if (payload.isEmpty() || !valid())
            return;
        pendingMaintenance = 0x0A04;
        userStopped = true;
        sessionProof.clear();
        if (!session.request(0x0A04, payload)) {
            pendingMaintenance = 0;
            session.cancel();
            warn(0x0A04, "改密未发送，请重新登录。");
            return;
        }
        emit owner->changingPassword(ip, endpoint);
        enableTools(false);
    }

    void changeIgnore(bool clear) {
        const quint64 revision = generation, selection = areaRevision;
        const auto ready = [&] {
            return revision == generation && selection == areaRevision && ignoreAccess() && monitor &&
                   monitor->isVisible() && frameProvider;
        };
        if (editingFence || !ready() || QApplication::activeModalWidget())
            return;
        const QImage image = frameProvider(connectedHost);
        if (image.isNull()) {
            warn(0x0B33, "请先打开同一设备的视频，再修改屏蔽区。");
            return;
        }
        const auto refresh = qScopeGuard([this] { syncMonitor(-1); });
        const QString title = ui::text(clear ? "清空屏蔽区" : "绘制屏蔽区");
        QString change = ui::text("清空设备上的全部屏蔽区。");
        QByteArray payload;
        {
            QScopedValueRollback<bool> lock(editingFence, true);
            payload = clear ? QByteArray::fromHex("0DFF00")
                            : editFence(monitor, connectedHost, image, {}, change, true);
            if (payload.isEmpty() || !ready())
                return;
            const QString message =
                ui::text("%1  %2  通道 %3").arg(connectedHost, areaType).arg(areaChannel) + "\n" + change +
                "\n" + ui::text("此操作将修改设备设置，无法自动读回。确认发送？");
            if (QMessageBox::question(monitor, title, message, QMessageBox::Yes | QMessageBox::Cancel,
                                      QMessageBox::Cancel) != QMessageBox::Yes)
                return;
        }
        if (!ready() || frameProvider(connectedHost).size() != image.size()) {
            syncMonitor(-1);
            logLine("视频或会话已变化，未修改屏蔽区。");
            return;
        }
        sentAreaRevision = areaRevision;
        sentAreaAction =
            clear ? ui::text("通道 %1 · 清空全部屏蔽区").arg(areaChannel)
                  : ui::text("通道 %1 · 写入屏蔽区（%2 点）").arg(areaChannel).arg(quint8(payload[2]));
        if (warningCode == 0x0B33)
            warn(0x0B33, {});
        areaNotice = sentAreaAction + ui::text("，等待设备应答。");
        pendingMaintenance = 0x0B33;
        if (!session.request(0x0B33, payload)) {
            pendingMaintenance = 0;
            areaNotice.clear();
            warn(0x0B33, "屏蔽区操作未发送。");
            return;
        }
        if (pendingMaintenance) {
            enableTools(false);
            logLine(areaNotice);
        }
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
        QScopedValueRollback<bool> lock(editingFence, true);
        const auto payload = editFence(monitor, connectedHost, image, original, change);
        if (payload.isEmpty() || !ready() || cache.value(0x0B17) != previous)
            return;
        confirm(0x0B17, 0x0B16, previous, payload, {change}, true);
    }

    void writeSetting() {
        if (folded || !editableSetting())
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
            if (n != f.value) {
#ifdef Q_OS_WIN
                if (code == 0x0E0E && i == 1) {
                    changes << bitRateChange(f.value, c->currentText());
                    continue;
                }
                if (code == 0x0E0E && i == 2) {
                    changes << ui::text(f.title) + "    " + f.choices.value(f.value) + " → " + f.choices.value(n);
                    continue;
                }
#endif
                const auto before = c ? c->itemText(c->findData(f.value)) : QString::number(f.value);
                changes << ui::text(f.title) + "    " + before + " → " + (c ? c->currentText() : QString::number(n));
            }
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
        QString impact;
        if (code == 0x0E0E) {
            const auto gap = ui::english() ? QString(" ") : QString();
            impact = ui::text("\n\n更新应答后将结束该地址的预览并停止录像，录像需要手动恢复。") + gap +
                     ui::text("设备参数将锁定约 13 秒。") + gap;
            impact += ui::text(supports2139(cache.value(0x0E05)) ? "读回一致时约 10 秒后尝试恢复原预览。"
                                                               : "固件较旧或版本未知，预览也需要手动恢复。");
        }
        if (QMessageBox::question(
                front ? static_cast<QWidget *>(monitor.data()) : this, ui::text("确认修改设备参数"),
                ui::text("%1  ·  %2\n\n%3\n\n将写入设备并请求读回。请确认设备型号与参数含义。")
                        .arg(connectedHost, ui::text(commandName(code)), changes.join('\n')) +
                    impact,
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        if (before != generation || !session.idle() || moving || cameraBusy() || firmware || pendingQuery ||
            pendingMaintenance ||
            ((code == 0x0E0E || code == 0x0B44) && (!loggedIn || !announced || userStopped)) ||
            cache.value(code) != original ||
            (code == 0x0B17 && (!loggedIn || !monitor || !monitor->isVisible() || !frameProvider ||
                                frameProvider(connectedHost).isNull())) ||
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

    // Hold the original query lock through the 13-second device reconfiguration
    // window. The readback is independent of the delayed video restart.
    void pauseEncoding() {
        const QString address = connectedHost;
        encodingHost = address;
        encodingConfirmed = resumeAttempted = false;
        emit owner->encodingPreviewPaused(address);
        if (encodingHost != address)
            return;
        // Stop callbacks can drain a recording. Count the full delay from
        // their return, so none of that work shortens the quiet interval.
        encodingClock.start();
        encodingTimer.start(250);
        encodingProgress();
        QTimer::singleShot(0, this, [this] { catalogList->scrollToItem(catalogList->currentItem()); });
        if (!session.request(0x0E0E)) {
            warn(0x0E0E, "视频编码未能读回，不自动恢复预览。");
            clearReading(0x0E0E);
        }
    }

    void encodingProgress() {
        if (encodingHost.isEmpty())
            return;
        if (!loggedIn || !announced || connectedHost != encodingHost || userStopped || !session.ready())
            return finishEncoding(false);
        const auto elapsed = encodingClock.elapsed();
        if (elapsed >= 13000)
            return finishEncoding(true);
        const bool allowed = supports2139(cache.value(0x0E05));
        if (elapsed >= 10000 && !resumeAttempted) {
            resumeAttempted = true;
            if (encodingConfirmed && allowed && session.idle()) {
                const auto address = encodingHost;
                emit owner->encodingPreviewResumeRequested(address);
                if (encodingHost != address)
                    return;
                logLine("视频编码读回一致，已请求恢复原预览。录像需手动恢复。");
            }
        }
        const auto reason = !allowed             ? QString("固件较旧或版本未知，请手动恢复预览。")
                            : !encodingConfirmed ? QString("读回一致后才会尝试恢复预览。")
                            : resumeAttempted    ? QString("请核对预览。录像需手动恢复。")
                                                 : QString("准备恢复原预览。");
        encodingStatus->setText(QString("%1 · 视频编码更新，%2 秒后解锁。%3")
                                    .arg(encodingHost)
                                    .arg(13 - elapsed / 1000)
                                    .arg(reason));
        encodingStatus->show();
    }

    void finishEncoding(bool elapsed) {
        if (encodingHost.isEmpty())
            return;
        const auto address = encodingHost;
        encodingHost.clear();
        encodingTimer.stop();
        encodingStatus->hide();
        pendingQuery = 0;
        if (elapsed) {
            enableTools(session.ready());
            logLine("视频编码更新等待结束。请核对预览，录像需手动恢复。");
        }
        emit owner->encodingPreviewFinished(address);
    }

    void buildMotion() {
        auto *page = new QWidget;
        auto *body = new QVBoxLayout(page);
        auto *h = new QHBoxLayout(pad);
        auto *grid = new QGridLayout;
        const QStringList titles{"↖", "↑", "↗",      "←",      "停止",   "→",     "↙",
                                 "↓", "↘", "变倍 +", "变倍 −", "聚焦 +", "聚焦 −"};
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
        secondAxis.setSingleShot(true);
        secondAxis.setTimerType(Qt::PreciseTimer);
        connect(&secondAxis, &QTimer::timeout, this, [this] {
            if (moving && (!extended || !loggedIn || !session.idle() || motionTimer.remainingTime() <= 0 ||
                           !session.control(secondStart))) {
                stopMotion();
                warn(0x0D0C, "第二轴未能启动，已请求停止。请现场检查。");
            }
        });
        h->addLayout(grid);
        auto *options = new QFormLayout;
        ptzId->setObjectName("devicePtzId");
        speed->setObjectName("devicePtzSpeed");
        step->setObjectName("devicePtzStep");
        limit->setObjectName("devicePtzLimit");
        scale->setObjectName("deviceScalePtz");
        format->setObjectName("devicePtzFormat");
        format->addItems({"普通 Pelco-D", "LPP（未确认停止）", "扩展 Pelco-D"});
        qobject_cast<QStandardItemModel *>(format->model())->item(1)->setEnabled(false);
        connect(format, &QComboBox::currentIndexChanged, this, [this](int index) {
            if ((index != 0 && index != 2) || !format->isEnabled() || moving || cameraBusy() || !loggedIn ||
                !session.idle() || QApplication::activeModalWidget()) {
                QSignalBlocker guard(format);
                format->setCurrentIndex(extended ? 2 : 0);
                return;
            }
            setFormat(index == 2);
            logLine("手动云台已切换至" + format->currentText() + "，仅本次连接有效。");
        });
        connect(limit, &QSpinBox::valueChanged, this, [this] { updateVelocity(); });
        connect(step, &QSpinBox::valueChanged, this, [this] { updateVelocity(); });
        options->addRow("手动控制格式", format);
        options->addRow("云台 ID", ptzId);
        options->addRow("速度", speed);
        options->addRow("速度上限", limit);
        options->addRow("速度步长", step);
        scale->setEnabled(false);
        connect(scale, &QCheckBox::toggled, this, [this](bool enabled) {
            if (extended)
                setProportionalSpeed(enabled);
            else
                syncProportionalSpeed();
        });
        options->addRow(scale);
        connect(readSerial, &QPushButton::clicked, this, [this] { fetch(0x0D08); });
        options->addRow(readSerial);
        options->addRow(caption(ui::text("请按设备型号选择格式。按住运动，松开停止，单次最长 2 秒。") +
                                (ui::english() ? " " : "") +
                                ui::text("扩展格式仅用于手动控制，使用全景扫描前请切回普通格式。")));
        h->addLayout(options, 1);
        body->addWidget(pad);
        body->addStretch();
        tabs->addTab(page, "云台与镜头");
    }

    void updateVelocity() {
        step->setMaximum(limit->value());
        speed->setMaximum(limit->value());
        speed->setSingleStep(step->value());
        if (!monitor)
            return;
        monitor->velocity->setToolTip(format->currentText());
        if (auto *slider = monitor->findChild<QSlider *>("monitorHandSpeed")) {
            slider->setToolTip(format->currentText());
            slider->setMaximum(limit->value());
            slider->setSingleStep(step->value());
            slider->setPageStep(extended ? step->value() : 10);
        }
        monitor->velocity->setMaximum(limit->value());
        monitor->velocity->setSingleStep(step->value());
        monitor->velocity->setFixedWidth(extended ? 76 : 52);
        if (auto *scan = monitor->findChild<QPushButton *>("monitorScan")) {
            scan->setEnabled(!extended);
            scan->setToolTip(extended ? "请先切回普通 Pelco-D" : QString());
        }
    }

    void setFormat(bool useExtended) {
        extended = useExtended;
        const QSignalBlocker guard(format);
        format->setCurrentIndex(extended ? 2 : 0);
        scale->setEnabled(extended);
        syncProportionalSpeed();
        limit->setMaximum(extended ? 30000 : 63);
        limit->setValue(limit->maximum());
        updateVelocity();
        step->setValue(extended ? 500 : 1);
        speed->setValue(extended ? 1000 : clientDefaults::handSpeed);
    }

    void beginMotion(int direction) {
        stopMotion();
        if (firmware || pendingMaintenance || pendingQuery || !session.idle() || !cache.contains(0x0D08))
            return;
        const int id = ptzId->value();
        const int camera = quint8(cache.value(0x0D08).at(5)) >> 4;
        QByteArray packet;
        secondStart.clear();
        secondStop.clear();
        if (direction == 32 || direction == 64) {
            packet = lensCommand(id, camera, direction == 32 ? Lens::ZoomIn : Lens::ZoomOut);
            releasePacket = lensCommand(id, camera, Lens::ZoomStop);
        } else if (direction == 256 || direction == 128) {
            packet = lensCommand(id, camera, direction == 256 ? Lens::FocusIn : Lens::FocusOut);
            releasePacket = lensCommand(id, camera, Lens::FocusStop);
        } else if (extended) {
            if (!loggedIn)
                return;
            int zoom = 100;
            if (direction && scale->isChecked()) {
                const auto state = cache.value(0x0C08);
                if (!zoomAge.isValid() || zoomAge.elapsed() > 1500 || state.size() != 14 || !number(state, 0))
                    return warn(0x0C08, "没有最新变倍值，已阻止运动。请核对设备状态。");
                zoom = number(state, 0);
            }
            const auto order = extendedMotion(id, direction, speed->value(), zoom);
            if (order.first.isEmpty())
                return warn(0x0D0C, "当前速度或方向不可用，未发送。");
            packet = order.first;
            releasePacket = order.stopFirst;
            secondStart = order.second;
            secondStop = order.stopSecond;
        } else {
            packet = pelco(id, direction, speed->value());
            releasePacket = pelco(id, 0, 0);
        }
        if (session.control(packet)) {
            moving = (direction != 0);
            if (moving) {
                format->setEnabled(false);
                motionTimer.start(2000);
                if (!secondStart.isEmpty())
                    secondAxis.start(100);
            } else if (!secondStart.isEmpty() && !session.control(secondStart))
                warn(0x0D0C, "第二轴停止未发送，请现场检查。");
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
        secondAxis.stop();
        const bool first = session.control(releasePacket);
        const bool second = secondStop.isEmpty() || session.control(secondStop);
        if (!first || !second)
            warn(0x0D0C, "停止指令未发送，请现场检查。");
        syncMonitor(-1);
    }

    void buildInspector() {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *row = new QHBoxLayout;
        row->addWidget(caption("仅本地解析一帧 8888 回包"), 1);
        for (int code : {0x0B1E, 0x0E05}) {
            auto *sample = button(hex(code, 4) + ui::text(" 示例"));
            sample->setObjectName("deviceSample" + hex(code, 4));
            row->addWidget(sample);
            connect(sample, &QPushButton::clicked, this, [this, code] {
                source->setPlainText(QString::fromLatin1(example(code).toHex(' ').toUpper()));
                result->setPlainText(inspectorText(example(code)));
            });
        }
        auto *go = button("解析");
        go->setObjectName("deviceParse");
        source->setObjectName("deviceSampleInput");
        result->setObjectName("deviceSampleOutput");
        row->addWidget(go);
        connect(go, &QPushButton::clicked, this,
                [this] { result->setPlainText(inspectorText(fromHex(source->toPlainText()))); });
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
        saveGroups->setEnabled(yes && !pendingQuery && !queryOnly);
        loadGroups->setEnabled(saveGroups->isEnabled());
        read->setEnabled(yes && !pendingQuery);
        readAll->setEnabled(yes && !pendingQuery);
        pad->setEnabled(yes);
        showSetting();
        syncMonitor(-1);
    }

    void reset() {
        network->reset();
        mixTimer.stop();
        mixRequested = false;
        zoomAge.invalidate();
        setFormat(false);
        discardDrafts();
        cache.clear();
        queryFrames.clear();
        lastError.clear();
        fenceRequest = 0;
        warn(0, {});
        algorithm = 0;
        for (auto *l : values)
            l->setText("—");
        for (int i = 0; i < catalogList->count(); ++i) {
            const auto code = catalogList->item(i)->data(Qt::UserRole).toInt();
            catalogList->item(i)->setText(hex(code, 4) + "    " + ui::text(commandName(code)));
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
        sessionAccount = keep && !login.isEmpty() ? user->text() : QString{};
        sessionProof = sessionAccount.isEmpty() ? QByteArray{}
                                                : QCryptographicHash::hash(login, QCryptographicHash::Sha256);
        loggedIn = false;
        password->clear();
        lockHost(true);
        emit owner->hostChanged(connectedHost);
        reportStatus("连接中");
        status->setText(ui::text("正在连接 ") + connectedHost);
        session.start(connectedHost, quint16(port->value()), login, keep);
    }

    void reportStatus(const QString &message) {
        emit owner->controlStatus(connectedHost, port->value(), message);
    }

    void logLine(const QString &message) { logActivity(message, true); }

    void logActivity(const QString &message, bool showOnMonitor) {
        journal->appendPlainText(QTime::currentTime().toString("HH:mm:ss") + "    " + connectedHost + "    " +
                                 message);
        status->setText(message);
        if (showOnMonitor && monitor && matches())
            monitor->showStatus(message);
        emit owner->activity(message);
    }

    void clearReading(int code) {
        discardDrafts(code);
        cache.remove(code);
        emit owner->settingsReadbackChanged(code);
        queryFrames.remove(code);
        for (int i = 0; i < catalogList->count(); ++i) {
            auto *item = catalogList->item(i);
            if (item->data(Qt::UserRole).toInt() == code)
                item->setText(hex(code, 4) + "    " + ui::text(commandName(code)) + "   !");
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

    void receive(int code, const QByteArray &p, QString err, const QByteArray &frame) {
        if (captureCommand && code == captureCommand)
            return;
        if (code == 0x0A04) {
            if (pendingMaintenance != code)
                return;
            pendingMaintenance = 0;
            userStopped = true;
            const bool ok = err.isEmpty() && p == QByteArray(1, 0);
            const bool rejected = p.size() == 1 && p.at(0) != 0;
            const QString result = ok         ? "设备已应答改密成功。请使用新密码重新登录核实。"
                                   : rejected ? "设备拒绝改密。会话已断开，请核对设备账号。"
                                              : "未获得改密结果。请先核对设备，不会自动重试。";
            session.cancel();
            warn(0x0A04, ok ? QString{} : result);
            logLine(result);
            return;
        }
        if (code == 0x0B33 && pendingMaintenance == code) {
            pendingMaintenance = 0;
            const bool current = sentAreaRevision == areaRevision && matches();
            const QString message =
                sentAreaAction + (err.isEmpty() ? ui::text("，已应答，未读回。请核对设备画面。")
                                                : ui::text("，操作未确认，") + ui::text(err));
            if (current) {
                areaNotice = message;
                if (!err.isEmpty() || warningCode == code)
                    warn(code, err.isEmpty() ? QString() : message);
            }
            enableTools(session.ready());
            logActivity(message, current);
            return;
        }
        if (mainDispatch && code == pendingMaintenance) {
            discardDrafts(code);
            if (maintenance->factoryActive()) {
                if (err.isEmpty() && factory::validValue(code, p)) {
                    cache[code] = p;
                    if (code == 0x0D08)
                        ptzId->setValue(quint8(p.at(5)) & 15);
                    if (code == 0x0B1E) {
                        if (algorithm != (p.at(1) & 15))
                            clearReading(0x0B05);
                        algorithm = p.at(1) & 15;
                        queryFrames[code] = frame;
                        values[0]->setText(ui::codedCaption(model(algorithm)));
                        values[2]->setText(ui::codedCaption(band(quint8(p.at(1)) >> 4)));
                    }
                }
            } else if ((code == 0x0B20 || code == 0x0B27) && err.isEmpty())
                cache[code] = p;
            maintenance->reply(code, p, err);
            return;
        }
        if (code == 0x0E0F && err.isEmpty() && p.size() != 1)
            err = "视频编码应答长度不符";
        const auto name = ui::text(commandName(code));
        if (code == 0x0B13 || code == 0x0B29 || code == 0x0B31 || code == 0x0B38)
            network->updateReading(code, err.isEmpty() ? p : QByteArray());
        if (networkWrite && code == pendingMaintenance && code == networkWrite) {
            networkReply(code, p, err);
            return;
        }
        if (monitor && monitor->tools->receive(code, p, err)) {
            syncMonitor(code);
            return;
        }
        if (code == 0x0D0C && !err.isEmpty() && moving) {
            warn(code, "云台应答异常，已请求停止。请现场检查。");
            stopMotion();
        }
        if (code == 0x0B36) {
            const QString message =
                err.isEmpty() ? "基准点命令已应答，请核对实际画面。" : "基准点未确认，" + err;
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
        if ((code == 0x0D0F || code == 0x0D10) && code == pendingMaintenance) {
            tables->result(code,err);
            return;
        }
        if (!networkWrite && pendingMaintenance && code == pendingMaintenance) {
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
                if (encodingHost.isEmpty())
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
            if (code == 0x0C08) {
                zoomAge.restart();
                if (warningCode == code && number(p, 0))
                    warn(0, {});
            }
            logLine(name + "    " + decode(code, p, algorithm).detail);
        } else if (code == 0x0D0C) {
            logLine("云台控制收到应答");
        } else if (writing) {
            if (pendingBand)
                logLine("波段切换已应答，正在复核设备波段与模型。");
            else
                logLine(name + ui::text(" 已应答，准备读回"));
            if (code == 0x0E0F)
                pauseEncoding();
            else
                fetch(pendingQuery);
        } else {
            if (code == warningCode)
                warn(0, {});
            const int previousAlgorithm = algorithm;
            discardDrafts(code);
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
                values[0]->setText(ui::codedCaption(model(algorithm)));
                values[2]->setText(ui::codedCaption(band(quint8(p.at(1)) >> 4)));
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
                logLine(name + ui::text(equal ? " 读回一致" : " 读回与发送值不同，请核实"));
                verified = equal;
                if (equal && code == 0x0B09 && matches())
                    emit owner->modeConfirmed(connectedHost);
                if (!equal)
                    warn(code, name + (ui::english() ? " · " : "") + ui::text("读回与发送值不同，已显示实际读数，请核实。"));
                if (code == 0x0E0E && !encodingHost.isEmpty())
                    encodingConfirmed = equal;
                else
                    pendingQuery = 0;
                enableTools(session.ready());
            } else
                logLine(name + ui::text(" 已读取"));
            emit owner->settingsReadbackChanged(code);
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
        if (err.isEmpty() &&
            (code == 0x0E05 || code == 0x0B1E || code == 0x0B13 || code == 0x0B34 || code == 0x0B09))
            emit owner->controlReading(connectedHost, code, p);
        if (networkWrite && NetworkSettings::readbackCode(networkWrite) == code &&
            code == pendingMaintenance) {
            const auto reported = network->addressFor(code);
            verified = err.isEmpty() && !reported.isEmpty() && reported == expectedPeripheral;
            const QString message = NetworkSettings::peripheralName(code) +
                                    (verified             ? "读回一致。"
                                     : reported.isEmpty() ? "读回失败，修改未确认。请重新读取。"
                                                          : "读回不符，已显示实际值。");
            networkWrite = pendingMaintenance = 0;
            network->result(message);
            logLine(message);
            enableTools(session.ready());
        }
        for (int i = 0; i < catalogList->count(); ++i) {
            auto *item = catalogList->item(i);
            if (item->data(Qt::UserRole).toInt() == code)
                item->setText(hex(code, 4) + "    " + ui::text(name) +
                              (err.isEmpty() && verified ? "   ✓" : "   !"));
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
bool DevicePage::proportionalSpeed() const {
    return panel->proportional;
}
void DevicePage::setProportionalSpeed(bool enabled) {
    panel->setProportionalSpeed(enabled);
}
void DevicePage::setMaintenanceAdmin(bool enabled) {
    panel->setMaintenanceAdmin(enabled);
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
void DevicePage::setMonitorSettingsMode(bool enabled) {
    panel->setMonitorSettingsMode(enabled);
}
QStringList DevicePage::settingReadback(int code) const {
    return panel->settingReadback(code);
}
bool DevicePage::selectMonitorParameter(int code) {
    return panel->selectMonitorParameter(code);
}
void DevicePage::setMonitorDeviceType(const QString &ip, const QString &type, int channel, int direction) {
    panel->setMonitorDeviceType(ip, type, channel, direction);
}
void DevicePage::setMonitorFrameProvider(std::function<QImage(const QString &)> provider) {
    panel->frameProvider = std::move(provider);
}
std::function<bool()> DevicePage::captureSetup(int channel, std::function<bool()> validPreview) {
    return panel->captureSetup(channel, std::move(validPreview));
}
bool DevicePage::canDragVideo() const {
    return panel->canDragVideo();
}
bool DevicePage::showThresholdDetails(const QString &ip) {
    return panel->showThresholdDetails(ip);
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
