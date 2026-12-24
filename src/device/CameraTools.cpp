#include "CameraTools.h"
#include "DeviceWire.h"
#include "Panorama.h"
#include "desk/Language.h"
#include "desk/ScanPreference.h"
#include <QtWidgets>

using namespace CameraWire;

namespace {
QPushButton *key(const QString &text, const QString &id) {
    auto *b = new QPushButton(text);
    b->setObjectName(id);
    b->setAutoDefault(false);
    b->setFixedHeight(25);
    b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    return b;
}
QString rootKey(const QString &address) {
    return "camera/" + address + "/";
}
} // namespace

CameraTools::CameraTools(QWidget *owner, QVBoxLayout *motion, QVBoxLayout *view, QLabel *mosaic,
                         QSlider *speed, QLabel *speedText)
    : QObject(owner), panel(owner), zoomLabel(speedText), zoom(speed) {
    auto *tools = new QGridLayout;
    tools->setSpacing(4);
    tools->addWidget(focusMode = key("自动聚焦…", "cameraFocusMode"), 0, 0);
    focusMode->setToolTip("切换镜头自动或手动聚焦模式，设备需支持该接口");
    connect(focusMode, &QPushButton::clicked, this, [this] {
        if (!enabled || busy())
            return;
        const auto before = revision;
        QMessageBox choice(QMessageBox::Question, "聚焦模式",
                           "当前聚焦模式无法读回。请确认镜头兼容，选择要切换的模式。", QMessageBox::Cancel,
                           panel);
        auto *automatic = choice.addButton("自动聚焦", QMessageBox::ActionRole);
        auto *manual = choice.addButton("手动聚焦", QMessageBox::ActionRole);
        choice.setDefaultButton(QMessageBox::Cancel);
        choice.exec();
        auto *picked = choice.clickedButton();
        if (before != revision || (picked != automatic && picked != manual))
            return;
        const auto description = picked == automatic ? QString("自动聚焦") : QString("手动聚焦");
        if (!confirm("切换至" + description + "。该操作会改变镜头设置。"))
            return;
        label = description;
        active = FocusMode;
        // frmDeviceAIConfig::downAutoFocus uses sendPenetrate, distinct from 101 calibration.
        auto payload = QByteArray::fromHex("008100043802ff");
        payload[0] = payload[2] = char(lensId);
        payload[5] = char(picked == automatic ? 2 : 3);
        dispatch(0x0D0C, payload);
    });
    tools->addWidget(calibrate = key("101 校准", "cameraCalibrate"), 0, 1);
    tools->addWidget(diagnostics = key("透传查询…", "cameraDiagnostics"), 1, 0);
    tools->addWidget(podButton = key("光电吊舱…", "cameraPod"), 1, 1);
    makePodDialog();
    motion->addLayout(tools);
    calibrate->setToolTip("仅适用于支持原版 101 号聚焦校准的镜头，需确认并等待五步应答");
    diagnostics->setToolTip("查看并发送原版 pan、tilt、zoom、stop 四项命令");

    presets = new QTableWidget(20, 5);
    presets->setObjectName("monitorPresets");
    presets->installEventFilter(this);
    presets->setToolTip("选中表格后按 F1–F4 调用前四行。已分配的页面快捷键优先。");
    presets->setHorizontalHeaderLabels({"编号", "名称", "运动", "添加", "删除"});
    presets->verticalHeader()->hide();
    presets->verticalHeader()->setDefaultSectionSize(27);
    presets->horizontalHeader()->setMinimumSectionSize(28);
    presets->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    presets->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    presets->setColumnWidth(0, 47);
    presets->setSelectionBehavior(QTableWidget::SelectRows);
    presets->setSelectionMode(QTableWidget::SingleSelection);
    presets->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    presets->setFixedHeight(153);
    presets->setStyleSheet("QTableWidget, QHeaderView::section { font-size:12px; padding:0px; }");
    view->addWidget(presets);
    restoreRows();
    const QStringList actions{"调用", "设置", "清除"};
    for (int col = 2; col < 5; ++col) {
        presets->setColumnWidth(col, 34);
        for (int row = 0; row < 20; ++row) {
            const auto title = actions[col - 2];
            auto *b = key(QStringList{"▶", "+", "×"}[col - 2],
                          QString("cameraPreset%1Row%2").arg(col - 2).arg(row));
            b->setToolTip(title + "设备预置位");
            if (col == 2 && row < 4)
                b->setToolTip(QString("表格内按 F%1 调用此行，发送前需确认。").arg(row + 1));
            b->setAccessibleName(title + "第 " + QString::number(row + 1) + " 行预置位");
            presets->setCellWidget(row, col, b);
            connect(b, &QPushButton::clicked, this, [this, row, col, title] {
                presets->selectRow(row);
                const int number = presets->item(row, 0)->text().toInt();
                const auto command = presetCommand(ptzId, CameraWire::Preset(col - 2), number);
                const QString description = QString("%1预置位 %2").arg(title).arg(number);
                const QString impact = col == 2   ? "云台可能立即转动，请确认范围内没有障碍。"
                                       : col == 3 ? "将覆盖该编号原有位置。"
                                                  : "将清除设备保存的位置。";
                const QString name = presets->item(row, 1)->text();
                const auto prompt = QString("%1 · %2\n%3").arg(description, name, impact);
                if (command.isEmpty() || !confirm(prompt) || presets->item(row, 1)->text() != name ||
                    !presets->isVisible() || presets->item(row, 0)->text().toInt() != number)
                    return;
                label = description;
                presetRow = row;
                presetNumber = number;
                presetColumn = col;
                active = Preset;
                dispatch(0x0D0C, command);
            });
        }
    }
    connect(presets, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        QSignalBlocker guard(presets);
        const auto text = item->text().trimmed();
        bool valid = !address.isEmpty() && !text.isEmpty() && text.size() <= 60;
        if (item->column() == 0) {
            const int value = text.toInt();
            valid = valid && value >= 1 && value <= 65535;
            for (int row = 0; row < presets->rowCount(); ++row)
                if (row != item->row() && presets->item(row, 0)->text().toInt() == value)
                    valid = false;
        }
        if (!valid) {
            item->setText(item->data(Qt::UserRole).toString());
            return emit activity("请填写不重复的编号（1–65535）和有效名称。");
        }
        const QString value = item->column() ? text : QString::number(text.toInt());
        item->setData(Qt::UserRole, value);
        item->setText(value);
        item->setToolTip(value);
        QSettings().setValue(rootKey(address) + QString("preset/%1/%2").arg(item->row()).arg(item->column()),
                             value);
        showPresetMark(item->row());
    });

    scanner = new Panorama(owner, mosaic);
    scanner->image = [this] { return image ? image() : QImage(); };
    auto *showScan = key("全景扫描…", "monitorScan");
    auto *entry = new desk::ScanEntry(showScan);
    view->addWidget(entry);
    connect(entry, &desk::ScanEntry::availabilityChanged, this,
            [this, entry] { scanner->setReady(enabled && !busy() && entry->allowed()); });
    connect(showScan, &QPushButton::clicked, scanner, [this, entry] {
        if (entry->allowed())
            scanner->open();
    });
    connect(scanner, &Panorama::startRequested, this, [this, entry](const QString &parameters) {
        if (!entry->allowed() || !confirm(parameters) || !entry->allowed())
            return;
        if (!scanner->canBegin())
            return emit activity(ui::text("视频、姿态或参数已变化，未启动扫描。"));
        label = "全景扫描";
        active = Scan;
        scanner->begin(ptzId);
    });
    connect(scanner, &Panorama::aimRequested, this, [this, entry](int heading) {
        if (!entry->allowed() || !scanner->canAim() ||
            !confirm(ui::text("转到拼接图水平角 %1°，俯仰角不变。请确认现场运动范围与停机条件。")
                         .arg(heading / 100., 0, 'f', 2)) ||
            !entry->allowed() || !scanner->canAim())
            return;
        label = "拼接图定位";
        active = Scan;
        scanner->aim(heading);
    });
    connect(scanner, &Panorama::packet, this, [this](const QByteArray &data) { dispatch(0x0D0C, data); });
    connect(scanner, &Panorama::stopped, this, [this](const QString &why, bool acknowledged) {
        if (active != Scan)
            return;
        if (acknowledged)
            return finish(label == "拼接图定位" ? why : why + " 停止命令已应答。");
        const bool stopped = emergencyStop && emergencyStop(pelco(ptzId, 0, 0));
        finish(why + (stopped ? " 已发送停止。" : " 未能发送停止，请立即现场检查。"));
    });
    delay.setSingleShot(true);
    delay.setTimerType(Qt::PreciseTimer);
    connect(&delay, &QTimer::timeout, this, &CameraTools::calibrationStep);
    connect(calibrate, &QPushButton::clicked, this, [this] {
        if (active == Calibrate)
            return interrupt();
        if (!confirm("执行 101 聚焦校准\n会调用 101 号预置位并改变镜头设置。请确认机型与原版兼容，"
                     "现场可随时停机。中断无法撤销已发送步骤。"))
            return;
        active = Calibrate;
        step = 0;
        calibrationStep();
    });
    connect(zoom, &QSlider::valueChanged, this, [this](int value) {
        if (!enabled || busy())
            return;
        label = QString("变倍速度 %1").arg(value);
        active = Speed;
        dispatch(0x0D0C, lensCommand(ptzId, lensId, Lens::Speed, value));
    });

    auto *dialog = new QDialog(owner);
    dialog->setObjectName("cameraQueries");
    dialog->setWindowTitle("云台和镜头透传");
    auto *layout = new QVBoxLayout(dialog);
    auto *table = queryTable = new QTableWidget(4, 4);
    table->setHorizontalHeaderLabels({"名称", "类型", "指令", "发送"});
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table->setColumnWidth(0, 68);
    table->setColumnWidth(1, 68);
    table->setColumnWidth(3, 59);
    table->setEditTriggers(QTableWidget::NoEditTriggers);
    table->verticalHeader()->setDefaultSectionSize(30);
    layout->addWidget(table);
    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel("返回值"));
    feedback = new QLineEdit;
    feedback->setObjectName("cameraQueryResult");
    feedback->setReadOnly(true);
    feedback->setMinimumWidth(100);
    feedback->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    row->addWidget(feedback, 1);
    auto *clear = key("清空", "cameraQueryClear");
    clear->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    clear->setFixedWidth(56);
    row->addWidget(clear);
    connect(clear, &QPushButton::clicked, feedback, &QLineEdit::clear);
    layout->addLayout(row);
    dialog->resize(480, 235);
    connect(diagnostics, &QPushButton::clicked, this, [this, table, dialog] {
        for (int i = 0; i < 4; ++i) {
            const auto frame = i == 2 ? QByteArray::fromHex("81090447ff")
                                      : pelco(ptzId,
                                              i == 0   ? 0x51
                                              : i == 1 ? 0x53
                                                       : 0,
                                              0)
                                            .mid(1);
            table->setItem(i, 2, new QTableWidgetItem(QString::fromLatin1(frame.toHex(' ').toUpper())));
        }
        dialog->open();
    });
    for (int i = 0; i < 4; ++i) {
        auto *send = key("▶", "cameraQuery" + QString::number(i));
        const auto name = QStringList{"pan", "tilt", "zoom", "stop"}[i];
        table->setItem(i, 0, new QTableWidgetItem(name));
        table->setItem(i, 1, new QTableWidgetItem(i == 2 ? "相机" : "云台"));
        table->setCellWidget(i, 3, send);
        send->setAccessibleName("发送 " + name);
        connect(send, &QPushButton::clicked, this, [this, i, table, name] {
            if (busy() || !enabled)
                return;
            const int route = i == 2 ? lensId : ptzId;
            const auto bytes = QByteArray::fromHex(table->item(i, 2)->text().toLatin1());
            label = name;
            active = Query;
            feedback->setText("等待应答");
            dispatch(i == 2 ? 0x0D0B : 0x0D0C, QByteArray(1, char(route)) + bytes);
        });
    }
    updateButtons();
}

bool CameraTools::eventFilter(QObject *target, QEvent *event) {
    if (target != presets || event->type() != QEvent::KeyPress || !presets->hasFocus() ||
        !presets->isEnabled() || !presets->isVisible() || QApplication::activeModalWidget())
        return false;
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->modifiers() != Qt::NoModifier || keyEvent->key() < Qt::Key_F1 ||
        keyEvent->key() > Qt::Key_F4)
        return false;
    // Keep navigation and user-bound shortcuts ahead of the table defaults.
    const QKeySequence sequence(keyEvent->key());
    for (auto *shortcut : presets->window()->findChildren<QShortcut *>())
        if (shortcut->isEnabled() && shortcut->keys().contains(sequence))
            return false;
    if (!keyEvent->isAutoRepeat() && enabled && !busy()) {
        const int row = keyEvent->key() - Qt::Key_F1;
        if (auto *go = qobject_cast<QPushButton *>(presets->cellWidget(row, 2))) {
            presets->scrollToItem(presets->item(row, 0));
            go->click();
        }
    }
    return true;
}

QString CameraTools::presetMark(int number) const {
    return rootKey(address) + QString("presetAck/%1/%2").arg(ptzId).arg(number);
}

void CameraTools::showPresetMark(int row) {
    const QSignalBlocker guard(presets);
    const int number = presets->item(row, 0)->text().toInt();
    const bool set = !address.isEmpty() && ptzId >= 0 && QSettings().value(presetMark(number)).toBool();
    for (int col : {0, 1}) {
        auto *item = presets->item(row, col);
        item->setForeground(set ? QBrush(Qt::red) : QBrush());
        item->setToolTip(set ? QString("%1\n本机收到过设置应答，未读回设备位置。").arg(item->text())
                             : item->text());
    }
}

void CameraTools::restoreRows() {
    const QSignalBlocker guard(presets);
    QSettings settings;
    for (int row = 0; row < 20; ++row) {
        const auto key = rootKey(address) + QString("preset/%1/").arg(row);
        const QString id = QString::number(row < 2 ? 100 + row : row);
        const QString name = row == 0 ? "Reset position" : row == 1 ? "Focus Calibration" : "Preset" + id;
        for (int col = 0; col < 2; ++col) {
            auto text = settings.value(key + QString::number(col), col == 0 ? id : name).toString();
            auto *item = new QTableWidgetItem(text);
            item->setData(Qt::UserRole, text);
            item->setToolTip(text);
            presets->setItem(row, col, item);
        }
        showPresetMark(row);
    }
    confirmedSpeed = qBound(0, settings.value(rootKey(address) + "zoomSpeed", 1).toInt(), 3);
    const QSignalBlocker block(zoom);
    zoom->setValue(confirmedSpeed);
    zoomLabel->setText(QString::number(confirmedSpeed));
}

void CameraTools::setScanDirection(const QString &ip, int channel, int direction) {
    const QString host = channel >= 0 ? canonical(ip) : QString();
    if (host.isEmpty())
        channel = -1;
    if (channel < 0 || (direction != 0 && direction != 1))
        direction = -1;
    if (scanAddress == host && scanChannel == channel && scanDirection == direction)
        return;
    ++revision;
    scanAddress = host;
    scanChannel = channel;
    scanDirection = direction;
    scanner->clearDevice(scanAddress == address ? scanDirection : -1);
}

void CameraTools::refresh(QString ip, int head, int camera, bool ready, QByteArray pose, bool fresh) {
    if (address != ip || ptzId != head || lensId != camera) {
        ++revision;
        interrupt(true);
        address = ip;
        ptzId = head;
        lensId = camera;
        pod->reject();
        feedback->window()->hide();
        feedback->clear();
        scanner->clearDevice(scanAddress == address ? scanDirection : -1);
        restoreRows();
    }
    enabled = ready && !address.isEmpty() && head >= 0 && camera >= 0;
    if (fresh && !pose.isEmpty())
        scanner->telemetry(pose);
    updateButtons();
}

void CameraTools::updateButtons() {
    const bool ready = enabled && !busy();
    presets->setEnabled(ready);
    diagnostics->setEnabled(ready);
    focusMode->setEnabled(ready);
    podButton->setEnabled(ready);
    podFields->setEnabled(ready);
    queryTable->setEnabled(ready);
    zoom->setEnabled(ready);
    calibrate->setEnabled(active == Calibrate || (ready && ptzId == 1 && lensId == 1));
    calibrate->setText(active == Calibrate ? QString("中止校准 %1/5").arg(step) : "101 聚焦校准");
    auto *entry = panel->findChild<desk::ScanEntry *>();
    scanner->setReady(ready && entry && entry->allowed());
}

bool CameraTools::confirm(const QString &message) {
    const auto generation = revision;
    QWidget *parent = panel;
    if (scanner->isVisible())
        parent = scanner;
    if (pod->isVisible())
        parent = pod;
    return enabled && !busy() &&
           QMessageBox::warning(
               parent, ui::text("确认控制相机"),
               ui::text("%1　云台 %2　镜头 %3\n%4").arg(address).arg(ptzId).arg(lensId).arg(message),
               QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes &&
           enabled && !busy() && revision == generation && parent->isVisible();
}

void CameraTools::dispatch(int code, const QByteArray &data) {
    if (!submit || pending || data.isEmpty()) {
        interrupt(true);
        return;
    }
    pending = code;
    if (!submit(code, data)) {
        if (active == Scan)
            scanner->stop("会话不可用，扫描已中止。");
        else
            finish(label + "未发送，请先核对会话和设备 ID。");
        return;
    }
    updateButtons();
    emit stateChanged();
}

void CameraTools::setWiper(bool on) {
    const QString description = on ? "打开雨刷" : "关闭雨刷";
    if (!confirm(description + "。请确认设备使用与原版一致的雨刷接口。"))
        return;
    label = description;
    active = Wiper;
    dispatch(0x0D0C, wiperCommand(ptzId, on));
}

void CameraTools::calibrationStep() {
    static const QByteArray frames[] = {
        QByteArray::fromHex("ff01000700656d"), QByteArray::fromHex("8101043802ff"),
        QByteArray::fromHex("810109832c0201ff"), QByteArray::fromHex("8101043812ff"),
        QByteArray::fromHex("810104370201ff")};
    if (active != Calibrate)
        return;
    if (step == 5)
        return finish("101 聚焦校准五步均已应答，请核对画面。");
    label = QString("聚焦校准 %1/5").arg(step + 1);
    const int i = step++;
    dispatch(i ? 0x0D0B : 0x0D0C, QByteArray(1, char(i ? lensId : ptzId)) + frames[i]);
}

bool CameraTools::receive(int code, const QByteArray &data, const QString &error) {
    if (!pending || code != pending)
        return false;
    pending = 0;
    if (active == Query)
        feedback->setText(error.isEmpty() ? QString::fromLatin1(data.toHex(' ').toUpper()) : error);
    if (!error.isEmpty()) {
        if (active == Scan)
            scanner->stop("扫描指令未确认，" + error);
        else {
            if (active == Calibrate && emergencyStop)
                emergencyStop(pelco(ptzId, 0, 0));
            finish(label + "未确认，" + error);
        }
    } else if (active == Calibrate) {
        delay.start(step < 3 ? 5000 : 200);
    } else if (active == Scan) {
        scanner->acknowledge();
    } else {
        // This is a local acknowledgement history, never a position readback.
        if (active == Preset && presetColumn != 2 && !data.isEmpty() && data.front() == 0 && presetRow >= 0 &&
            presets->item(presetRow, 0)->text().toInt() == presetNumber) {
            const auto key = presetMark(presetNumber);
            if (presetColumn == 3)
                QSettings().setValue(key, true);
            else
                QSettings().remove(key);
            showPresetMark(presetRow);
        }
        if (active == Speed) {
            confirmedSpeed = zoom->value();
            QSettings().setValue(rootKey(address) + "zoomSpeed", confirmedSpeed);
        }
        finish(label +
               ((active == FocusMode || active == PodSetting) ? "请求已应答，镜头状态需现场核实" : "已应答"));
    }
    return true;
}

void CameraTools::finish(const QString &message) {
    delay.stop();
    if (active == PodSetting)
        podStatus->setText(message);
    active = Idle;
    pending = 0;
    if (zoom->value() != confirmedSpeed) {
        const QSignalBlocker guard(zoom);
        zoom->setValue(confirmedSpeed);
        zoomLabel->setText(QString::number(confirmedSpeed));
    }
    updateButtons();
    emit stateChanged();
    emit activity(message);
}

void CameraTools::interrupt(bool endSession) {
    if (active == Scan)
        scanner->stop("全景扫描已停止。");
    else if (active == Calibrate) {
        const bool sent = emergencyStop && emergencyStop(pelco(ptzId, 0, 0));
        finish(sent ? "已中止后续校准步骤并发送停止，请核对镜头。" : "校准中断，停止未发送，请现场检查。");
    } else if (endSession && busy())
        finish(label + "已中断，设备执行结果未知。");
}
