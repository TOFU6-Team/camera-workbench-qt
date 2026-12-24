#include "VideoPage.h"
#include "MediaReview.h"
#include "VideoChannel.h"

#include <QComboBox>
#include <QCheckBox>
#include <QSpinBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QUrl>

#include <functional>

using media::Channel;
using media::Source;

namespace {

class Tile final : public QWidget {
  public:
    explicit Tile(int number, QWidget *parent) : QWidget(parent), number(number) {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        setMinimumSize(75, 52);
        setCursor(Qt::PointingHandCursor);
        setAccessibleName(QString("通道 %1").arg(number));
        setToolTip("单击选择，双击放大或还原，右键打开操作菜单");
        connect(&channel, &Channel::frame, this, [this](const QImage &image) {
            picture = image;
            update();
        });
        connect(&channel, &Channel::status, this, [this](const QString &text, bool problem) {
            caption = text;
            warning = problem;
            if (!channel.ready())
                picture = {};
            update();
        });
        connect(&channel, &Channel::ended, this, [this] {
            picture = {};
            update();
        });
    }

    QImage previewFrame() const { return picture; }
    Channel channel;
    Source::Mode input = Source::Tcp;
    bool selected = false;
    std::function<void()> select, maximize;

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor("#101d28"));
        if (!picture.isNull()) {
            const QSize fit = picture.size().scaled(size(), Qt::KeepAspectRatio);
            QRect target(QPoint(), fit);
            target.moveCenter(rect().center());
            painter.drawImage(target, picture);
        } else if (height() >= 90) {
            painter.setPen(warning ? QColor("#ffba89") : QColor("#a1b5c4"));
            painter.drawText(rect().adjusted(8, 25, -8, -4), Qt::AlignCenter | Qt::TextWordWrap,
                             caption.isEmpty() ? (selected ? "已选择，等待视频源" : "暂无画面") : caption);
        }
        QString label = QString("CH %1").arg(number, 2, 10, QChar('0'));
        if (!picture.isNull() && width() > 230)
            label += "    " + caption;
        if (channel.recording())
            label +=
                (channel.automatic() ? "    告警  " : "    REC  ") + media::clockText(channel.recordingMs());
        const int widthHint = qMin(width() - 8, painter.fontMetrics().horizontalAdvance(label) + 16);
        const QRect badge(5, 5, widthHint, painter.fontMetrics().height() + 7);
        painter.fillRect(badge, QColor(5, 16, 26, 200));
        painter.setPen(channel.recording() ? QColor("#ff9585") : QColor("#eff6fc"));
        painter.drawText(badge, Qt::AlignCenter,
                         painter.fontMetrics().elidedText(label, Qt::ElideRight, widthHint - 6));
        painter.setPen(QPen(selected ? QColor("#13bba7") : QColor("#354857"), selected ? 3 : 1));
        painter.drawRect(rect().adjusted(1, 1, -1, -1));
    }
    void mousePressEvent(QMouseEvent *) override { select(); }
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton)
            maximize();
    }

  private:
    int number;
    bool warning = false;
    QString caption;
    QImage picture;
};

QString defaultFolder() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    return QDir(dir).filePath("CameraWorkbench");
}
} // namespace

struct VideoPage::Impl {
    explicit Impl(VideoPage *parent) : page(parent) {
        auto *box = new QVBoxLayout(page);
        box->setContentsMargins(0, 0, 0, 0);
        tabs = new QTabWidget;
        box->addWidget(tabs);
        auto *monitor = new QWidget;
        auto *area = new QVBoxLayout(monitor);
        auto *bar = new QHBoxLayout;
        auto *commands = new QHBoxLayout;
        area->addLayout(bar);
        area->addLayout(commands);
        auto *events = new QHBoxLayout;
        area->addLayout(events);
        alarmPhoto = new QCheckBox("告警抓图");
        alarmMovie = new QCheckBox("告警短录");
        seconds = new QSpinBox;
        seconds->setRange(5, 300);
        seconds->setValue(15);
        seconds->setSuffix(" 秒");
        seconds->setEnabled(false);
        alarmPhoto->setToolTip("同 IP 的实时通道每两秒最多抓图一次");
        alarmMovie->setToolTip("重复告警延长自动录像，不改变手动录像的停止时间");
        allPhotos = new QPushButton("全部抓图");
        events->addWidget(alarmPhoto);
        events->addWidget(alarmMovie);
        events->addWidget(seconds);
        events->addWidget(new QLabel("仅联动同 IP 的实时画面"));
        events->addStretch();
        events->addWidget(allPhotos);
        grid = new QGridLayout;
        grid->setSpacing(4);
        area->addLayout(grid, 1);
        note = new QLabel("选择画面后连接视频。双击可放大，右键查看更多操作。");
        note->setTextFormat(Qt::PlainText);
        note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        area->addWidget(note);
        tabs->addTab(monitor, "视频监看");
        review = new media::Review;
        tabs->addTab(review, "本地回放");
        folder = QSettings().value("video/folder", defaultFolder()).toString();
        review->setFolder(folder);
        QObject::connect(tabs, &QTabWidget::currentChanged, page, [this](int index) {
            if (index == 1)
                review->refresh();
            else
                review->stop();
        });

        split = new QComboBox;
        for (int count : {1, 4, 6, 8, 9, 13, 16})
            split->addItem(QString("%1 画面").arg(count), count);
        const int initial = split->findData(QSettings().value("video/layout", 4).toInt());
        split->setCurrentIndex(initial < 0 ? 1 : initial);
        selector = new QComboBox;
        for (int i = 1; i <= 16; ++i)
            selector->addItem(QString("CH %1").arg(i, 2, 10, QChar('0')));
        mode = new QComboBox;
        mode->setObjectName("videoMode");
        mode->addItems({"RTSP / TCP", "RTSP / UDP", "HTTP(S)", "合成源"});
        location = new QLineEdit;
        location->setObjectName("videoLocation");
        location->setPlaceholderText("输入完整视频地址，连接后清空");
        location->setEchoMode(QLineEdit::Password);
        location->setClearButtonEnabled(true);
        start = new QPushButton("预览");
        start->setObjectName("videoStart");
        authorized = new QPushButton("带账号预览");
        authorized->setObjectName("videoAuth");
        authorized->setToolTip("临时输入 RTSP 账号和密码，替换地址内原有的认证信息");
        stop = new QPushButton("停止");
        for (auto *combo : {split, selector, mode})
            bar->addWidget(combo);
        bar->addWidget(location, 1);
        bar->addWidget(start);
        bar->addWidget(authorized);
        bar->addWidget(stop);

        photo = new QPushButton("抓图");
        rec = new QPushButton("录像");
        auto *choose = new QPushButton("保存目录…");
        auto *browse = new QPushButton("打开目录");
        auto *pick = new QPushButton("选择 FFmpeg…");
        auto *stopButton = new QPushButton("全部停止");
        summary = new QLabel;
        for (auto *button : {photo, rec, choose, browse, pick, stopButton})
            commands->addWidget(button);
        commands->addStretch();
        commands->addWidget(summary);
        for (int i = 0; i < 16; ++i) {
            auto *tile = new Tile(i + 1, monitor);
            tiles.append(tile);
            tile->select = [this, i] { selector->setCurrentIndex(i); };
            tile->maximize = [this] {
                zoom = !zoom;
                if (!zoom && selected() >= count())
                    selector->setCurrentIndex(0);
                arrange();
            };
            tile->setContextMenuPolicy(Qt::CustomContextMenu);
            QObject::connect(tile, &QWidget::customContextMenuRequested, page, [this, tile](QPoint p) {
                tile->select();
                QMenu menu(tile);
                menu.addAction(zoom ? "恢复分屏" : "放大画面", page, tile->maximize);
                for (auto *b : {start, stop, photo, rec}) {
                    auto *action = menu.addAction(b->text(), b, &QPushButton::click);
                    action->setEnabled(b->isEnabled());
                }
                menu.exec(tile->mapToGlobal(p));
            });
            QObject::connect(&tile->channel, &Channel::status, page, [this, i](const QString &s, bool err) {
                const QString text = QString("通道 %1    %2").arg(i + 1).arg(s);
                if (err || i == selected())
                    note->setText(text);
                emit page->activity(text);
                update();
            });
            QObject::connect(&tile->channel, &Channel::saved, page, [this, i](const QString &file) {
                note->setText("已保存    " + QDir::toNativeSeparators(file));
                emit page->activity(
                    QString("通道 %1 已保存%2").arg(i + 1).arg(file.endsWith(".jpg") ? "截图" : "录像"));
                update();
            });
        }
        QObject::connect(split, &QComboBox::currentIndexChanged, page, [this] {
            zoom = false;
            QSettings().setValue("video/layout", count());
            if (selected() >= count())
                selector->setCurrentIndex(0);
            arrange();
        });
        QObject::connect(selector, &QComboBox::currentIndexChanged, page, [this] {
            location->clear();
            if (selected() >= count())
                zoom = true;
            mode->setCurrentIndex(int(tiles[selected()]->input));
            arrange();
        });
        QObject::connect(mode, &QComboBox::currentIndexChanged, page, [this](int idx) {
            tiles[selected()]->input = static_cast<Source::Mode>(idx);
            update();
        });
        QObject::connect(location, &QLineEdit::returnPressed, start, &QPushButton::click);
        QObject::connect(start, &QPushButton::clicked, page, [this] {
            const auto input = tiles[selected()]->input;
            const Source src{input, input == Source::Demo ? QString() : location->text().trimmed(),
                             selected() + 1};
            if (current().start(src, media::tool("ffmpeg", preferred)))
                location->clear();
            update();
        });
        QObject::connect(authorized, &QPushButton::clicked, page, [this] {
            const Source src{tiles[selected()]->input, location->text().trimmed(), selected() + 1};
            if (!src.valid() || (src.mode != Source::Tcp && src.mode != Source::Udp)) {
                note->setText("请先输入完整的 RTSP 地址，或从设备档案、ONVIF 选择码流");
                return;
            }
            QDialog prompt(page);
            prompt.setWindowTitle("本次 RTSP 预览");
            auto *form = new QFormLayout(&prompt);
            const auto url = QUrl(src.location);
            form->addRow("设备", new QLabel(url.host() + ":" + QString::number(url.port(554))));
            auto *user = new QLineEdit;
            auto *password = new QLineEdit;
            user->setObjectName("videoAuthUser");
            password->setObjectName("videoAuthPassword");
            password->setEchoMode(QLineEdit::Password);
            form->addRow("账号", user);
            form->addRow("密码", password);
            form->addRow(new QLabel("直接输入原始字符。本次账号将替换地址中的认证信息，不写入档案。"));
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
            auto *submit = buttons->button(QDialogButtonBox::Ok);
            submit->setText("开始预览");
            submit->setEnabled(false);
            QObject::connect(user, &QLineEdit::textChanged, submit, [submit](const QString &text) {
                submit->setEnabled(!text.isEmpty() && !text.contains(':'));
            });
            QObject::connect(buttons, &QDialogButtonBox::accepted, &prompt, &QDialog::accept);
            QObject::connect(buttons, &QDialogButtonBox::rejected, &prompt, &QDialog::reject);
            form->addRow(buttons);
            if (prompt.exec() != QDialog::Accepted)
                return;
            if (src.channel != selected() + 1 || src.location != location->text().trimmed() ||
                src.mode != tiles[selected()]->input) {
                note->setText("视频源已变化，请重新确认账号");
                return;
            }
            auto input = src.withCredentials(user->text(), password->text());
            password->clear();
            user->clear();
            if (current().start(input, media::tool("ffmpeg", preferred)))
                location->clear();
            update();
        });
        QObject::connect(stop, &QPushButton::clicked, page, [this] {
            current().stop();
            update();
        });
        QObject::connect(alarmMovie, &QCheckBox::toggled, page, [this](bool enabled) {
            seconds->setEnabled(enabled);
            if (!enabled)
                for (auto *tile : tiles)
                    tile->channel.cancelAlarm();
            update();
        });
        QObject::connect(allPhotos, &QPushButton::clicked, page, [this] {
            int total = 0, captured = 0;
            for (auto *tile : tiles) {
                if (!tile->channel.ready())
                    continue;
                ++total;
                if (!tile->channel.snapshot(folder).isEmpty())
                    ++captured;
            }
            note->setText(QString("全部抓图    已保存 %1 / %2 张").arg(captured).arg(total));
        });
        QObject::connect(photo, &QPushButton::clicked, page, [this] { current().snapshot(folder); });
        QObject::connect(rec, &QPushButton::clicked, page, [this] {
            if (current().recording()) {
                current().stopRecording();
            } else if (current().record(folder)) {
                note->setText("正在录制。实时源会使用第二条视频连接。");
                emit page->activity(QString("通道 %1 开始录像").arg(selected() + 1));
            }
            update();
        });
        QObject::connect(choose, &QPushButton::clicked, page, [this] {
            auto path = QFileDialog::getExistingDirectory(page, "选择抓图及录像目录", folder);
            if (path.isEmpty())
                return;
            folder = path;
            QSettings().setValue("video/folder", folder);
            review->setFolder(folder);
            note->setText("保存目录    " + QDir::toNativeSeparators(folder));
        });
        QObject::connect(browse, &QPushButton::clicked, page, [this] {
            if (QDir().mkpath(folder))
                QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
            else
                note->setText("无法打开保存目录");
        });
        QObject::connect(pick, &QPushButton::clicked, page, [this] {
            const QString file = QFileDialog::getOpenFileName(page, "选择可信的 FFmpeg 可执行文件");
            if (file.isEmpty())
                return;
            const QFileInfo info(file);
            if (!info.isFile() || !info.isExecutable()) {
                note->setText("文件没有执行权限");
                return;
            }
            preferred = file;
            review->setTool(file);
            note->setText("本次运行将使用所选 FFmpeg");
        });
        QObject::connect(stopButton, &QPushButton::clicked, page, &VideoPage::stopAll);
        auto *timer = new QTimer(page);
        QObject::connect(timer, &QTimer::timeout, page, [this] { update(); });
        timer->start(300);
        arrange();
        if (media::tool("ffmpeg").isEmpty())
            note->setText("未找到 FFmpeg，安装后重启或选择本机 FFmpeg。图片仍可浏览。");
    }

    int selected() const { return selector->currentIndex(); }
    int count() const { return split->currentData().toInt(); }
    Channel &current() const { return tiles[selected()]->channel; }

    void arrange() {
        while (auto *item = grid->takeAt(0))
            delete item;
        for (int i = 0; i < 16; ++i) {
            tiles[i]->hide();
            tiles[i]->selected = i == selected();
        }
        const int n = zoom ? 1 : count();
        const int side = n == 1 ? 1 : n == 4 ? 2 : n == 6 || n == 9 ? 3 : 4;
        const int large = n == 6 || n == 13 ? 2 : n == 8 ? 3 : 1;
        for (int row = 0; row < 4; ++row) {
            grid->setRowStretch(row, row < side ? 1 : 0);
            grid->setColumnStretch(row, row < side ? 1 : 0);
        }
        int idx = 0;
        for (int row = 0; row < side; ++row) {
            for (int col = 0; col < side; ++col) {
                if ((row || col) && row < large && col < large)
                    continue;
                const int span = row || col ? 1 : large;
                auto *tile = tiles[zoom ? selected() : idx++];
                grid->addWidget(tile, row, col, span, span);
                tile->show();
            }
        }
        update();
    }

    void update() {
        const bool busy = current().active() || current().recording();
        start->setEnabled(!busy);
        authorized->setEnabled(!busy && (mode->currentIndex() == Source::Tcp ||
                                        mode->currentIndex() == Source::Udp));
        mode->setEnabled(!busy);
        location->setEnabled(!busy && mode->currentIndex() != Source::Demo);
        stop->setEnabled(busy);
        photo->setEnabled(current().ready());
        rec->setEnabled(current().ready() || current().recording());
        rec->setText(current().automatic() ? "结束短录" : current().recording() ? "结束录像" : "录像");
        int playing = 0, recording = 0, ready = 0;
        for (auto *tile : tiles) {
            if (tile->channel.active())
                ++playing;
            if (tile->channel.ready())
                ++ready;
            if (tile->channel.recording()) {
                ++recording;
                tile->update();
            }
        }
        allPhotos->setEnabled(ready > 0);
        summary->setText(QString("预览 %1  ·  录像 %2").arg(playing).arg(recording));
    }

    VideoPage *page;
    media::Review *review;
    QList<Tile *> tiles;
    QGridLayout *grid;
    QTabWidget *tabs;
    QComboBox *split, *selector, *mode;
    QLineEdit *location;
    QPushButton *start, *authorized, *stop, *photo, *rec, *allPhotos;
    QCheckBox *alarmPhoto, *alarmMovie;
    QSpinBox *seconds;
    QLabel *note, *summary;
    QString folder, preferred;
    bool zoom = false;
};

VideoPage::VideoPage(QWidget *parent) : QWidget(parent), d(std::make_unique<Impl>(this)) {
}
VideoPage::~VideoPage() {
    stopAll();
}

QImage VideoPage::previewFrame(int channel) const {
    if (channel == 0)
        return d->review->previewFrame();
    if (channel < 1 || channel > d->tiles.size())
        return {};
    const auto *tile = d->tiles.at(channel - 1);
    return tile->channel.ready() ? tile->previewFrame() : QImage();
}

void VideoPage::openSource(const QString &url) {
    d->tabs->setCurrentIndex(0);
    if (d->current().active() || d->current().recording()) {
        int free = 0;
        while (free < 16 && (d->tiles[free]->channel.active() || d->tiles[free]->channel.recording()))
            ++free;
        if (free == 16) {
            d->note->setText("所有通道均在使用");
            return;
        }
        d->selector->setCurrentIndex(free);
    }
    const QString scheme = QUrl(url).scheme();
    d->mode->setCurrentIndex(scheme == "http" || scheme == "https" ? Source::Http : Source::Tcp);
    d->location->setText(url);
    d->note->setText("已填入视频源，点击预览开始连接");
}

void VideoPage::alarm(const QString &ip) {
    const bool capture = d->alarmPhoto->isChecked();
    const int seconds = d->alarmMovie->isChecked() ? d->seconds->value() : 0;
    if (!capture && !seconds)
        return;
    for (int i = 0; i < d->tiles.size(); ++i) {
        auto &channel = d->tiles.at(i)->channel;
        if (!channel.ready() || !channel.source().matchesIPv4(ip))
            continue;
        const auto action = channel.react(d->folder, capture, seconds);
        if (action.started) {
            const QString text = QString("通道 %1 已启动告警短录，%2 秒后结束").arg(i + 1).arg(seconds);
            d->note->setText(text);
            emit activity(text);
        }
        if (!action.photo.isEmpty())
            emit activity(QString("通道 %1 已执行告警抓图").arg(i + 1));
    }
    d->update();
}

void VideoPage::stopAll() {
    for (auto *tile : d->tiles)
        tile->channel.stop();
    QElapsedTimer time;
    time.start();
    d->review->stop();
    for (auto *tile : d->tiles)
        tile->channel.waitForStop(qMax(0, 1800 - int(time.elapsed())));
    d->location->clear();
    d->update();
}
