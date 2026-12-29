#include "simulation/Isolation.h"
#include "RangingDialog.h"
#include "DeviceWire.h"
#include "RangeReport.h"
#include "desk/Language.h"
#include <QtNetwork>
#include <QtWidgets>
#include <QtEndian>

namespace {
constexpr int rows = 10;
constexpr int maxLog = 2000;
constexpr int maxFile = 65536;
constexpr int maxHex = 1024;

QString key(int row, int column) {
    return (column ? "Order" : "OrderName") + QString::number(row + 1);
}

QString compactHex(QString input) {
    input.remove(QRegularExpression("\\s+"));
    static const QRegularExpression valid("^[0-9A-Fa-f]+$");
    if (input.size() > maxHex || (input.size() % 2) || !valid.match(input).hasMatch())
        return {};
    return input.toUpper();
}

QString asHex(const QByteArray &bytes) {
    return QString::fromLatin1(bytes.toHex(' ').toUpper());
}

QPushButton *action(const char *caption, const char *name) {
    auto *button = new QPushButton(ui::text(caption));
    button->setObjectName(name);
    button->setAutoDefault(false);
    return button;
}
} // namespace

struct RangingDialog::Impl {
    RangingDialog *window;
    const QString boundAddress;
    QLineEdit *address = new QLineEdit;
    QSpinBox *port = new QSpinBox;
    QCheckBox *osd = new QCheckBox("本地 OSD");
    QComboBox *mode = new QComboBox;
    QComboBox *filter = new QComboBox;
    QPushButton *receive = action("只读接收", "rangingReceive");
#ifdef Q_OS_WIN
    QPushButton *extras = new QPushButton(ui::english() ? "Receive and simulate" : "接收与模拟");
#endif
    QPushButton *importData = action("导入接收数据…", "rangingImport");
    QTableWidget *table = new QTableWidget(rows, 3);
    QTextEdit *log = new QTextEdit;
    QLabel *status = new QLabel;
    QLabel *reading = new QLabel;
    QLabel *notice = new QLabel;
    QWidget *samples = new QWidget;
    QComboBox *example = new QComboBox;
    QLineEdit *reportInput = new QLineEdit;
    QTcpSocket socket;
    QTimer timeout, freshness, fragmentTimeout;
    QByteArray partial;
    bool listening = false;
    enum Kind { All, Input, Local, State };
    struct Record {
        Kind kind;
        QString text;
    };
    QList<Record> history;

    Impl(RangingDialog *owner, const QString &camera, const QString &target)
        : window(owner), boundAddress(CameraWire::canonical(target)) {
        window->setObjectName("rangingDialog");
        window->setWindowTitle(ui::text("激光测距"));
        const auto available = window->screen()->availableGeometry().size() - QSize(28, 66);
        window->resize(QSize(850, 525).boundedTo(available));
        auto *outer = new QVBoxLayout(window);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *scroll = new QScrollArea;
        scroll->setObjectName("rangingScroll");
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        outer->addWidget(scroll);
        auto *contents = new QWidget;
        contents->setMinimumSize(740, 396);
        auto *root = new QVBoxLayout(contents);
        root->setSizeConstraint(QLayout::SetMinimumSize);
        scroll->setWidget(contents);
        auto *top = new QHBoxLayout;
        root->addLayout(top);
        address->setObjectName("rangingAddress");
        address->setReadOnly(true);
        address->setText(boundAddress);
        address->setPlaceholderText("测距设备 IPv4");
        address->setMaxLength(15);
        port->setObjectName("rangingPort");
        port->setRange(1, 65535);
        port->setValue(26);
        osd->setObjectName("rangingOsd");
        osd->setToolTip("在此窗口显示最近的测距结果。");
        auto *clear = action("清空日志", "rangingClearLog");
        top->addWidget(new QLabel("IP 地址"));
        top->addWidget(address, 1);
        top->addWidget(new QLabel("端口号"));
        top->addWidget(port);
        top->addWidget(osd);
        auto *saveLog = action("导出日志…", "rangingExportLog");
#ifdef Q_OS_WIN
        // TVMS hides both legacy connection buttons. Keep the read-only
        // receiver as an explicit extension, separate from the title-bar X.
        extras->setAutoDefault(false);
        extras->setObjectName("rangingTools");
        extras->setCheckable(true);
        extras->setVisible(!boundAddress.isEmpty());
        top->addWidget(extras);
#endif
        top->addWidget(saveLog);
        top->addWidget(clear);
        QObject::connect(saveLog, &QPushButton::clicked, window, [this] { exportLog(); });
        auto *tools = new QWidget;
        auto *controls = new QHBoxLayout(tools);
        controls->setContentsMargins(0, 0, 0, 0);
        root->addWidget(tools);
        mode->setObjectName("rangingMode");
        mode->addItems({"设备只读", "本机模拟"});
        if (boundAddress.isEmpty()) {
            mode->setCurrentIndex(1);
            mode->setEnabled(false);
            address->setPlaceholderText(ui::text("离线"));
        }
        controls->addWidget(mode);
        controls->addWidget(receive);
        importData->setToolTip(ui::english() ? "Local binary, ZoomInfo JSON or TJSON recv# log (.txt)"
                                            : "导入本机二进制、ZoomInfo JSON 或 TJSON 接收日志（.txt）");
        controls->addWidget(importData);
        status->setObjectName("rangingStatus");
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        controls->addWidget(status, 1);
        const auto ip = CameraWire::canonical(camera);
        if (!ip.isEmpty())
            controls->addWidget(new QLabel(ui::text("相机") + "  " + ip));
        notice->setObjectName("rangingNotice");
        notice->setWordWrap(true);
        notice->setTextFormat(Qt::PlainText);
        root->addWidget(notice);
        auto *sampleBar = new QHBoxLayout(samples);
        sampleBar->setContentsMargins(0, 0, 0, 0);
        root->addWidget(samples);
        example->setObjectName("rangingExample");
        reportInput->setObjectName("rangingInput");
        reportInput->setClearButtonEnabled(true);
        reportInput->setPlaceholderText(ui::text("粘贴十六进制响应或 ZoomInfo JSON"));
        // Incoming test vectors only. These are never routed to the command table or a socket.
        example->addItem(ui::text("有效距离"), "55 AA 88 01 00 04 D2 5E");
        example->addItem(ui::text("无有效距离"), "55 AA 89 00 00 00 00 88");
        example->addItem(ui::text("校验错误"), "55 AA 88 01 00 04 D2 00");
        example->addItem(ui::text("连续两帧"), "55 AA 88 01 00 04 D2 5E 55 AA 89 01 00 00 4A D3");
        example->addItem("ZoomInfo", R"({"ControlType":"ZoomInfo","LaserRange":123.45})");
        example->addItem(ui::text("自定义输入"), "");
        reportInput->setText(example->currentData().toString());
        auto *preview = action("解析回报", "rangingPreview");
        sampleBar->addWidget(example);
        sampleBar->addWidget(reportInput, 1);
        sampleBar->addWidget(preview);
        QObject::connect(example, &QComboBox::currentIndexChanged, window,
                         [this] { reportInput->setText(example->currentData().toString()); });
        QObject::connect(reportInput, &QLineEdit::textEdited, window, [this] {
            QSignalBlocker block(example);
            example->setCurrentIndex(example->count() - 1);
        });
        QObject::connect(reportInput, &QLineEdit::textChanged, window, [this] {
            if (local()) {
                reading->setText("—");
                status->setText(ui::text("本机模拟，未联网"));
            }
        });
        QObject::connect(preview, &QPushButton::clicked, window, [this] { previewInput(); });
        QObject::connect(reportInput, &QLineEdit::returnPressed, window, [this] { previewInput(); });
        auto *body = new QHBoxLayout;
        root->addLayout(body, 1);
        auto *left = new QVBoxLayout;
        auto *right = new QVBoxLayout;
        body->addLayout(left, 6);
        body->addLayout(right, 5);
        auto *templateBar = new QWidget;
        auto *templates = new QHBoxLayout(templateBar);
        templates->setContentsMargins(0, 0, 0, 0);
        left->addWidget(templateBar);
        templates->addWidget(new QLabel("命令模板（仅本机）"));
        templates->addStretch();
        auto *load = action("载入模板…", "rangingLoad");
        auto *save = action("保存模板…", "rangingSave");
        templates->addWidget(load);
        templates->addWidget(save);
        left->addWidget(table, 1);
        table->setObjectName("rangingOrders");
        table->setMinimumWidth(330);
        table->setHorizontalHeaderLabels({"名称", "命令", "模拟发送"});
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table->setColumnWidth(0, 110);
        table->setColumnWidth(2, 96);
        table->verticalHeader()->setDefaultSectionSize(32);
        QSettings settings;
        for (int row = 0; row < rows; ++row) {
            for (int col = 0; col < 2; ++col) {
                auto *item = new QTableWidgetItem(settings.value("ranging/" + key(row, col)).toString());
                table->setItem(row, col, item);
            }
            auto *send = action("模拟发送", "rangingSimulate");
            send->setObjectName("rangingSimulate" + QString::number(row + 1));
            table->setCellWidget(row, 2, send);
            QObject::connect(send, &QPushButton::clicked, window, [this, row] { simulate(row); });
        }
        QObject::connect(table, &QTableWidget::itemChanged, window, [this](QTableWidgetItem *item) {
            if (item->column() < 2) {
                const int limit = item->column() ? maxHex * 3 : 128;
                if (item->text().size() > limit) {
                    item->setText(item->text().left(limit));
                    return;
                }
                QSettings().setValue("ranging/" + key(item->row(), item->column()), item->text());
            }
        });
        auto *logTools = new QHBoxLayout;
        right->addLayout(logTools);
        filter->setObjectName("rangingFilter");
        filter->addItems({"全部日志", "接收数据", "模拟发送", "状态记录"});
        logTools->addWidget(filter);
        reading->setObjectName("rangingReading");
        reading->setTextFormat(Qt::PlainText);
        reading->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        reading->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        reading->setStyleSheet("background:#152630;color:#94efc4;font-weight:bold;padding:4px;");
        reading->setVisible(false);
        logTools->addWidget(reading, 1);
        log->setObjectName("rangingLog");
        log->setReadOnly(true);
        log->setAcceptRichText(false);
        log->document()->setMaximumBlockCount(maxLog);
        right->addWidget(log, 1);
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.setReadBufferSize(maxFile);
        timeout.setParent(window);
        freshness.setParent(window);
        timeout.setObjectName("rangingTimeout");
        freshness.setObjectName("rangingFreshness");
        fragmentTimeout.setParent(window);
        fragmentTimeout.setObjectName("rangingFragmentTimeout");
        fragmentTimeout.setSingleShot(true);
        QObject::connect(&fragmentTimeout, &QTimer::timeout, window, [this] {
            if (!listening || partial.isEmpty())
                return;
            partial.clear();
            setState("响应不完整，已丢弃超时片段");
        });
        timeout.setSingleShot(true);
        freshness.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, window, [this] { stop("只读连接超时"); });
        QObject::connect(&freshness, &QTimer::timeout, window, [this] {
            if (listening) {
                reading->setText("—");
                setState("已连接，等待新数据");
            }
        });
        QObject::connect(&socket, &QTcpSocket::connected, window, [this] {
            timeout.stop();
            freshness.start(10000);
            setState("已连接到服务器");
        });
        QObject::connect(&socket, &QTcpSocket::readyRead, window, [this] {
            while (listening && socket.bytesAvailable() > 0) {
                const auto bytes = socket.read(4096);
                if (bytes.isEmpty())
                    break;
                ingest(bytes);
            }
        });
        QObject::connect(&socket, &QTcpSocket::disconnected, window,
                         [this] { stop("已断开与服务器的连接"); });
        QObject::connect(
            &socket, &QTcpSocket::errorOccurred, window, [this](QAbstractSocket::SocketError error) {
                stop(error == QAbstractSocket::RemoteHostClosedError ? "已断开与服务器的连接"
                                                                     : "只读连接失败，请核对地址和端口。");
            });
        QObject::connect(receive, &QPushButton::clicked, window, [this] {
            if (listening)
                stop("已停止接收");
            else
                start();
        });
        QObject::connect(clear, &QPushButton::clicked, window, [this] {
            history.clear();
            showHistory();
        });
        QObject::connect(osd, &QCheckBox::toggled, reading, &QLabel::setVisible);
        QObject::connect(mode, &QComboBox::currentIndexChanged, window, [this] {
            stop("已停止接收");
            resetMode();
        });
        QObject::connect(filter, &QComboBox::currentIndexChanged, window, [this] { showHistory(); });
        QObject::connect(importData, &QPushButton::clicked, window, [this] { loadCapture(); });
        QObject::connect(load, &QPushButton::clicked, window, [this] { loadTemplate(); });
        QObject::connect(save, &QPushButton::clicked, window, [this] { saveTemplate(); });
#ifdef Q_OS_WIN
        if (!boundAddress.isEmpty()) {
            auto expand = [this, tools, templateBar, saveLog](bool show) {
                if (!show && local())
                    mode->setCurrentIndex(0);
                for (QWidget *part : QList<QWidget *>{tools, notice, templateBar, saveLog, filter})
                    part->setVisible(show);
                table->verticalHeader()->setVisible(show);
            };
            QObject::connect(extras, &QPushButton::toggled, window, expand);
            expand(false);
        }
#endif
        resetMode();
        showHistory();
    }

    bool local() const { return boundAddress.isEmpty() || mode->currentIndex() == 1; }
    void refresh() {
#ifdef Q_OS_WIN
        // Never hide Stop while the socket is opening or receiving.
        extras->setEnabled(!listening);
#endif
        address->setEnabled(!local() && !listening);
        port->setEnabled(!local() && !listening);
        receive->setEnabled(!local());
        receive->setText(ui::text(listening ? "停止接收" : "只读接收"));
        importData->setEnabled(local());
        table->setEditTriggers(local() ? QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed
                                       : QAbstractItemView::NoEditTriggers);
        for (int i = 0; i < rows; ++i)
            table->cellWidget(i, 2)->setEnabled(local() && !listening);
    }
    void resetMode() {
        partial.clear();
        samples->setVisible(local());
        if (local())
            osd->setChecked(true);
        reading->setText("—");
        status->setText(ui::text(local() ? "本机模拟，未联网" : "未连接"));
        notice->setText(
            ui::text(local() ? "选择示例或粘贴回报。模拟发送仅在本机记录字节。"
                             : "仅接收设备主动上报的数据，不发送测距命令。要试填命令，请切到本机模拟。"));
        refresh();
    }
    void append(const Record &record) {
        if (filter->currentIndex() != All && filter->currentIndex() != record.kind)
            return;
        QTextCursor cursor(log->document());
        cursor.movePosition(QTextCursor::End);
        cursor.insertBlock();
        QTextCharFormat format;
        if (record.kind == Local)
            format.setForeground(QColor("#ca8b26"));
        if (record.kind == Input)
            format.setForeground(QColor("#2199bb"));
        cursor.insertText(record.text, format);
        log->verticalScrollBar()->setValue(log->verticalScrollBar()->maximum());
    }
    void showHistory() {
        log->clear();
        log->setPlainText(ui::text("数据日志"));
        for (const auto &record : std::as_const(history))
            append(record);
    }
    void record(Kind kind, const QString &text, bool network = false) {
        const QString source = ui::text(local() && !network ? "本机模拟" : "设备只读");
        history.append({kind, QTime::currentTime().toString("HH:mm:ss.zzz") + "  " + source + "  " + text});
        if (history.size() >= maxLog) {
            const auto evicted = history.takeFirst();
            if (filter->currentIndex() == All || filter->currentIndex() == evicted.kind) {
                QTextCursor cursor(log->document()->findBlockByNumber(1));
                cursor.select(QTextCursor::BlockUnderCursor);
                cursor.removeSelectedText();
            }
        }
        append(history.constLast());
    }
    void setState(const QString &s) {
        status->setText(ui::text(s));
        record(State, status->text());
    }
    void stop(const QString &message) {
        if (!listening)
            return;
        listening = false;
        timeout.stop();
        freshness.stop();
        fragmentTimeout.stop();
        socket.abort();
        partial.clear();
        reading->setText("—");
        refresh();
        status->setText(ui::text(message));
        record(State, status->text(), true);
    }
    void start() {
        if (local() || listening)
            return;
        if (isolation::simulated())
            return setState(isolation::notice());
        const auto ip = address->text().trimmed();
        if (boundAddress.isEmpty() || ip != boundAddress)
            return setState("请先在网络设置中核对测距设备的 IPv4 地址。");
        listening = true;
        refresh();
        setState("正在连接服务器");
        timeout.start(8000);
        socket.connectToHost(QHostAddress(boundAddress), quint16(port->value()), QIODevice::ReadOnly);
    }
    void simulate(int row) {
        // The editor is never coupled to the network socket. Its only sink is an in-memory buffer.
        if (!local() || listening)
            return;
        table->selectRow(row);
        const auto hex = compactHex(table->item(row, 1)->text());
        if (hex.isEmpty())
            return setState("请输入 1 至 512 字节的十六进制命令，每字节两位。");
        QBuffer sink;
        sink.open(QIODevice::WriteOnly);
        sink.write(QByteArray::fromHex(hex.toLatin1()));
        const auto label = table->item(row, 0)->text().simplified();
        record(Local, ui::text("模拟发送") + " #" + QString::number(row + 1) + " " + label + "  " +
                          asHex(sink.data()));
        status->setText(ui::text("已模拟发送，未联网"));
    }
    void ingest(const QByteArray &data) {
        if (data.isEmpty())
            return;
        for (qsizetype pos = 0; pos < data.size(); pos += 256)
            record(Input, "RX  " + asHex(data.mid(pos, 256)));
        partial += data;
        static const QByteArray prefix = QByteArray::fromHex("55aa");
        qsizetype pos = 0;
        QString result;
        QStringList readings;
        auto flushReadings = [&] {
            if (!readings.isEmpty())
                record(Input, ui::text("解析结果") + "  " + readings.join("  ·  "));
            readings.clear();
        };
        while (pos < partial.size()) {
            const auto offset = partial.indexOf(prefix, pos);
            if (offset < 0) {
                pos = partial.size() - (partial.endsWith(char(0x55)) ? 1 : 0);
                break;
            }
            if (partial.size() - offset < 8) {
                pos = offset;
                break;
            }
            const auto *frame = reinterpret_cast<const uchar *>(partial.constData() + offset);
            quint8 sum = 0;
            for (int i = 0; i < 7; ++i)
                sum += frame[i];
            pos = offset + 8;
            if (frame[7] != sum) {
                result = "CR";
                pos = offset + 1;
            } else if ((frame[2] != 0x88 && frame[2] != 0x89) || frame[3] > 1) {
                result = ui::text("未知响应");
            } else if (!frame[3]) {
                result = "Err";
            } else {
                result = QString::number(qFromBigEndian<quint16>(frame + 5) / 10.0, 'f', 1) + " m";
            }
            readings << result;
            if (readings.size() >= 16)
                flushReadings();
        }
        partial.remove(0, pos);
        if (listening) {
            if (partial.isEmpty())
                fragmentTimeout.stop();
            else if (pos || !fragmentTimeout.isActive())
                fragmentTimeout.start(10000);
        }
        flushReadings();
        if (result.isEmpty())
            return;
        reading->setText(result);
        if (listening) {
            freshness.start(10000);
            status->setText(ui::text("已连接到服务器"));
        }
    }
    void parseJson(const QByteArray &bytes) {
        const auto obj = QJsonDocument::fromJson(bytes).object();
        if (obj.value("ControlType").toString() != "ZoomInfo")
            return setState("需要一条完整的 ZoomInfo JSON 回报");
        const auto range = RangeReport::laserRange(obj);
        if (range.isEmpty())
            return setState("LaserRange 缺失或无效");
        // Avoid logging other device fields from a pasted or imported report.
        reading->setText("LaserRange " + range);
        record(Input, "ZoomInfo  " + reading->text());
        setState("设备回报值，单位未标明");
    }
    void parseBinary(const QByteArray &bytes, bool fromFile) {
        ingest(bytes);
        const bool incomplete = !partial.isEmpty();
        partial.clear();
        if (reading->text() == "—")
            return setState(fromFile ? "文件中没有完整测距响应" : "没有完整测距响应");
        if (incomplete)
            return setState("已解析完整响应，末尾片段已丢弃");
        setState(fromFile ? "已读取本机文件，未联网" : "已解析本机输入，未联网");
    }
    void previewInput() {
        if (!local() || listening)
            return;
        reading->setText("—");
        partial.clear();
        const auto raw = reportInput->text().trimmed();
        if (raw.startsWith('{'))
            return parseJson(raw.toUtf8());
        const auto hex = compactHex(raw);
        if (hex.isEmpty())
            return setState("请输入 1 至 512 字节的十六进制响应或 ZoomInfo JSON");
        parseBinary(QByteArray::fromHex(hex.toLatin1()), false);
    }
    void exportLog() {
        const auto bytes = (log->toPlainText() + "\n").toUtf8();
        auto path =
            QFileDialog::getSaveFileName(window, ui::text("导出当前筛选日志"), "ranging.txt", "*.txt");
        if (path.isEmpty())
            return;
        if (QFileInfo(path).suffix().isEmpty()) {
            path += ".txt";
            if (QFileInfo::exists(path))
                return record(State, ui::text("导出日志失败"));
        }
        QSaveFile output(path);
        if (QFileInfo(path).isSymLink() || !output.open(QIODevice::WriteOnly) ||
            output.write(bytes) != bytes.size() || !output.commit())
            return record(State, ui::text("导出日志失败"));
        record(State, ui::text("已导出当前筛选日志"));
    }
    // Inspector 2.0.3.6 logs contain both send# and recv# lines. Import only
    // received ZoomInfo samples. Never log or replay other fields/commands.
    void parseInspector(const QByteArray &bytes) {
        int valid = 0, invalid = 0;
        const auto bad = [this, &invalid] {
            ++invalid;
            reading->setText("—");
        };
        for (const auto &line : bytes.split('\n')) {
            const auto raw = line.trimmed();
            if (!raw.startsWith("recv# "))
                continue;
            const auto stamp = QString::fromLatin1(raw.mid(6, 12));
            if (!QTime::fromString(stamp, "HH:mm:ss.zzz").isValid() || raw.mid(18, 6) != "------") {
                bad();
                continue;
            }
            const auto hex = raw.mid(24);
            const auto frame = QByteArray::fromHex(hex);
            if (frame.size() < 7 || frame.toHex(' ') != hex.toLower() ||
                !frame.startsWith("\xec\x91") ||
                qFromBigEndian<quint32>(frame.constData() + 3) != quint32(frame.size() - 7)) {
                bad();
                continue;
            }
            if (frame[2] != 1 && frame[2] != 5)
                continue;
            const auto obj = QJsonDocument::fromJson(frame.mid(7)).object();
            if (!obj["ControlType"].isString()) {
                bad();
                continue;
            }
            if (obj["ControlType"] != "ZoomInfo")
                continue;
            const auto distance = RangeReport::laserRange(obj);
            if (distance.isEmpty())
                bad();
            else {
                ++valid;
                reading->setText("LaserRange " + distance);
            }
            record(Input, "recv# " + stamp + "  ZoomInfo  " + reading->text());
        }
        setState((ui::english() ? QString("TJSON · %1 readings, %2 invalid · unit unspecified")
                                : QString("TJSON · 有效 %1 条，无效 %2 条 · 单位未标明"))
                     .arg(valid).arg(invalid));
    }
    void loadCapture() {
        if (!local())
            return;
        const auto path =
            QFileDialog::getOpenFileName(window, ui::text("导入接收数据"), {}, "*.bin *.dat *.json *.txt");
        if (path.isEmpty() || !local())
            return;
        reading->setText("—");
        partial.clear();
        example->setCurrentIndex(example->count() - 1);
        reportInput->clear();
        QFile input(path);
        if (!QFileInfo(path).isFile() || !input.open(QIODevice::ReadOnly) || input.size() < 1 ||
            input.size() > maxFile)
            return setState("请选择 1 至 65536 字节的二进制或 JSON 文件。");
        const auto bytes = input.read(maxFile + 1);
        if (bytes.size() != input.size() || bytes.size() > maxFile)
            return setState("读取文件失败");
        if (QFileInfo(path).suffix().compare("txt", Qt::CaseInsensitive) == 0)
            return parseInspector(bytes.startsWith("\xef\xbb\xbf") ? bytes.mid(3) : bytes);
        if (QFileInfo(path).suffix().compare("json", Qt::CaseInsensitive) == 0)
            return parseJson(bytes);
        parseBinary(bytes, true);
    }
    void loadTemplate() {
        const auto path = QFileDialog::getOpenFileName(window, ui::text("载入模板"), {}, "*.ini");
        if (path.isEmpty())
            return;
        const QFileInfo file(path);
        if (!file.isFile() || !file.isReadable() || file.size() > maxFile)
            return record(State, ui::text("读取模板失败"));
        QSettings ini(path, QSettings::IniFormat);
        ini.beginGroup("LaserRanging");
        QStringList fields;
        bool found = false;
        for (int i = 0; i < rows; ++i) {
            auto name = ini.value(key(i, 0)).toString();
            auto raw = ini.value(key(i, 1)).toString().trimmed();
            if (name.size() > 128 || raw.size() > maxHex * 3 || (!raw.isEmpty() && compactHex(raw).isEmpty()))
                return record(State, ui::text("模板格式有误，原内容未修改。"));
            fields << name << raw;
            found |= ini.contains(key(i, 0)) || ini.contains(key(i, 1));
        }
        if (!found || ini.status() != QSettings::NoError)
            return record(State, ui::text("模板格式有误，原内容未修改。"));
        for (int i = 0; i < fields.size(); ++i)
            table->item(i / 2, i % 2)->setText(fields[i]);
        record(State, ui::text("已载入本机模板"));
    }
    void saveTemplate() {
        auto path = QFileDialog::getSaveFileName(window, ui::text("保存模板"), {}, "*.ini");
        if (path.isEmpty())
            return;
        if (QFileInfo(path).suffix().isEmpty()) {
            path += ".ini";
            if (QFileInfo::exists(path))
                return record(State, ui::text("保存模板失败"));
        }
        QTemporaryDir tmp;
        if (!tmp.isValid())
            return record(State, ui::text("保存模板失败"));
        QSettings ini(tmp.filePath("orders.ini"), QSettings::IniFormat);
        ini.beginGroup("LaserRanging");
        for (int i = 0; i < rows; ++i) {
            const auto value = table->item(i, 1)->text().trimmed();
            if (!value.isEmpty() && compactHex(value).isEmpty())
                return record(State, ui::text("模板格式有误，原内容未修改。"));
            ini.setValue(key(i, 0), table->item(i, 0)->text());
            ini.setValue(key(i, 1), value);
        }
        ini.sync();
        QFile input(ini.fileName());
        QSaveFile output(path);
        if (ini.status() != QSettings::NoError || !input.open(QIODevice::ReadOnly) ||
            QFileInfo(path).isSymLink() || !output.open(QIODevice::WriteOnly) ||
            output.write(input.readAll()) != input.size() || !output.commit())
            return record(State, ui::text("保存模板失败"));
        record(State, ui::text("已保存本机模板"));
    }
};

RangingDialog::RangingDialog(const QString &cameraIp, const QString &rangingIp, QWidget *parent)
    : QDialog(parent), d(std::make_unique<Impl>(this, cameraIp, rangingIp)) {
}
RangingDialog::~RangingDialog() {
    d->stop("已停止接收");
}
void RangingDialog::hideEvent(QHideEvent *event) {
    d->stop("已停止接收");
    QDialog::hideEvent(event);
}
