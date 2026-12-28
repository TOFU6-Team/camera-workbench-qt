#include "Nvr.h"
#include "Language.h"
#include "device/DeviceWire.h"
#include "video/VideoChannel.h"
#include <QtWidgets>
#include <algorithm>
#include <array>

// The original DVR widget builds a live or timed URL. It never enumerates files on the recorder.
QString NvrRequest::address() const {
    if (ip.isEmpty() || CameraWire::canonical(ip) != ip || port < 1 || port > 65535 || channel < 1 ||
        channel > 64 || vendor < 0 || vendor > 5 || stream < 0 || stream > 1 ||
        (replay && (!from.isValid() || !to.isValid() || from.toSecsSinceEpoch() >= to.toSecsSinceEpoch())))
        return {};
    const auto base = QString("rtsp://%1:%2").arg(ip).arg(port);
    if (vendor == 0) {
        const int id = channel * 100 + 1 + stream;
        // frmVideoPlayNvr strips '-' and ':' from the local wall clock, and appends a lower-case z.
        const auto stamp = [](const QDateTime &t) { return t.toString("yyyyMMdd'T'hhmmss'z'"); };
        return base + (replay ? QString("/Streaming/tracks/%1?starttime=%2&endtime=%3")
                                    .arg(id)
                                    .arg(stamp(from), stamp(to))
                              : QString("/Streaming/Channels/%1").arg(id));
    }
    if (vendor == 1) {
        const auto query = QString("channel=%1&subtype=%2").arg(channel).arg(stream);
        const auto stamp = [](const QDateTime &t) { return t.toString("yyyy_MM_dd_hh_mm_ss"); };
        return base +
               (replay
                    ? QString("/cam/playback?%1&starttime=%2&endtime=%3").arg(query, stamp(from), stamp(to))
                    : "/cam/realmonitor?" + query + "&unicast=true&proto=Onvif");
    }
    return base + (replay ? QString("/file?channel=%1&start=%2&stop=%3")
                                .arg(channel)
                                .arg(from.toSecsSinceEpoch())
                                .arg(to.toSecsSinceEpoch())
                          : QString("/live?channel=%1&stream=%2").arg(channel).arg(stream));
}

namespace {
struct VendorName {
    const char *zh, *en;
};
constexpr std::array<VendorName, 6> vendorNames{{
    {"海康", "Hikvision"}, {"大华", "Dahua"}, {"宇视", "Uniview"},
    {"深广", "Shenguang"}, {"泰杰", "Taijie"}, {"其他", "Other"},
}};
int profileVendor(const Profile &p) {
    // The original NVR CSV and SQL importers store Device Type in model, not vendor.
    const auto vendor = p.vendor.trimmed();
    const auto model = p.model.trimmed();
    for (int i = 0; i < int(vendorNames.size()); ++i) {
        const auto &name = vendorNames[i];
        if (vendor.isEmpty()) {
            if (model == name.zh || model.compare(name.en, Qt::CaseInsensitive) == 0)
                return i;
        } else if (vendor.contains(name.zh) || vendor.contains(name.en, Qt::CaseInsensitive))
            return i;
    }
    return int(vendorNames.size()) - 1; // Other uses the generic template.
}
class Pane : public QLabel {
  public:
    std::function<void()> activate, expand;
    QImage image;
    QString caption;
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton)
            activate();
        QLabel::mousePressEvent(e);
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton) {
            expand();
            e->accept();
            return;
        }
        QLabel::mouseDoubleClickEvent(e);
    }
    void paintEvent(QPaintEvent *e) override {
        QLabel::paintEvent(e);
        QPainter painter(this);
        if (!image.isNull()) {
            auto size = image.size().scaled(contentsRect().size(), Qt::KeepAspectRatio);
            QRect area(QPoint(), size);
            area.moveCenter(contentsRect().center());
            painter.drawImage(area, image);
        }
        const auto label = rect().adjusted(8, 7, -8, -7);
        painter.fillRect(QRect(label.topLeft(),
                               QSize(qMin(label.width(), fontMetrics().horizontalAdvance(caption) + 14), 25)),
                         QColor(0, 0, 0, 165));
        painter.setPen(QColor("#eef3fa"));
        painter.drawText(label.adjusted(6, 3, 0, 0), Qt::AlignTop | Qt::AlignLeft,
                         fontMetrics().elidedText(caption, Qt::ElideRight, label.width() - 10));
    }
};
struct Session {
    Pane *view = nullptr;
    media::Channel channel;
    NvrRequest request;
    bool paused = false, custom = false, save = false, pending = false, warning = false;
    QString state, user, password, savedFile;
    bool atEnd(qint64 elapsedMs) const {
        // Match the whole-second precision used to generate and validate the next RTSP URL.
        return request.replay &&
               request.from.toSecsSinceEpoch() + elapsedMs / 1000 >= request.to.toSecsSinceEpoch();
    }
    void clearCredentials() {
        user.clear();
        password.clear();
    }
};
QString outputDir() {
    auto path = QSettings().value("media/video").toString().trimmed();
    if (path.isEmpty())
        path = QSettings().value("video/folder").toString().trimmed();
    if (path.isEmpty()) {
        const auto movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        path = QDir(movies.isEmpty() ? QDir::homePath() : movies).filePath("TOFU6");
    }
    return path;
}
} // namespace

struct Nvr::Ui {
    Nvr *owner;
    std::array<Session, 4> panes;
    int focus = 0;
    bool enlarged = false;
    QComboBox *vendor, *kind, *ip, *stream;
    QLineEdit *user, *pwd, *url;
    QSpinBox *port, *channel;
    QDateTimeEdit *from, *to;
    QCheckBox *save;
    QPushButton *play, *pause, *resume, *stop;
    QLabel *status, *title;
    QString generated;
    QTimer pulse;
    Ui(Nvr *dialog, const QList<Profile> &profiles) : owner(dialog) {
        dialog->setObjectName("nvrReview");
        dialog->setWindowTitle("录像机回放");
        dialog->resize(1080, 635);
        auto *outer = new QVBoxLayout(dialog);
        auto *center = new QHBoxLayout;
        outer->addLayout(center, 1);
        auto *viewer = new QGridLayout;
        viewer->setSpacing(3);
        center->addLayout(viewer, 1);
        for (int i = 0; i < 4; ++i) {
            auto &s = panes[i];
            s.view = new Pane;
            s.view->setObjectName(QString("nvrPane%1").arg(i + 1));
            s.view->setMinimumSize(130, 95);
            s.view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
            s.view->setCursor(Qt::PointingHandCursor);
            s.view->setFocusPolicy(Qt::ClickFocus);
            s.view->setToolTip("双击放大当前画面，再次双击恢复四画面。");
            s.view->activate = [this, i] { select(i); };
            s.view->expand = [this, i] {
                select(i);
                enlarged = !enlarged;
                for (int j = 0; j < 4; ++j)
                    panes[j].view->setVisible(!enlarged || i == j);
            };
            viewer->addWidget(s.view, i / 2, i % 2);
            QObject::connect(&s.channel, &media::Channel::frame, owner, [this, &s](const QImage &frame) {
                if (s.paused)
                    return;
                s.view->image = frame;
                if (s.pending) {
                    s.pending = false;
                    s.state = s.request.replay ? "回放中" : "实时";
                    if (s.save && !s.channel.record(outputDir()))
                        s.state += " · 未能保存录像";
                    sync();
                    if (&s == &panes[focus])
                        showState();
                }
                s.view->update();
            });
            QObject::connect(&s.channel, &media::Channel::status, owner,
                             [this, &s](const QString &why, bool warning) {
                                 if (warning) {
                                     s.warning = true;
                                     s.state = why;
                                     sync();
                                     if (&s == &panes[focus])
                                         showState();
                                 }
                             });
            QObject::connect(&s.channel, &media::Channel::ended, owner, [this, &s](bool) {
                // Only timed playback intentionally closes its connection on pause.
                if (s.paused && s.request.replay && !s.custom)
                    return;
                s.paused = s.pending = false;
                s.clearCredentials();
                if (s.state.startsWith("回放中") || s.state.startsWith("实时") || s.state == "正在连接")
                    s.state = "已停止";
                sync();
                if (&s == &panes[focus])
                    showState();
            });
            QObject::connect(&s.channel, &media::Channel::saved, owner, [this, &s](const QString &file) {
                // The recorder can finish after a pane switch or a playback error.
                s.savedFile = file;
                sync();
                if (&s != &panes[focus])
                    return;
                if (s.warning)
                    showState();
                else {
                    status->setToolTip(file);
                    status->setText("已保存   " + QDir::toNativeSeparators(file));
                }
            });
        }
        auto *right = new QWidget;
        right->setMinimumWidth(280);
        auto *scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setMinimumWidth(310);
        scroll->setMaximumWidth(365);
        scroll->setWidgetResizable(true);
        scroll->setWidget(right);
        center->addWidget(scroll);
        auto *options = new QVBoxLayout(right);
        options->setContentsMargins(4, 0, 0, 0);
        title = new QLabel;
        title->setStyleSheet("font-size:16px;font-weight:600;padding:4px;");
        options->addWidget(title);
        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        options->addLayout(form);
        auto control = [&](auto *w, QString key, QString text) {
            w->setObjectName("nvr" + key);
            form->addRow(text, w);
            return w;
        };
        QSettings settings;
        vendor = control(new QComboBox, "Vendor", "设备厂家");
        for (const auto &name : vendorNames)
            vendor->addItem(name.zh, QString::fromUtf8(name.zh));
        vendor->setCurrentIndex(qBound(0, settings.value("nvr/vendor", 0).toInt(), 5));
        kind = control(new QComboBox, "Type", "视频类型");
        kind->addItems({"实时视频", "回放视频"});
        kind->setCurrentIndex(settings.value("nvr/replay", false).toBool() ? 1 : 0);
        ip = control(new QComboBox, "Host", "设备地址");
        ip->setEditable(true);
        ip->setInsertPolicy(QComboBox::NoInsert);
        for (const auto &p : profiles)
            if (p.kind == "NVR" && p.enabled) {
                ip->addItem(p.ip, profileVendor(p));
                ip->setItemData(ip->count() - 1, p.name, Qt::ToolTipRole);
            }
        const auto last = settings.value("nvr/ip", ip->currentText()).toString();
        const bool disabled = std::any_of(profiles.cbegin(), profiles.cend(), [&](const Profile &p) {
            return p.kind == "NVR" && !p.enabled && p.ip == last;
        });
        const bool restoreHost = !disabled && !last.isEmpty() && CameraWire::canonical(last) == last;
        if (restoreHost) {
            const int index = ip->findText(last);
            ip->setCurrentIndex(index);
            if (index < 0)
                ip->setEditText(last);
        }
        ip->lineEdit()->setPlaceholderText("录像机 IPv4");
        port = control(new QSpinBox, "Port", "RTSP 端口");
        port->setRange(1, 65535);
        port->setValue(restoreHost ? settings.value("nvr/port", 554).toInt() : 554);
        user = control(new QLineEdit, "User", "用户名");
        pwd = control(new QLineEdit, "Password", "密码");
        pwd->setEchoMode(QLineEdit::Password);
        user->setMaxLength(128);
        pwd->setMaxLength(256);
        channel = control(new QSpinBox, "Channel", "设备通道");
        channel->setRange(1, 64);
        stream = control(new QComboBox, "Stream", "码流类型");
        stream->addItems({"主码流", "子码流"});
        stream->setCurrentIndex(1);
        from = control(new QDateTimeEdit, "Start", "开始时间");
        to = control(new QDateTimeEdit, "End", "结束时间");
        for (auto *t : {from, to}) {
            t->setLocale(QLocale(::ui::english() ? QLocale::English : QLocale::Chinese));
            t->setDisplayFormat("yyyy-MM-dd HH:mm:ss");
            t->setCalendarPopup(true);
            t->setDateTime(QDate::currentDate().addDays(t == from ? -1 : 0).startOfDay());
            QObject::connect(t, &QDateTimeEdit::dateTimeChanged, owner, [this] { updateUrl(); });
        }
        save = control(new QCheckBox("保存视频"), "Save", "");
        save->setChecked(settings.value("nvr/save", false).toBool());
        save->setToolTip("开始播放时另开一路录像，写入正常视频目录。回放暂停时结束当前片段。");
        auto *line = new QHBoxLayout;
        auto action = [&](QString key, QString text, auto slot) {
            auto *w = new QPushButton(text);
            w->setAutoDefault(false);
            w->setObjectName("nvr" + key);
            QObject::connect(w, &QPushButton::clicked, owner, [this, slot] {
                slot();
                panes[focus].view->setFocus(Qt::OtherFocusReason);
            });
            line->addWidget(w);
            return w;
        };
        play = action("Play", "播放", [this] { launch(false); });
        pause = action("Pause", "暂停", [this] { hold(); });
        resume = action("Continue", "继续", [this] { launch(true); });
        stop = action("Stop", "停止", [this] { finish(focus); });
        stop->setToolTip("关闭选中画面，保留录像机上的文件");
        options->addLayout(line);
        options->addStretch();
        auto *address = new QHBoxLayout;
        address->addWidget(new QLabel("视频地址"));
        url = new QLineEdit;
        url->setObjectName("nvrUrl");
        url->setPlaceholderText("填写设备地址，按厂家生成 RTSP 地址。可修改当前设备的路径。");
        address->addWidget(url, 1);
        auto *reset = new QPushButton("重建地址");
        reset->setAutoDefault(false);
        reset->setObjectName("nvrReset");
        address->addWidget(reset);
        outer->addLayout(address);
        status = new QLabel;
        status->setObjectName("nvrStatus");
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        // An asynchronous save replaces the pause message with a wrapping path.
        // Reserve two lines so a status update cannot resize and rescale frozen frames.
        status->setFixedHeight(qMax(44, 2 * status->fontMetrics().lineSpacing() + 4));
        outer->addWidget(status);
        QObject::connect(reset, &QPushButton::clicked, owner, [this] { updateUrl(); });
        auto applyVendor = [this] {
            int idx = ip->currentIndex();
            if (idx < 0 || ip->itemText(idx) != ip->currentText())
                idx = ip->findText(ip->currentText());
            if (idx >= 0)
                vendor->setCurrentIndex(ip->itemData(idx).toInt());
        };
        if (!restoreHost || !settings.contains("nvr/vendor") || !settings.contains("nvr/ip"))
            applyVendor();
        // activated also fires on reselecting the same address. Keep its manual override.
        QObject::connect(ip, &QComboBox::currentIndexChanged, owner, applyVendor);
        auto endpointChanged = [this] {
            user->clear();
            pwd->clear();
            updateUrl();
        };
        QObject::connect(ip, &QComboBox::currentTextChanged, owner, endpointChanged);
        QObject::connect(port, &QSpinBox::valueChanged, owner, endpointChanged);
        QObject::connect(ip, &QComboBox::currentTextChanged, owner, applyVendor);
        auto remember = [this] {
            const auto host = ip->currentText().trimmed();
            if (host.isEmpty() || CameraWire::canonical(host) != host)
                return;
            QSettings settings;
            settings.setValue("nvr/ip", host);
            settings.setValue("nvr/port", port->value());
            settings.setValue("nvr/vendor", vendor->currentIndex());
        };
        QObject::connect(ip, &QComboBox::activated, owner, remember);
        QObject::connect(ip->lineEdit(), &QLineEdit::editingFinished, owner, remember);
        QObject::connect(port, &QSpinBox::valueChanged, owner, remember);
        QObject::connect(vendor, &QComboBox::currentIndexChanged, owner, [this, remember](int i) {
            if (ip->currentText().trimmed().isEmpty())
                QSettings().setValue("nvr/vendor", i);
            else
                remember();
        });
        QObject::connect(kind, &QComboBox::currentIndexChanged, owner,
                         [](int i) { QSettings().setValue("nvr/replay", i == 1); });
        QObject::connect(save, &QCheckBox::toggled, owner,
                         [](bool on) { QSettings().setValue("nvr/save", on); });
        for (auto *c : {vendor, stream, kind})
            QObject::connect(c, &QComboBox::currentIndexChanged, owner, [this] { updateUrl(); });
        QObject::connect(channel, &QSpinBox::valueChanged, owner, [this] { updateUrl(); });
        QObject::connect(&pulse, &QTimer::timeout, owner, [this] {
            for (int i = 0; i < 4; i++) {
                auto &s = panes[i];
                if (!s.paused && s.channel.ready() && s.atEnd(s.channel.playbackMs()))
                    finish(i);
            }
            sync();
        });
        pulse.start(250);
        updateUrl();
        select(0);
    }
    ~Ui() {
        pulse.stop();
        for (auto &s : panes) {
            QObject::disconnect(&s.channel, nullptr, owner, nullptr);
            s.channel.stop();
        }
        for (auto &s : panes)
            s.channel.waitForStop(1400);
    }
    NvrRequest request() const {
        NvrRequest r;
        r.ip = ip->currentText().trimmed();
        r.port = port->value();
        r.vendor = vendor->currentIndex();
        r.channel = channel->value();
        r.stream = stream->currentIndex();
        r.replay = kind->currentIndex() == 1;
        r.from = from->dateTime();
        r.to = to->dateTime();
        return r;
    }
    void updateUrl() {
        const auto r = request();
        from->setEnabled(r.replay);
        to->setEnabled(r.replay);
        const bool genericReplay = r.replay && r.vendor >= 2;
        stream->setEnabled(!genericReplay);
        stream->setToolTip(genericReplay ? ::ui::text("通用回放模板不区分主子码流。") : QString());
        generated = r.address();
        url->setText(generated);
        url->setCursorPosition(0);
    }
    void select(int index) {
        focus = index;
        panes[index].view->setFocus(Qt::OtherFocusReason);
        for (int i = 0; i < 4; i++)
            panes[i].view->setStyleSheet(
                QString("background:#10151b;border:2px solid %1;").arg(i == index ? "#36adf4" : "#363c45"));
        title->setText(::ui::text("当前选中　画面 %1").arg(index + 1));
        sync();
        showState();
    }
    void showState() {
        const auto &s = panes[focus];
        status->setToolTip(s.savedFile);
        if (s.state.isEmpty() && !s.savedFile.isEmpty()) {
            status->setText("已保存   " + QDir::toNativeSeparators(s.savedFile));
            return;
        }
        status->setText(s.state.isEmpty() ? ::ui::text("选择画面后播放。账号仅用于本次连接，地址不含密码。")
                                          : s.view->caption);
    }
    void sync() {
        for (int i = 0; i < 4; ++i) {
            auto &s = panes[i];
            QString text = ::ui::text("画面 %1").arg(i + 1);
            if (!s.state.isEmpty())
                text += QString("   CH%1 · %2")
                            .arg(s.request.channel)
                            .arg(::ui::text(s.paused ? "已暂停" : s.state));
            if (s.channel.recording())
                text += ::ui::text(" · 录像");
            if (text != s.view->caption) {
                s.view->caption = text;
                s.view->update();
                s.view->setAccessibleName(text);
            }
        }
        auto &s = panes[focus];
        pause->setEnabled(!s.paused && s.channel.ready());
        resume->setEnabled(s.paused);
        stop->setEnabled(s.paused || s.channel.active() || s.channel.recording() || !s.view->image.isNull());
    }
    void finish(int i) {
        auto &s = panes[i];
        s.paused = s.pending = s.warning = false;
        s.clearCredentials();
        s.channel.stop();
        s.view->image = {};
        s.state.clear();
        s.view->update();
        sync();
        if (i == focus)
            showState();
    }
    void hold() {
        auto &s = panes[focus];
        if (!s.channel.ready())
            return;
        // A pause click can arrive at the endpoint before the next 250 ms timer tick.
        const auto elapsed = s.channel.playbackMs();
        if (s.atEnd(elapsed))
            return finish(focus);
        s.paused = true;
        if (s.request.replay && !s.custom) {
            s.request.from = s.request.from.addSecs(elapsed / 1000);
            s.channel.stop();
            status->setText("已暂停回放。继续时从已播放到的时间点重新取流。");
        } else
            status->setText("已暂停画面。实时或自定义地址的连接保持，继续时显示最新画面。");
        sync();
    }
    void launch(bool again) {
        auto &s = panes[focus];
        if (again && (!s.request.replay || s.custom)) {
            s.paused = false;
            if (!s.channel.ready()) {
                finish(focus);
                status->setText("连接已断开，请重新播放。");
            } else
                status->setText("已继续播放");
            sync();
            return;
        }
        const auto r = again ? s.request : request();
        const auto target = again ? r.address() : url->text().trimmed();
        const auto name = again ? s.user : user->text().trimmed(),
                   password = again ? s.password : pwd->text();
        if (r.address().isEmpty()) {
            status->setText("请检查设备 IPv4 和回放起止时间，结束须晚于开始。");
            return;
        }
        media::Source input{media::Source::Tcp, target, r.channel};
        input.replay = r.replay;
        auto endpoint = QUrl(target, QUrl::StrictMode);
        if (!input.valid() || endpoint.host() != r.ip || endpoint.port(554) != r.port ||
            !endpoint.userInfo().isEmpty()) {
            status->setText("地址须属于当前设备和端口，请在用户名和密码栏单独填写账号。");
            return;
        }
        if (!name.isEmpty())
            input = input.withCredentials(name, password);
        if (!input.valid() || (name.isEmpty() && !password.isEmpty())) {
            status->setText("请检查用户名和密码。");
            return;
        }
        const auto program = media::tool("ffmpeg");
        if (program.isEmpty()) {
            status->setText("未找到 FFmpeg");
            return;
        }
        if (!again) {
            if (s.channel.recording() &&
                QMessageBox::question(owner, "切换画面", "当前画面正在保存录像，结束该片段并换源？",
                                      QMessageBox::Yes | QMessageBox::No,
                                      QMessageBox::No) != QMessageBox::Yes)
                return;
            finish(focus);
            s.request = r;
            s.save = save->isChecked();
            s.custom = target != generated;
            if (r.replay && !s.custom) {
                s.user = name;
                s.password = password;
            }
            QSettings settings;
            settings.setValue("nvr/ip", r.ip);
            settings.setValue("nvr/port", r.port);
            settings.setValue("nvr/vendor", r.vendor);
            settings.setValue("nvr/replay", r.replay);
            settings.setValue("nvr/save", s.save);
        }
        s.channel.waitForStop(1400);
        s.paused = s.warning = false;
        s.savedFile.clear();
        status->setToolTip({});
        s.state = "正在连接";
        s.pending = true;
        status->setText(s.save ? "已请求播放和保存，录像机需允许第二路连接。" : "已请求播放，正在等待画面。");
        if (!s.channel.start(input, program)) {
            s.pending = false;
            s.clearCredentials();
            if (s.state == "正在连接")
                s.state = "未能启动播放";
            status->setText(s.state);
        }
        sync();
    }
};

Nvr::Nvr(const QList<Profile> &profiles, QWidget *parent) : QDialog(parent), ui(new Ui(this, profiles)) {
}
Nvr::~Nvr() = default;
