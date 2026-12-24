#include "MediaReview.h"
#include "desk/ConsoleStyle.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QTableWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace media {
namespace {
bool isPicture(const QString &file) {
    const QString ext = QFileInfo(file).suffix().toLower();
    return ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "bmp";
}

QIcon transportIcon(int direction) {
    QPixmap icon(40, 40);
    icon.fill(Qt::transparent);
    QPainter p(&icon);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#eff3f7"));
    if (!direction) {
        p.drawEllipse(2, 2, 36, 36);
        p.fillRect(13, 13, 14, 14, QColor("#373c45"));
    } else {
        p.translate(20, 20);
        p.scale(direction, 1);
        p.drawPolygon(QPolygonF{{-15, -14}, {-15, 14}, {8, 0}});
        p.drawRoundedRect(10, -14, 5, 28, 1, 1);
    }
    return QIcon(icon);
}
} // namespace

Review::Review(QWidget *parent) : QWidget(parent) {
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 6, 5);
    layout->setSpacing(6);
    rail = new QWidget;
    rail->setObjectName("playbackRail");
    rail->setStyleSheet("#playbackRail{background:#42474f;border-right:1px solid #2d323a;}"
                        "#playbackRail QToolButton:!checked:!hover{background:transparent;}");
    rail->setFixedWidth(146);
    auto *nav = new QVBoxLayout(rail);
    nav->setContentsMargins(9, 8, 9, 0);
    nav->setSpacing(0);
    auto item = [nav](const QString &title, console::Symbol symbol) {
        auto *button = new QToolButton;
        button->setProperty("menuSide", true);
        button->setText(title);
        button->setIcon(console::symbol(symbol));
        button->setIconSize(QSize(32, 32));
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setFixedHeight(74);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        nav->addWidget(button);
        return button;
    };
    auto *movies = item("本 地 回 放", console::Replay);
    auto *photos = item("图 片 回 放", console::Camera);
    auto *stats = item("目 标 统 计", console::Target);
    movies->setCheckable(true);
    photos->setCheckable(true);
    movies->setChecked(true);
    nav->addStretch();
    layout->addWidget(rail);

    auto *viewer = new QVBoxLayout;
    viewer->setContentsMargins(0, 6, 0, 0);
    viewer->setSpacing(5);
    layout->addLayout(viewer, 1);
    surface = new QLabel;
    surface->setObjectName("playbackSurface");
    surface->installEventFilter(this);
    surface->setAlignment(Qt::AlignCenter);
    surface->setStyleSheet("background:#000;border:2px solid #30343b;");
    surface->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    viewer->addWidget(surface, 1);
    auto *strip = new QFrame;
    strip->setObjectName("playbackControls");
    strip->setStyleSheet("#playbackControls{border:1px solid #30343b;background:#42474f;}"
                         "QSlider::groove:horizontal{background:#313740;height:10px;border-radius:5px;}"
                         "QSlider::sub-page:horizontal{background:#478fb9;border-radius:5px;}"
                         "QSlider::handle:horizontal{margin:-4px 0;background:#eee;border-radius:9px;"
                         "border:2px solid #478fb9;width:14px;}");
    controls = new QBoxLayout(QBoxLayout::LeftToRight, strip);
    controls->setContentsMargins(7, 7, 7, 7);
    controls->setSpacing(6);
    auto *actions = new QHBoxLayout;
    auto *timeline = new QHBoxLayout;
    controls->addLayout(actions);
    controls->addLayout(timeline, 1);
    actions->setSpacing(6);
    timeline->setSpacing(6);
    auto control = [actions](const QString &label, int direction) {
        auto *button = new QPushButton;
        button->setToolTip(label);
        button->setAccessibleName(label);
        button->setIcon(transportIcon(direction));
        button->setIconSize(QSize(20, 20));
        button->setStyleSheet("QPushButton{padding:0;border:0;background:transparent;}"
                              "QPushButton:hover{background:#555e6c;}");
        button->setFixedSize(32, 30);
        actions->addWidget(button);
        return button;
    };
    auto *prev = control("上一个", -1);
    toggle = new QPushButton("播放");
    toggle->setObjectName("playbackToggle");
    toggle->setEnabled(false);
    actions->addWidget(toggle);
    auto *next = control("下一个", 1);
    actions->addStretch();
    clock = new QLabel("00:00:00");
    timeline->addWidget(clock);
    progress = new QSlider(Qt::Horizontal);
    progress->setObjectName("playbackProgress");
    progress->setRange(0, 10000);
    progress->setEnabled(false);
    timeline->addWidget(progress, 1);
    end = new QLabel("--:--:--");
    timeline->addWidget(end);
    auto *halt = control("停止回放", 0);
    halt->setObjectName("playbackStop");
    rate = new QComboBox;
    rate->setObjectName("playbackRate");
    rate->addItems({"0.5×", "1×", "2×"});
    rate->setCurrentIndex(1);
    actions->addWidget(rate);
    viewer->addWidget(strip);

    auto *panel = new QWidget;
    panel->setFixedWidth(236);
    layout->addWidget(panel);
    auto *side = new QVBoxLayout(panel);
    side->setContentsMargins(0, 6, 0, 0);
    side->setSpacing(4);
    auto *filters = new QFrame;
    filters->setObjectName("reviewFilters");
    filters->setStyleSheet("#reviewFilters{border:1px solid #30343b;border-radius:3px;}");
    auto *rows = new QGridLayout(filters);
    rows->setContentsMargins(7, 6, 7, 6);
    rows->setSpacing(5);
    rows->setColumnStretch(1, 1);
    channelNumber = new QComboBox;
    channelNumber->setObjectName("playbackChannel");
    channelNumber->addItem("所有通道");
    for (int i = 1; i <= 16; ++i)
        channelNumber->addItem(QString("通道 %1").arg(i));
    kind = new QComboBox;
    kind->setObjectName("playbackKind");
    kind->addItems({"全部媒体", "录像", "图片", "告警录像", "告警图片"});
    day = new QDateEdit(QDate::currentDate());
    until = new QDateEdit(QDate::currentDate());
    day->setObjectName("playbackStartDate");
    until->setObjectName("playbackEndDate");
    for (auto *edit : {day, until}) {
        edit->setDisplayFormat("yyyy-MM-dd");
        edit->setCalendarPopup(true);
    }
    byDay = new QCheckBox("按修改日期筛选");
    rows->addWidget(new QLabel("设备通道"), 0, 0);
    rows->addWidget(channelNumber, 0, 1);
    rows->addWidget(new QLabel("媒体类型"), 1, 0);
    rows->addWidget(kind, 1, 1);
    rows->addWidget(new QLabel("开始日期"), 2, 0);
    rows->addWidget(day, 2, 1);
    rows->addWidget(new QLabel("结束日期"), 3, 0);
    rows->addWidget(until, 3, 1);
    rows->addWidget(byDay, 4, 0, 1, 2);
    auto *buttons = new QGridLayout;
    auto *choose = new QPushButton("读取目录…");
    auto *browse = new QPushButton("打开文件…");
    auto *reload = new QPushButton("查询");
    auto *reveal = new QPushButton("显示目录");
    save = new QPushButton("导出…");
    save->setObjectName("playbackExport");
    save->setEnabled(false);
    auto *clear = new QPushButton("重置筛选");
    clear->setObjectName("playbackReset");
    buttons->addWidget(reload, 0, 0);
    buttons->addWidget(save, 0, 1);
    buttons->addWidget(choose, 1, 0);
    buttons->addWidget(browse, 1, 1);
    buttons->addWidget(reveal, 2, 0);
    buttons->addWidget(clear, 2, 1);
    rows->addLayout(buttons, 5, 0, 1, 2);
    side->addWidget(filters);
    total = new QLabel;
    total->setAlignment(Qt::AlignCenter);
    total->setStyleSheet("background:#333842;color:#f2f3f6;font-weight:bold;padding:6px;");
    side->addWidget(total);
    files = new QTableWidget(0, 1);
    files->setSelectionBehavior(QAbstractItemView::SelectRows);
    files->setSelectionMode(QAbstractItemView::SingleSelection);
    files->setEditTriggers(QAbstractItemView::NoEditTriggers);
    files->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    files->horizontalHeader()->hide();
    files->verticalHeader()->hide();
    files->setShowGrid(false);
    files->setWordWrap(false);
    files->setTextElideMode(Qt::ElideMiddle);
    side->addWidget(files, 1);
    path = new QLabel;
    path->installEventFilter(this);
    notice = new QLabel("选择录像或图片开始回放");
    for (auto *label : {notice, path}) {
        label->setTextFormat(Qt::PlainText);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        side->addWidget(label);
    }
    connect(movies, &QToolButton::clicked, this, [this] { kind->setCurrentIndex(1); });
    connect(photos, &QToolButton::clicked, this, [this] { kind->setCurrentIndex(2); });
    movies->setAutoExclusive(true);
    photos->setAutoExclusive(true);
    connect(stats, &QToolButton::clicked, this, &Review::showStatistics);
    connect(kind, &QComboBox::currentIndexChanged, this,
            [movies, photos](int type) { (type == 2 || type == 4 ? photos : movies)->setChecked(true); });
    connect(clear, &QPushButton::clicked, this, [this] {
        QSignalBlocker number(channelNumber), dates(byDay), first(day), last(until);
        channelNumber->setCurrentIndex(0);
        day->setDate(QDate::currentDate());
        until->setDate(day->date());
        byDay->setChecked(false);
        if (kind->currentIndex())
            kind->setCurrentIndex(0);
        else
            refresh();
    });
    connect(halt, &QPushButton::clicked, this, [this] {
        clearMedia();
        notice->setText("已停止回放");
    });
    auto *job = new QFutureWatcher<bool>(this);
    connect(job, &QFutureWatcher<bool>::finished, this, [this, job] {
        exporting = false;
        save->setEnabled(!location.isEmpty());
        notice->setText(job->result() ? "已导出到所选目录" : "导出失败，请检查重名或写入权限");
    });
    connect(save, &QPushButton::clicked, this, [this, job] {
        const QString file = location;
        const QString directory = QFileDialog::getExistingDirectory(this, "选择导出目录");
        if (directory.isEmpty() || file.isEmpty())
            return;
        const QString output = QDir(directory).filePath(QFileInfo(file).fileName());
        exporting = true;
        save->setEnabled(false);
        job->setFuture(QtConcurrent::run([file, output] { return QFile::copy(file, output); }));
    });
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, "选择媒体目录", folder);
        if (!dir.isEmpty()) {
            setFolder(dir);
            refresh();
        }
    });
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(
            this, "打开本地媒体", folder,
            "媒体 (*.mp4 *.mkv *.mov *.avi *.ts *.flv *.m4v *.h264 *.h265 *.jpg *.jpeg *.png *.bmp)");
        if (!file.isEmpty())
            open(file);
    });
    connect(byDay, &QCheckBox::toggled, this, &Review::refresh);
    connect(day, &QDateEdit::dateChanged, this, [this](const QDate &date) {
        QSignalBlocker other(until), enabled(byDay);
        if (date > until->date())
            until->setDate(date);
        byDay->setChecked(true);
        refresh();
    });
    connect(until, &QDateEdit::dateChanged, this, [this](const QDate &date) {
        QSignalBlocker other(day), enabled(byDay);
        if (date < day->date())
            day->setDate(date);
        byDay->setChecked(true);
        refresh();
    });
    connect(channelNumber, &QComboBox::currentIndexChanged, this, &Review::refresh);
    connect(kind, &QComboBox::currentIndexChanged, this, &Review::refresh);
    connect(reload, &QPushButton::clicked, this, &Review::refresh);
    connect(files, &QTableWidget::currentCellChanged, this, [this](int row) {
        if (row >= 0 && files->item(row, 0))
            open(files->item(row, 0)->data(Qt::UserRole).toString());
    });
    connect(reveal, &QPushButton::clicked, this, [this] {
        const QString dir = location.isEmpty() ? folder : QFileInfo(location).absolutePath();
        if (QFileInfo(dir).isDir())
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    connect(prev, &QPushButton::clicked, this, [this] { changeRow(-1); });
    connect(next, &QPushButton::clicked, this, [this] { changeRow(1); });
    connect(toggle, &QPushButton::clicked, this, [this] {
        if (channel.active())
            pause();
        else
            play(duration && position >= duration ? 0 : position);
    });
    connect(rate, &QComboBox::currentIndexChanged, this, [this] {
        if (channel.active())
            play(channel.playbackMs());
    });
    connect(progress, &QSlider::sliderReleased, this, [this] {
        if (duration > 0)
            play(qMin(duration - 1, duration * progress->value() / 10000));
    });
    connect(progress, &QSlider::sliderMoved, this,
            [this](int value) { clock->setText(clockText(duration * value / 10000)); });
    connect(&channel, &Channel::frame, this, &Review::draw);
    connect(&channel, &Channel::ended, this, [this](bool natural) {
        if (natural)
            position = duration;
        toggle->setText("播放");
        updateTime();
    });
    connect(&channel, &Channel::status, this,
            [this](const QString &s, bool) { notice->setText(s + "    " + QFileInfo(location).fileName()); });
    connect(&probe, &QProcess::finished, this, [this](int code, QProcess::ExitStatus result) {
        if (code || result != QProcess::NormalExit)
            return;
        const double seconds = probe.readAllStandardOutput().trimmed().toDouble();
        if (seconds > 0 && seconds < 1e9) {
            duration = qint64(seconds * 1000.);
            progress->setEnabled(duration > 0);
            updateTime();
        }
    });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &Review::updateTime);
    timer->start(250);
}

void Review::setFolder(const QString &directory) {
    folder = directory;
    path->setToolTip(QDir::toNativeSeparators(folder).toHtmlEscaped());
    path->setText(path->fontMetrics().elidedText(QDir::toNativeSeparators(folder), Qt::ElideMiddle,
                                                 qMax(0, path->contentsRect().width() - 4)));
}

void Review::refresh() {
    QSignalBlocker block(files);
    files->setRowCount(0);
    total->setText("共找到 0 个");
    if (folder.isEmpty()) {
        clearMedia();
        return;
    }
    const QStringList patterns{"*.mp4",  "*.mov", "*.mkv", "*.avi",  "*.flv", "*.ts", "*.h264",
                               "*.h265", "*.m4v", "*.jpg", "*.jpeg", "*.png", "*.bmp"};
    const auto listing = QDir(folder).entryInfoList(patterns, QDir::Files | QDir::NoSymLinks, QDir::Time);
    // The original software used Ch1_... and local recordings use [ALARM-]CH01-....
    const QRegularExpression prefix(QString("^(?:ALARM-)?CH0?%1[-_]").arg(channelNumber->currentIndex()),
                                    QRegularExpression::CaseInsensitiveOption);
    const int filter = kind->currentIndex();
    for (const auto &info : listing) {
        if (byDay->isChecked() &&
            (day->date() > info.lastModified().date() || until->date() < info.lastModified().date()))
            continue;
        if (channelNumber->currentIndex() && !prefix.match(info.fileName()).hasMatch())
            continue;
        if (filter && ((filter % 2 == 0) != isPicture(info.fileName())))
            continue;
        if (filter >= 3 && !info.fileName().startsWith("ALARM-", Qt::CaseInsensitive))
            continue;
        int row = files->rowCount();
        if (row >= 5000)
            break;
        files->insertRow(row);
        auto *cell = new QTableWidgetItem(info.fileName());
        cell->setData(Qt::UserRole, info.absoluteFilePath());
        cell->setToolTip(info.fileName().toHtmlEscaped() + "\n" +
                         info.lastModified().toString("yyyy-MM-dd HH:mm:ss"));
        files->setItem(row, 0, cell);
        if (location == info.absoluteFilePath())
            files->setCurrentCell(row, 0);
    }
    total->setText(files->rowCount() == 5000 ? "最近 5000 个"
                                             : QString("共找到 %1 个").arg(files->rowCount()));
    if (files->currentRow() < 0 && !location.isEmpty())
        clearMedia();
}

void Review::changeRow(int increment) {
    int row = files->currentRow() < 0 ? 0 : files->currentRow() + increment;
    if (row >= 0 && row < files->rowCount())
        files->setCurrentCell(row, 0);
}

void Review::stop() {
    channel.stop();
    channel.waitForStop(0);
    if (probe.state() != QProcess::NotRunning) {
        probe.kill();
        probe.waitForFinished(400);
    }
}

void Review::clearMedia() {
    stop();
    QSignalBlocker block(files);
    files->clearSelection();
    files->setCurrentCell(-1, -1);
    location.clear();
    current = {};
    position = duration = 0;
    surface->clear();
    video = false;
    toggle->setEnabled(false);
    save->setEnabled(false);
    progress->setEnabled(false);
    updateTime();
    notice->setText("选择录像或图片开始回放");
}

void Review::open(const QString &file) {
    stop();
    position = duration = 0;
    location = file;
    save->setEnabled(!exporting);
    if (files->currentRow() >= 0 &&
        files->item(files->currentRow(), 0)->data(Qt::UserRole).toString() != file)
        files->setCurrentCell(-1, -1);
    video = !isPicture(file);
    toggle->setEnabled(video);
    progress->setEnabled(false);
    current = {};
    surface->clear();
    updateTime();
    if (!video) {
        QImageReader reader(file);
        const QSize size = reader.size();
        if (size.width() > 0 && size.height() > 0 && qint64(size.width()) * size.height() <= 200000000) {
            if (qMax(size.width(), size.height()) > 3200)
                reader.setScaledSize(size.scaled(3200, 3200, Qt::KeepAspectRatio));
            reader.setAutoTransform(true);
            draw(reader.read());
        }
        notice->setText(current.isNull() ? QString("图片过大或无法读取")
                                         : QString("%1 × %2    %3")
                                               .arg(size.width())
                                               .arg(size.height())
                                               .arg(QFileInfo(file).fileName()));
        return;
    }
    const QString ffprobe = tool("ffprobe", preferred);
    if (!ffprobe.isEmpty()) {
        probe.setProcessEnvironment(toolEnvironment());
        probe.setStandardErrorFile(QProcess::nullDevice());
        probe.start(ffprobe, {"-v", "error", "-protocol_whitelist", "file", "-show_entries",
                              "format=duration", "-of", "default=nw=1:nk=1", file});
    }
    play(0);
}

void Review::play(qint64 ms) {
    if (!video)
        return;
    channel.stop();
    channel.waitForStop(0);
    position = ms;
    Source source{Source::Local, location, 1, ms,
                  rate->currentIndex() == 0   ? .5
                  : rate->currentIndex() == 1 ? 1.
                                              : 2.};
    if (channel.start(source, tool("ffmpeg", preferred)))
        toggle->setText("暂停");
}

void Review::pause() {
    position = channel.playbackMs();
    channel.stop();
    channel.waitForStop(0);
    notice->setText("已暂停    " + QFileInfo(location).fileName());
}

void Review::updateTime() {
    if (progress->isSliderDown())
        return;
    if (channel.ready())
        position = channel.playbackMs();
    if (duration)
        position = qMin(position, duration);
    clock->setText(clockText(position));
    end->setText(duration ? clockText(duration) : QString("--:--:--"));
    progress->setValue(duration ? int(position * 10000 / duration) : 0);
}

void Review::draw(const QImage &image) {
    current = image;
    if (!image.isNull())
        surface->setPixmap(QPixmap::fromImage(image).scaled(surface->contentsRect().size(),
                                                            Qt::KeepAspectRatio, Qt::FastTransformation));
}

void Review::resizeEvent(QResizeEvent *event) {
    rail->setFixedWidth(width() < 850 ? 104 : 146);
    controls->setDirection(width() < 850 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    QWidget::resizeEvent(event);
}

bool Review::eventFilter(QObject *watched, QEvent *event) {
    if (watched == path && event->type() == QEvent::Resize)
        setFolder(folder);
    if (watched == surface && event->type() == QEvent::Resize && !current.isNull())
        draw(current);
    return QWidget::eventFilter(watched, event);
}
} // namespace media
