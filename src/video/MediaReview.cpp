#include "MediaReview.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSplitter>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace media {
namespace {
bool isPicture(const QString &file) {
    const QString ext = QFileInfo(file).suffix().toLower();
    return ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "bmp";
}
} // namespace

Review::Review(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    auto *head = new QHBoxLayout;
    auto *choose = new QPushButton("读取目录…");
    auto *browse = new QPushButton("打开文件…");
    auto *reload = new QPushButton("查询");
    day = new QDateEdit(QDate::currentDate());
    day->setDisplayFormat("yyyy-MM-dd");
    day->setCalendarPopup(true);
    byDay = new QCheckBox("按日期");
    day->setEnabled(false);
    kind = new QComboBox;
    kind->addItems({"全部媒体", "录像", "图片"});
    head->addWidget(choose);
    head->addWidget(browse);
    head->addStretch();
    head->addWidget(kind);
    head->addWidget(byDay);
    head->addWidget(day);
    head->addWidget(reload);
    layout->addLayout(head);
    path = new QLabel;
    path->setTextFormat(Qt::PlainText);
    path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(path);

    auto *splitter = new QSplitter;
    files = new QTableWidget(0, 2);
    files->setHorizontalHeaderLabels({"文件名", "修改时间"});
    files->setSelectionBehavior(QAbstractItemView::SelectRows);
    files->setSelectionMode(QAbstractItemView::SingleSelection);
    files->setEditTriggers(QAbstractItemView::NoEditTriggers);
    files->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    files->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    files->verticalHeader()->hide();
    files->setShowGrid(false);
    files->setWordWrap(false);
    files->setTextElideMode(Qt::ElideMiddle);
    files->setAlternatingRowColors(true);
    splitter->addWidget(files);
    surface = new QLabel("从列表选择文件回放");
    surface->setAlignment(Qt::AlignCenter);
    surface->setStyleSheet("background:#111c27;color:#b1c1ce;border-radius:6px;");
    surface->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    surface->setMinimumSize(220, 150);
    splitter->addWidget(surface);
    splitter->setSizes({270, 620});
    layout->addWidget(splitter, 1);
    progress = new QSlider(Qt::Horizontal);
    progress->setRange(0, 10000);
    progress->setEnabled(false);
    layout->addWidget(progress);
    auto *actions = new QHBoxLayout;
    auto *prev = new QPushButton("上一个");
    auto *next = new QPushButton("下一个");
    toggle = new QPushButton("播放");
    toggle->setEnabled(false);
    rate = new QComboBox;
    rate->addItems({"0.5×", "1×", "2×"});
    rate->setCurrentIndex(1);
    clock = new QLabel("00:00:00 / --:--:--");
    auto *reveal = new QPushButton("打开所在目录");
    for (auto *button : {prev, next, toggle})
        actions->addWidget(button);
    actions->addWidget(rate);
    actions->addWidget(clock);
    actions->addStretch();
    actions->addWidget(reveal);
    layout->addLayout(actions);
    notice = new QLabel("支持 JPEG、PNG、BMP 及 FFmpeg 可解码的本地录像");
    notice->setTextFormat(Qt::PlainText);
    notice->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(notice);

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
    connect(byDay, &QCheckBox::toggled, day, &QDateEdit::setEnabled);
    connect(byDay, &QCheckBox::toggled, this, &Review::refresh);
    connect(day, &QDateEdit::dateChanged, this, &Review::refresh);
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
    connect(progress, &QSlider::sliderMoved, this, [this](int value) {
        clock->setText(clockText(duration * value / 10000) + " / " + clockText(duration));
    });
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
    path->setText(QDir::toNativeSeparators(folder));
}

void Review::refresh() {
    QSignalBlocker block(files);
    files->setRowCount(0);
    if (folder.isEmpty())
        return;
    const QStringList patterns{"*.mp4",  "*.mov", "*.mkv", "*.avi",  "*.flv", "*.ts", "*.h264",
                               "*.h265", "*.m4v", "*.jpg", "*.jpeg", "*.png", "*.bmp"};
    const auto listing = QDir(folder).entryInfoList(patterns, QDir::Files | QDir::NoSymLinks, QDir::Time);
    for (const auto &info : listing) {
        if (byDay->isChecked() && day->date() != info.lastModified().date())
            continue;
        if (kind->currentIndex() == (isPicture(info.fileName()) ? 1 : 2))
            continue;
        int row = files->rowCount();
        if (row >= 5000)
            break;
        files->insertRow(row);
        auto *cell = new QTableWidgetItem(info.fileName());
        cell->setData(Qt::UserRole, info.absoluteFilePath());
        cell->setToolTip(info.fileName());
        files->setItem(row, 0, cell);
        files->setItem(row, 1, new QTableWidgetItem(info.lastModified().toString("MM-dd HH:mm:ss")));
    }
    const QString total =
        files->rowCount() == 5000 ? "最近 5000 项" : QString("%1 项").arg(files->rowCount());
    path->setText(total + "    " + QDir::toNativeSeparators(folder));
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

void Review::open(const QString &file) {
    stop();
    position = duration = 0;
    location = file;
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
    clock->setText(clockText(position) + " / " + (duration ? clockText(duration) : QString("--:--:--")));
    progress->setValue(duration ? int(position * 10000 / duration) : 0);
}

void Review::draw(const QImage &image) {
    current = image;
    if (!image.isNull())
        surface->setPixmap(
            QPixmap::fromImage(image).scaled(surface->size(), Qt::KeepAspectRatio, Qt::FastTransformation));
}

void Review::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    if (!current.isNull())
        draw(current);
}
} // namespace media
