#include "MediaReview.h"
#include "SoundButton.h"
#include "VideoPage.h"
#include "desk/ConsoleStyle.h"
#include "desk/Language.h"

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
#include <QMenu>
#include <QMouseEvent>
#include <algorithm>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QTableWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace media {
namespace {
// Checking a row must not interrupt the file being watched. Only a double click
// changes the playing row. Keyboard navigation still uses currentCellChanged.
class MediaList final : public QTableWidget {
  public:
    MediaList() : QTableWidget(0, 1) {
        click.setSingleShot(true);
        connect(&click, &QTimer::timeout, this, &MediaList::commit);
        connect(model(), &QAbstractItemModel::rowsAboutToBeRemoved, this, &MediaList::cancel);
    }
    void commit() {
        const auto index = pending;
        cancel();
        if (index.isValid()) {
            auto *entry = item(index.row(), 0);
            entry->setCheckState(entry->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
        }
    }
    bool waitingForClick() const { return pending.isValid(); }
    std::function<void()> pendingSelection;

  protected:
    void mousePressEvent(QMouseEvent *event) override {
        commit();
        if (event->button() == Qt::LeftButton) {
            pending = indexAt(event->position().toPoint());
            if (pending.isValid()) {
                click.start(300);
                pendingSelection();
            }
        }
    }
    void mouseReleaseEvent(QMouseEvent *) override {}
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        if (event->button() != Qt::LeftButton)
            return;
        const auto index = indexAt(event->position().toPoint());
        if (!index.isValid())
            return;
        cancel();
        {
            QSignalBlocker block(this);
            setCurrentCell(index.row(), 0);
        }
        emit cellDoubleClicked(index.row(), 0);
    }

  private:
    void cancel() {
        click.stop();
        pending = QModelIndex();
    }
    QTimer click;
    QPersistentModelIndex pending;
};

// Clicking the original seek bar selects the pointed position, including between ticks.
// Keep native handle dragging and use the same release signal for a direct track click.
class PlaybackSlider final : public QSlider {
  public:
    PlaybackSlider() : QSlider(Qt::Horizontal) {}

  protected:
    void mousePressEvent(QMouseEvent *event) override {
        QStyleOptionSlider option;
        initStyleOption(&option);
        const auto handle =
            style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
        if (event->button() != Qt::LeftButton || handle.contains(event->position().toPoint()))
            return QSlider::mousePressEvent(event);
        direct = true;
        setSliderDown(true);
        selectAt(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if (!direct)
            return QSlider::mouseMoveEvent(event);
        selectAt(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (!direct || event->button() != Qt::LeftButton)
            return QSlider::mouseReleaseEvent(event);
        selectAt(event);
        direct = false;
        setSliderDown(false);
    }

  private:
    bool direct = false;
    void selectAt(QMouseEvent *event) {
        QStyleOptionSlider option;
        initStyleOption(&option);
        const int length = style()->pixelMetric(QStyle::PM_SliderLength, &option, this);
        const int span = style()->pixelMetric(QStyle::PM_SliderSpaceAvailable, &option, this);
        setSliderPosition(QStyle::sliderValueFromPosition(
            minimum(), maximum(), qRound(event->position().x()) - length / 2, span, option.upsideDown));
        event->accept();
    }
};

bool isPicture(const QString &file) {
    const QString ext = QFileInfo(file).suffix().toLower();
    return ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "bmp";
}

QStringList mediaDirectories() {
    const QSettings settings;
    const auto source = [&](const QString &key) {
        const QString value = settings.value("media/" + key).toString().trimmed();
        return value.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(value).absoluteFilePath());
    };
    // Keep roles separate even when two of them point at the same directory.
    return {source("photo"), source("video"), source("alarmPhoto"), source("alarmVideo")};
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

QStringList Review::checkedFiles(bool all) const {
    // Playback position and row focus never authorize a file action.
    if (!all && static_cast<const MediaList *>(files)->waitingForClick())
        return {};
    QStringList paths;
    for (int row = 0; row < files->rowCount(); ++row) {
        auto *item = files->item(row, 0);
        if (item && (all || item->checkState() == Qt::Checked))
            paths << item->data(Qt::UserRole).toString();
    }
    return paths;
}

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
    auto *nvr = item("录像机回放", console::Live);
    nvr->setObjectName("playbackNvr");
    auto *stats = item("目 标 统 计", console::Target);
    movies->setObjectName("playbackMovies");
    photos->setObjectName("playbackPhotos");
    stats->setObjectName("playbackStats");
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
    prev = control("上一个", -1);
    prev->setObjectName("playbackPrevious");
    toggle = new QPushButton("播放");
    toggle->setObjectName("playbackToggle");
    toggle->setEnabled(false);
    actions->addWidget(toggle);
    next = control("下一个", 1);
    next->setObjectName("playbackNext");
    actions->addStretch();
    clock = new QLabel("00:00:00");
    timeline->addWidget(clock);
    progress = new PlaybackSlider;
    progress->setObjectName("playbackProgress");
    progress->setMinimumWidth(40);
    progress->setRange(0, 10000);
    progress->setEnabled(false);
    timeline->addWidget(progress, 1);
    end = new QLabel("--:--:--");
    // Proportional digits must not move the seek track as the time changes.
    // Keep the size flexible for long picture counts and translated captions.
    for (auto *label : {clock, end}) {
        const auto metrics = label->fontMetrics();
        int digit = 0;
        for (const auto c : QStringLiteral("0123456789"))
            digit = qMax(digit, metrics.horizontalAdvance(c));
        label->setMinimumWidth(qMax(74, 6 * digit + 2 * metrics.horizontalAdvance(':') + 4));
        label->setAlignment(Qt::AlignCenter);
    }
    timeline->addWidget(end);
    auto *halt = control("停止回放", 0);
    halt->setObjectName("playbackStop");
    rate = new QComboBox;
    rate->setObjectName("playbackRate");
    rate->addItems({"0.5×", "1×", "2×"});
    rate->setCurrentIndex(1);
    actions->addWidget(rate);
    sound = new SoundButton("playback", strip);
    actions->addWidget(sound);
    sound->hide();
    connect(sound, &SoundButton::levelChanged, this,
            [this](int level) { channel.setSound(isVisible() ? level : 0); });
    connect(&channel, &Channel::status, this, [this] {
        sound->setVisible(video);
        sound->setInfo(!channel.active()           ? "回放未启动"
                       : !channel.audioAvailable() ? "音频输出不可用"
                       : channel.audioBytes()      ? "录像包含音轨"
                                                   : "尚未收到音频");
    });
    connect(&channel, &Channel::frame, this, [this] {
        if (channel.audioAvailable() && channel.audioBytes())
            sound->setInfo("录像包含音轨");
    });
    viewer->addWidget(strip);

    auto *panel = new QWidget;
#ifdef Q_OS_WIN
    // Confine the wrapped hint and the extra photo filters to the sidebar.
    // Otherwise the outer scroll area uses the list's preferred height and
    // pushes the player controls below the viewport on high-DPI desktops.
    auto *sidebar = new QScrollArea;
    sidebar->setObjectName("playbackSidebar");
    sidebar->setFrameShape(QFrame::NoFrame);
    sidebar->setFixedWidth(236);
    sidebar->setWidgetResizable(true);
    sidebar->setWidget(panel);
    layout->addWidget(sidebar);
#else
    panel->setFixedWidth(236);
    layout->addWidget(panel);
#endif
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
    for (int i = 1; i <= VideoPage::ChannelCount; ++i)
        channelNumber->addItem(QString("通道 %1").arg(i));
    kind = new QComboBox;
    kind->setObjectName("playbackKind");
    kind->addItem("全部媒体", 0);
    kind->addItem("存储视频", 1);
    kind->addItem("存储图片", 2);
    kind->addItem("报警视频", 3);
    kind->addItem("报警图片", 4);
    const auto today = QDate::currentDate();
    day = new QDateEdit(today.addDays(-20));
    until = new QDateEdit(today.addDays(1));
    day->setObjectName("playbackStartDate");
    until->setObjectName("playbackEndDate");
    for (auto *edit : {day, until}) {
        edit->setDisplayFormat("yyyy-MM-dd");
        edit->setCalendarPopup(true);
    }
    byDay = new QCheckBox(ui::english() ? "Filter by date" : "按日期筛选");
    byDay->setToolTip(ui::english() ? "Use the original archive date when folder, channel and timestamp "
                                      "agree. Otherwise use the file modification date."
                                    : "原厂目录、通道和文件时间戳一致时按归档日期筛选，其他文件按修改日期筛选。");
    rows->addWidget(new QLabel("设备通道"), 0, 0);
    rows->addWidget(channelNumber, 0, 1);
    rows->addWidget(new QLabel("媒体类型"), 1, 0);
    rows->addWidget(kind, 1, 1);
    rows->addWidget(new QLabel("开始日期"), 2, 0);
    rows->addWidget(day, 2, 1);
    rows->addWidget(new QLabel("结束日期"), 3, 0);
    rows->addWidget(until, 3, 1);
    rows->addWidget(byDay, 4, 0, 1, 2);
    speedLabel = new QLabel("100 ms");
    speedLabel->setObjectName("playbackImageInterval");
    speed = new PlaybackSlider;
    speed->setRange(1, 10);
    speed->setObjectName("playbackImageSpeed");
    speed->setToolTip("每张图片显示 100 至 1000 毫秒，向右调慢");
    rows->addWidget(speedLabel, 5, 0);
    rows->addWidget(speed, 5, 1);
    auto *buttons = new QGridLayout;
    buttons->setSpacing(3);
    auto *choose = new QPushButton("读取目录…");
    auto *browse = new QPushButton("打开文件…");
    auto *reload = new QPushButton("查询");
    auto *reveal = new QPushButton("显示目录");
    save = new QPushButton("下载…");
    choose->setObjectName("playbackFolder");
    browse->setObjectName("playbackBrowse");
    reload->setObjectName("playbackSearch");
    reveal->setObjectName("playbackReveal");
    save->setObjectName("playbackExport");
    save->setEnabled(false);
    auto *clear = new QPushButton("重置筛选");
    clear->setObjectName("playbackReset");
    buttons->addWidget(reload, 0, 0);
    buttons->addWidget(save, 0, 1);
    remove = new QPushButton("删除…");
    remove->setObjectName("playbackDelete");
    clearList = new QPushButton("清空…");
    clearList->setObjectName("playbackClear");
    clearList->setToolTip("清空仅处理可识别的存储和报警文件。其他文件请单独选择后删除。");
    pdf = new QPushButton("报告…");
    pdf->setObjectName("playbackPdf");
    print = new QPushButton("打印…");
    print->setObjectName("playbackPrint");
    for (auto *button : {save, remove, pdf, print})
        button->setToolTip(ui::text("仅处理勾选的列表文件。双击或打开文件只预览。"));
    buttons->addWidget(remove, 1, 0);
    buttons->addWidget(clearList, 1, 1);
    buttons->addWidget(pdf, 2, 0);
    buttons->addWidget(print, 2, 1);
    buttons->addWidget(choose, 3, 0);
    buttons->addWidget(browse, 3, 1);
    buttons->addWidget(reveal, 4, 0);
    buttons->addWidget(clear, 4, 1);
    rows->addLayout(buttons, 6, 0, 1, 2);
    side->addWidget(filters);
    total = new QLabel;
    total->setAlignment(Qt::AlignCenter);
    total->setStyleSheet("background:#333842;color:#f2f3f6;font-weight:bold;padding:6px;");
    side->addWidget(total);
    auto *hint = new QLabel(ui::english() ? "Click to check, double-click to open" : "单击勾选，双击打开");
    hint->setObjectName("playbackHint");
    hint->setAlignment(Qt::AlignCenter);
    hint->setWordWrap(true);
    side->addWidget(hint);
    auto *list = new MediaList;
    files = list;
    list->pendingSelection = [this] { syncMediaActions(); };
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
#ifdef Q_OS_WIN
    path->setObjectName("playbackPath");
#endif
    path->installEventFilter(this);
    notice = new QLabel;
    notice->setObjectName("playbackNotice");
    notice->installEventFilter(this);
    for (auto *label : {notice, path}) {
        label->setTextFormat(Qt::PlainText);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        side->addWidget(label);
    }
    setNotice(ui::text("选择录像或图片开始回放"));
#ifdef Q_OS_WIN
    connect(movies, &QToolButton::clicked, this, [this] { selectView(1); });
    connect(photos, &QToolButton::clicked, this, [this] { selectView(2); });
#else
    connect(movies, &QToolButton::clicked, this, [this] { kind->setCurrentIndex(kind->findData(1)); });
    connect(photos, &QToolButton::clicked, this, [this] { kind->setCurrentIndex(2); });
#endif
    movies->setAutoExclusive(true);
    photos->setAutoExclusive(true);
    connect(stats, &QToolButton::clicked, this, &Review::showStatistics);
    connect(kind, &QComboBox::currentIndexChanged, this, [this, movies, photos] {
        const int type = kind->currentData().toInt();
        const bool picture = type == 2 || type == 4;
        (picture ? photos : movies)->setChecked(true);
        QSettings().setValue("playback/view", type == 0 ? 0 : picture ? 2 : 1);
    });
    kind->setCurrentIndex(qBound(0, QSettings().value("playback/view", 0).toInt(), 2));
#ifdef Q_OS_WIN
    selectedType = kind->currentData().toInt();
#endif
    connect(clear, &QPushButton::clicked, this, [this, movies] {
        QSignalBlocker number(channelNumber), dates(byDay), first(day), last(until);
        channelNumber->setCurrentIndex(0);
        const auto today = QDate::currentDate();
        day->setDate(today.addDays(-20));
        until->setDate(today.addDays(1));
        byDay->setChecked(false);
#ifdef Q_OS_WIN
        QSignalBlocker type(kind);
        kind->setCurrentIndex(0);
        movies->setChecked(true);
        QSettings().setValue("playback/view", kind->currentData().toInt());
        savedViews.clear();
#else
        if (kind->currentIndex())
            return kind->setCurrentIndex(0);
#endif
        refresh();
    });
    connect(halt, &QPushButton::clicked, this, [this] {
        clearMedia();
        setNotice(ui::text("已停止回放"));
    });
    connect(remove, &QPushButton::clicked, this, [this] { moveToBin(false); });
    connect(clearList, &QPushButton::clicked, this, [this] { moveToBin(true); });
    connect(pdf, &QPushButton::clicked, this, [this] { report(false); });
    connect(print, &QPushButton::clicked, this, [this] { report(true); });
    connect(files, &QTableWidget::itemChanged, this, &Review::syncMediaActions);
    files->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(files, &QWidget::customContextMenuRequested, this, [this, list](QPoint pos) {
        list->commit();
        QMenu menu(files);
        auto mark = [this](Qt::CheckState state) {
            QSignalBlocker block(files);
            for (int i = 0; i < files->rowCount(); ++i)
                files->item(i, 0)->setCheckState(state);
            syncMediaActions();
        };
        menu.addAction("全部勾选", this, [mark] { mark(Qt::Checked); });
        menu.addAction("取消勾选", this, [mark] { mark(Qt::Unchecked); });
        menu.addSeparator();
        menu.addAction("查询全部保存目录", this, [this] {
            setFolder(defaultFolder, true);
            refresh();
        });
        menu.addAction("撤销上次移入回收站", this, &Review::restore)->setEnabled(!moved.isEmpty());
        menu.exec(files->viewport()->mapToGlobal(pos));
    });
    connect(save, &QPushButton::clicked, this, [this] {
        const auto paths = checkedFiles();
        if (paths.isEmpty() || exporting)
            return;
        slides.stop();
        syncMediaActions();
        const auto revision = queryRevision;
        const auto action = QStringLiteral("下载") + mediaType();
        const int selectedChannel = channelNumber->currentIndex();
        const QString directory = QFileDialog::getExistingDirectory(this, ui::text("选择本地下载目录"));
        if (directory.isEmpty() || !stillSelected(revision, paths))
            return;
        exporting = true;
        syncMediaActions();
        auto *job = new QFutureWatcher<int>(this);
        connect(job, &QFutureWatcherBase::finished, this,
                [this, job, total = paths.size(), action, selectedChannel] {
                    const auto copied = job->result();
                    job->deleteLater();
                    exporting = false;
                    syncMediaActions();
                    setNotice(
                        ui::text("已复制 %1 / %2 个，跳过同名或不可用文件").arg(copied).arg(total));
                    if (copied)
                        emit userAction(action + QString("，已复制 %1 / %2 个").arg(copied).arg(total),
                                        selectedChannel);
                });
        QHash<QString, ListedFile> sources;
        for (const auto &file : paths)
            if (listedFiles.contains(file) && !(recording && recording(file)))
                sources.insert(file, listedFiles.value(file));
        job->setFuture(QtConcurrent::run([paths, directory, sources] {
            int copied = 0;
            for (const auto &file : paths) {
                const auto entry = sources.constFind(file);
                if (entry != sources.cend() && entry->unchanged(file) &&
                    QFile::copy(file, QDir(directory).filePath(QFileInfo(file).fileName())))
                    ++copied;
            }
            return copied;
        }));
    });
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, ui::text("选择媒体目录"), folder);
        if (!dir.isEmpty()) {
            setFolder(dir);
            refresh();
        }
    });
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(
            this, ui::text("打开本地媒体"), folder,
            ui::text(
                "媒体 (*.mp4 *.mkv *.mov *.avi *.ts *.flv *.m4v *.h264 *.h265 *.jpg *.jpeg *.png *.bmp)"));
        if (!file.isEmpty())
            open(file);
    });
    connect(byDay, &QCheckBox::toggled, this, &Review::filtersChanged);
    connect(day, &QDateEdit::dateChanged, this, [this](const QDate &date) {
        QSignalBlocker other(until), enabled(byDay);
        if (date > until->date())
            until->setDate(date);
        byDay->setChecked(true);
        filtersChanged();
    });
    connect(until, &QDateEdit::dateChanged, this, [this](const QDate &date) {
        QSignalBlocker other(day), enabled(byDay);
        if (date < day->date())
            day->setDate(date);
        byDay->setChecked(true);
        filtersChanged();
    });
    connect(channelNumber, &QComboBox::currentIndexChanged, this, &Review::filtersChanged);
    connect(kind, &QComboBox::currentIndexChanged, this, &Review::filtersChanged);
    connect(reload, &QPushButton::clicked, this, &Review::refresh);
    connect(files, &QTableWidget::currentCellChanged, this, [this](int row) {
        if (row >= 0 && files->item(row, 0))
            open(files->item(row, 0)->data(Qt::UserRole).toString());
    });
    connect(files, &QTableWidget::cellDoubleClicked, this, [this](int row) {
        if (auto *entry = files->item(row, 0))
            open(entry->data(Qt::UserRole).toString());
    });
    connect(reveal, &QPushButton::clicked, this, [this] {
        const QString dir = location.isEmpty() ? folder : QFileInfo(location).absolutePath();
        if (QFileInfo(dir).isDir())
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    connect(prev, &QPushButton::clicked, this, [this] { changeRow(-1); });
    connect(next, &QPushButton::clicked, this, [this] { changeRow(1); });
    // frmVideoPlayImage uses units of 100 ms. A larger value means a slower slideshow.
    slides.setTimerType(Qt::PreciseTimer);
    slides.setInterval(speed->value() * 100);
    connect(speed, &QSlider::valueChanged, this, [this](int step) {
        speedLabel->setText(QString("%1 ms").arg(step * 100));
        slides.setInterval(step * 100);
    });
    connect(&slides, &QTimer::timeout, this, [this] {
        if (progress->isSliderDown())
            return;
        if (files->currentRow() + 1 >= files->rowCount()) {
            slides.stop();
            syncMediaActions();
        } else
            changeRow(1);
    });
    connect(toggle, &QPushButton::clicked, this, [this] {
        if (photosOnly() && !video) {
            if (slides.isActive())
                slides.stop();
            else {
                if (files->currentRow() < 0 || files->currentRow() + 1 >= files->rowCount())
                    files->setCurrentCell(0, 0);
                slides.start();
            }
            syncMediaActions();
            return;
        }
        if (playing())
            pause();
        else
            play(duration && position >= duration ? 0 : position);
    });
    connect(rate, &QComboBox::currentIndexChanged, this, [this] {
        if (playing())
            play(channel.playbackMs());
    });
    connect(progress, &QSlider::sliderReleased, this, [this] {
        if (photosOnly() && !video)
            files->setCurrentCell(progress->value(), 0);
        else if (duration > 0) {
            const auto target = duration * progress->value() / 10000;
            if (playing())
                play(qMin(duration - 1, target));
            else
                play(target, true);
        }
    });
    connect(progress, &QSlider::sliderMoved, this, [this](int value) {
        clock->setText(photosOnly() && !video ? ui::text("第 %1 张").arg(value + 1)
                                              : clockText(duration * value / 10000));
    });
    connect(&channel, &Channel::frame, this, &Review::draw);
    connect(&channel, &Channel::ended, this, [this](bool natural) {
        if (natural && !channel.source().singleFrame)
            position = duration;
        toggle->setText(ui::text("播放"));
        updateTime();
    });
    connect(&channel, &Channel::status, this, [this](const QString &s, bool warning) {
        const auto state = channel.source().singleFrame && !warning ? ui::text("已暂停") : ui::text(s);
        setNotice(state + "    " + QFileInfo(location).fileName());
    });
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
    syncMediaActions();
}

void Review::setImagesEnabled(bool on) {
    auto *photos = findChild<QToolButton *>("playbackPhotos");
    photos->setVisible(on);
    photos->setEnabled(on);
    if (on == (kind->findData(2) >= 0))
        return;
#ifdef Q_OS_WIN
    savedViews.clear();
#endif
    const int filter = kind->currentData().toInt();
    {
        QSignalBlocker block(kind);
        if (on) {
            kind->insertItem(0, ui::text("全部媒体"), 0);
            kind->insertItem(2, ui::text("存储图片"), 2);
            kind->addItem(ui::text("报警图片"), 4);
        } else {
            for (int value : {4, 2, 0})
                kind->removeItem(kind->findData(value));
        }
        kind->setCurrentIndex(kind->findData(!on && filter % 2 == 0 ? 1 : filter));
    }
    if (!on && filter % 2 == 0) {
        findChild<QToolButton *>("playbackMovies")->setChecked(true);
        QSettings().setValue("playback/view", 1);
        clearMedia();
        refresh();
    }
}

void Review::setFolder(const QString &directory, bool configured) {
#ifdef Q_OS_WIN
    savedViews.clear();
    applied = {};
#endif
    if (configured)
        defaultFolder = directory;
    configuredFolders = configured;
    folder = directory;
    path->setToolTip(QDir::toNativeSeparators(folder).toHtmlEscaped());
    updateFolderLabel();
}

void Review::updateFolderLabel() {
    path->setText(path->fontMetrics().elidedText(QDir::toNativeSeparators(folder), Qt::ElideMiddle,
                                                 qMax(0, path->contentsRect().width() - 4)));
}

#ifdef Q_OS_WIN
static int playbackPage(int type) {
    return type == 0 ? 0 : type % 2 ? 1 : 2;
}

Review::Criteria Review::criteria() const {
    return {selectedType, channelNumber->currentIndex(), day->date(), until->date(), byDay->isChecked()};
}

bool Review::invalidateChangedDirectories(const QStringList &directories) {
    if (!configuredFolders || queriedDirectories == directories)
        return false;
    queriedDirectories = directories;
    savedViews.clear();
    applied = {};
    return true;
}

void Review::rememberView() {
    const int page = playbackPage(selectedType);
    if (!page || !applied.start.isValid())
        return;
    // A tab switch ends the double-click window. Settle a pending check or
    // uncheck before the table is copied and its current rows disappear.
    static_cast<MediaList *>(files)->commit();
    auto &view = savedViews[page];
    view.edited = criteria();
    view.applied = applied;
    view.metadata = listedFiles;
    view.count = total->text();
    view.rows.clear();
    view.rows.reserve(files->rowCount());
    for (int row = 0; row < files->rowCount(); ++row)
        view.rows.append(*files->item(row, 0));
}

void Review::selectView(int page) {
    const bool changed = invalidateChangedDirectories(mediaDirectories());
    if (playbackPage(selectedType) == page) {
        if (changed)
            refresh();
        return;
    }
    rememberView();
    clearMedia();
    const auto saved = savedViews.take(page);
    const auto today = QDate::currentDate();
    const bool cached = saved.applied.start.isValid();
    const auto choice = cached ? saved.edited : Criteria{page, 0, today.addDays(-20), today.addDays(1), false};
    {
        QSignalBlocker type(kind), number(channelNumber), dates(byDay), first(day), last(until);
        selectedType = choice.type;
        kind->setCurrentIndex(kind->findData(choice.type));
        channelNumber->setCurrentIndex(choice.channel);
        day->setDate(choice.start);
        until->setDate(choice.end);
        byDay->setChecked(choice.dated);
    }
    QSettings().setValue("playback/view", page);
    if (!cached)
        return refresh();
    // Do not rescan on a tab change. A new file is visible only after Search.
    ++queryRevision;
    QSignalBlocker block(files);
    files->setRowCount(0);
    files->setRowCount(saved.rows.size());
    for (int i = 0; i < saved.rows.size(); ++i)
        files->setItem(i, 0, new QTableWidgetItem(saved.rows.at(i)));
    total->setText(saved.count);
    listedFiles = saved.metadata;
    applied = saved.applied;
    filtersChanged();
}
#endif

bool Review::pendingSearch() const {
#ifdef Q_OS_WIN
    const auto edit = criteria();
    return applied.start.isValid() &&
           (edit.type != applied.type || edit.channel != applied.channel || edit.dated != applied.dated ||
            (edit.dated && (edit.start != applied.start || edit.end != applied.end)));
#else
    return false;
#endif
}

void Review::filtersChanged() {
#ifdef Q_OS_WIN
    const int type = kind->currentData().toInt();
    // Moving across media classes via the combined selector is an explicit
    // view change. Within a class, edits only affect the next Search.
    if (playbackPage(selectedType) != playbackPage(type)) {
        rememberView();
        savedViews.remove(playbackPage(type));
        return refresh();
    }
    selectedType = type;
    ++queryRevision;
    syncMediaActions();
    setNotice(fullNotice);
#else
    refresh();
#endif
}

void Review::refresh() {
    const auto directories = mediaDirectories();
#ifdef Q_OS_WIN
    invalidateChangedDirectories(directories);
    selectedType = kind->currentData().toInt();
    applied = criteria();
    setNotice(fullNotice);
#endif
    ++queryRevision;
    slides.stop();
    QSignalBlocker block(files);
    listedFiles.clear();
    files->setRowCount(0);
    total->setText(ui::text("共找到 0 个"));
    if (folder.isEmpty()) {
        clearMedia();
        return;
    }
    const QStringList patterns{"*.mp4",  "*.mov", "*.mkv",  "*.avi", "*.flv",  "*.ts",  "*.h264",
                               "*.h265", "*.m4v", "*.webm", "*.jpg", "*.jpeg", "*.png", "*.bmp"};
    const auto &photo = directories.at(0), &movie = directories.at(1), &alarmPhoto = directories.at(2),
               &alarmMovie = directories.at(3);
    QStringList roots{QDir::cleanPath(QFileInfo(folder).absoluteFilePath())};
    if (configuredFolders)
        for (const auto &custom : directories)
            if (!custom.isEmpty() && !roots.contains(custom))
                roots.append(custom);
    path->setToolTip(roots.join("\n").toHtmlEscaped());
    struct Candidate {
        QFileInfo file;
        bool alarm, bulk;
        QDateTime archived;
        int channel;
        QDateTime playbackTime() const { return archived.isValid() ? archived : file.lastModified(); }
    };
    QList<Candidate> listing;
    const auto subdirs = QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks;
    const auto regular = QDir::Files | QDir::NoSymLinks;
    static const QRegularExpression generated(
        R"(^(?:ALARM-)?CH(0[0-9]|[1-5][0-9]|6[0-4])-(\d{8}-\d{6}-\d{3})-[0-9a-f]{8}\.(?:jpg|mp4)\z)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression legacy(
        R"(^(?:.*_)?Ch(\d{1,2})_(\d{4}-\d{2}-\d{2}-\d{2}-\d{2}-\d{2})(?:-(\d{3})|_[0-9a-f]{32})?\.[a-z0-9]+\z)",
        QRegularExpression::CaseInsensitiveOption);
    auto usable = [](const QFileInfo &dir) {
        return dir.isDir() && !dir.isSymLink() && !dir.isJunction() &&
               !dir.canonicalFilePath().split('/').contains(".tofu6-trash", Qt::CaseInsensitive);
    };
    // A directory may be both the common output folder and an alarm destination.
    // Never infer alarm ownership from a folder alone when the two roles overlap.
    auto scan = [&](const QFileInfo &root) {
        if (!usable(root))
            return;
        const auto base = QDir(root.absoluteFilePath());
        const auto path = base.absolutePath();
        const auto components = path.split('/');
        const bool alarmTree = components.contains("image_alarm", Qt::CaseInsensitive) ||
                               components.contains("video_alarm", Qt::CaseInsensitive);
        const bool normalTree = components.contains("image_normal", Qt::CaseInsensitive) ||
                                components.contains("video_normal", Qt::CaseInsensitive);
        const auto common = defaultFolder.isEmpty() ? QString() : QDir(defaultFolder).absolutePath();
        const auto separate = [&](const QString &alarm, const QString &normal) {
            return path == alarm && path != (normal.isEmpty() ? common : normal);
        };
        const bool alarmImages = separate(alarmPhoto, photo);
        const bool alarmVideos = separate(alarmMovie, movie);
        auto tree = base.dirName().toLower();
        QDate selectedDay;
        int selectedChannel = 0;
        bool selectedCapture = false;
#ifdef Q_OS_WIN
        // A copied TVMS archive may be opened at any level. Read the context
        // from its suffix, but never walk up to enumerate siblings.
        static const QRegularExpression subtree(
            R"((?:^|/)(image_normal|video_normal|image_alarm|video_alarm)/(\d{4}-\d{2}-\d{2})(?:/Ch([1-9]\d?)(?:/(click|collect))?)?\z)",
            QRegularExpression::CaseInsensitiveOption);
        const auto match = subtree.match(path);
        if (match.hasMatch()) {
            const auto day = QDate::fromString(match.captured(2), "yyyy-MM-dd");
            const auto channel = match.captured(3).toInt();
            const bool capture = !match.captured(4).isEmpty();
            const auto category = match.captured(1).toLower();
            if (day.isValid() && channel <= VideoPage::ChannelCount && (!capture || category == "image_normal")) {
                auto ancestor = root;
                for (int i = 0; i < 1 + (channel != 0) + capture; ++i) {
                    ancestor = QFileInfo(ancestor.absolutePath());
                    if (!usable(ancestor))
                        return;
                }
                selectedDay = day;
                selectedChannel = channel;
                selectedCapture = capture;
                tree = category;
            }
        }
#endif
        auto add = [&](const QFileInfo &file, int number, bool capture, const QDate &folderDay) {
            if (file.isSymLink() || file.isJunction())
                return;
            const auto name = file.fileName();
            const bool image = isPicture(name);
            const auto stamp = generated.match(name);
            const bool alarmPrefix = name.startsWith("ALARM-", Qt::CaseInsensitive);
            const bool local = stamp.hasMatch() && (stamp.captured(1) != "00" || (alarmPrefix && image)) &&
                               QDateTime::fromString(stamp.captured(2), "yyyyMMdd-HHmmss-zzz").isValid();
            const auto old = legacy.match(name);
            const auto stampTime = number && old.hasMatch() && old.captured(1).toInt() == number
                                       ? QDateTime::fromString(old.captured(2), "yyyy-MM-dd-HH-mm-ss")
                                       : QDateTime();
            const bool dated = stampTime.isValid();
            // A copy may change mtime. Trust the filename only inside the matching original
            // archive tree. Keep the real mtime for change detection before removal.
            QDateTime archived;
            if (dated && !alarmPrefix && stampTime.date() == folderDay) {
                const bool clip = !capture && (tree == "video_normal" || tree == "video_alarm") &&
                                  name.endsWith(".mp4", Qt::CaseInsensitive);
                const bool photoFile = tree == (capture ? "image_normal" : "image_alarm") &&
                                       name.endsWith(".jpg", Qt::CaseInsensitive);
                if (clip || photoFile)
                    archived = stampTime.addMSecs(old.captured(3).toInt());
            }
            // Legacy normal photos are in click/collect, whereas alarm photos
            // sit directly in yyyy-MM-dd/ChN. New files identify alarms by name.
            const bool inAlarmFolder = alarmTree || (image ? alarmImages : alarmVideos);
            const bool legacyAlarm = image && dated && !normalTree && (path != photo || path == alarmPhoto);
            const bool alarm = alarmPrefix || (!capture && !local && (inAlarmFolder || legacyAlarm));
            const bool conflictingLocation = !alarm && inAlarmFolder;
            // Opening a narrower directory is for review. Don't expand the
            // set eligible for Clear just because legacy dates now resolve.
            const bool inScope = selectedDay.isValid() ? local && file.absolutePath() == path : local || dated;
            const bool bulk = inScope && !conflictingLocation;
            listing.append({file, alarm, bulk, archived, number});
        };
        auto scanChannel = [&](const QFileInfo &ch, const QDate &folderDay, bool openedDirectly) {
            const int n = ch.fileName().mid(2).toInt();
            if (n < 1 || n > VideoPage::ChannelCount || !usable(ch))
                return;
            const QDir channelDir(ch.absoluteFilePath());
            const auto prefix = QString("Ch%1_").arg(n);
            const auto archiveDay = ch.fileName().mid(2) == QString::number(n) ? folderDay : QDate();
            for (const auto &file : channelDir.entryInfoList(patterns, regular)) {
                if (file.fileName().startsWith(prefix, Qt::CaseInsensitive) ||
                    file.fileName().startsWith("ALARM-", Qt::CaseInsensitive))
                    add(file, n, false, archiveDay);
                else if (openedDirectly)
                    add(file, 0, false, {});
            }
#ifdef Q_OS_WIN
            // TVMS stores alarm pictures directly in the channel folder.
            if (tree == "image_alarm")
                return;
#endif
            for (const auto &leaf : {"click", "collect"}) {
                const QFileInfo capture(channelDir.filePath(leaf));
                if (!usable(capture))
                    continue;
                const auto pattern = prefix + "*.jpg";
                for (const auto &file :
                     QDir(capture.absoluteFilePath()).entryInfoList({pattern, "*_" + pattern}, regular))
                    add(file, n, true, archiveDay);
            }
        };
        if (selectedChannel && !selectedCapture) {
            scanChannel(root, selectedDay, true);
            return;
        }
        for (const auto &file : base.entryInfoList(patterns, regular))
            add(file, selectedChannel, selectedCapture, selectedDay);
        auto scanDay = [&](const QDir &dir, const QDate &date) {
            for (const auto &ch : dir.entryInfoList({"Ch?", "Ch??"}, subdirs))
                scanChannel(ch, date, false);
        };
        if (selectedDay.isValid()) {
            if (!selectedCapture)
                scanDay(base, selectedDay);
            return;
        }
        for (const auto &date : base.entryInfoList({"*-*-*"}, subdirs)) {
            const auto folderDay = QDate::fromString(date.fileName(), "yyyy-MM-dd");
            if (usable(date) && folderDay.isValid())
                scanDay(QDir(date.absoluteFilePath()), folderDay);
        }
    };
    QSet<QString> scanned;
    for (const auto &root : roots) {
        if (!usable(QFileInfo(root)))
            continue;
        for (const auto &name : {"", "image_normal", "image_alarm", "video_normal", "video_alarm"}) {
            const auto entry = QDir::cleanPath(QDir(root).absoluteFilePath(name));
            if (!scanned.contains(entry)) {
                scanned.insert(entry);
                scan(QFileInfo(entry));
            }
        }
    }
    std::stable_sort(listing.begin(), listing.end(), [](const Candidate &a, const Candidate &b) {
        return a.playbackTime() > b.playbackTime();
    });
    // The original software used Ch1_... and local recordings use [ALARM-]CH01-....
    const QRegularExpression prefix(QString("^(?:ALARM-|.*_)?CH0?%1[-_]").arg(channelNumber->currentIndex()),
                                    QRegularExpression::CaseInsensitiveOption);
    const int filter = kind->currentData().toInt();
    QSet<QString> seen;
    QList<const Candidate *> matches;
    for (const auto &candidate : listing) {
        const auto &info = candidate.file;
        const auto canonical = info.canonicalFilePath();
        if (canonical.isEmpty() || canonical.contains("/.tofu6-trash/") || seen.contains(canonical))
            continue;
        seen.insert(canonical);
        const auto timestamp = candidate.playbackTime();
        if (byDay->isChecked() && (day->date() > timestamp.date() || until->date() < timestamp.date()))
            continue;
        if (channelNumber->currentIndex() && !prefix.match(info.fileName()).hasMatch())
            continue;
        if (filter && ((filter % 2 == 0) != isPicture(info.fileName())))
            continue;
        if (filter && candidate.alarm != (filter >= 3))
            continue;
        listedFiles.insert(info.absoluteFilePath(),
                           {canonical, info.size(), info.lastModified().toMSecsSinceEpoch(), candidate.alarm,
                            candidate.bulk});
        matches.append(&candidate);
        if (matches.size() == 5000)
            break;
    }
#ifdef Q_OS_WIN
    // Windows TVMS groups by day and numeric channel, then uses file modification time.
    // Select the newest 5000 first. All Media and unrecognized files keep newest-first order.
    if (filter && std::all_of(matches.cbegin(), matches.cend(),
                              [](const Candidate *entry) { return entry->archived.isValid(); }))
        std::stable_sort(matches.begin(), matches.end(), [](const Candidate *a, const Candidate *b) {
            if (a->archived.date() != b->archived.date())
                return a->archived.date() < b->archived.date();
            if (a->channel != b->channel)
                return a->channel < b->channel;
            const auto left = a->file.lastModified(), right = b->file.lastModified();
            return left == right ? a->archived > b->archived : left < right;
        });
#endif
    for (const auto *entry : matches) {
        const auto &info = entry->file;
        const int row = files->rowCount();
        files->insertRow(row);
        auto *cell = new QTableWidgetItem(info.fileName());
        cell->setData(Qt::UserRole, info.absoluteFilePath());
        cell->setCheckState(Qt::Unchecked);
        const auto sourceLabel = entry->archived.isValid()
                                     ? (ui::english() ? "Archive time  " : "归档时间  ")
                                     : (ui::english() ? "Modified  " : "修改时间  ");
        cell->setToolTip(ui::text("单击勾选，双击打开\n") + info.fileName().toHtmlEscaped() + "\n" +
                         sourceLabel + entry->playbackTime().toString("yyyy-MM-dd HH:mm:ss"));
        files->setItem(row, 0, cell);
        if (location == info.absoluteFilePath())
            files->setCurrentCell(row, 0);
    }
    total->setText(files->rowCount() == 5000 ? ui::text("最近 5000 个")
                                             : ui::text("共找到 %1 个").arg(files->rowCount()));
    if (files->currentRow() < 0 && !location.isEmpty())
        clearMedia();
    syncMediaActions();
}

void Review::changeRow(int increment) {
    int row = files->currentRow() < 0 ? 0 : files->currentRow() + increment;
    if (row >= 0 && row < files->rowCount())
        files->setCurrentCell(row, 0);
}

void Review::stop() {
    slides.stop();
    toggle->setText(ui::text("播放"));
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
    sound->hide();
    toggle->setEnabled(false);
    save->setEnabled(false);
    progress->setEnabled(false);
    syncMediaActions();
    setNotice(ui::text("选择录像或图片开始回放"));
}

void Review::open(const QString &file) {
    const bool advance = slides.isActive() && isPicture(file);
    stop();
    if (advance)
        slides.start();
    position = duration = 0;
    location = file;
    if (files->currentRow() >= 0 &&
        files->item(files->currentRow(), 0)->data(Qt::UserRole).toString() != file)
        files->setCurrentCell(-1, -1);
    video = !isPicture(file);
    sound->setVisible(video);
    toggle->setEnabled(video);
    progress->setEnabled(false);
    current = {};
    surface->clear();
    syncMediaActions();
    if (!video) {
        QImageReader reader(file);
        const QSize size = reader.size();
        if (size.width() > 0 && size.height() > 0 && qint64(size.width()) * size.height() <= 200000000) {
            if (qMax(size.width(), size.height()) > 3200)
                reader.setScaledSize(size.scaled(3200, 3200, Qt::KeepAspectRatio));
            reader.setAutoTransform(true);
            draw(reader.read());
        }
        setNotice(current.isNull() ? ui::text("图片过大或无法读取")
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

void Review::play(qint64 ms, bool singleFrame) {
    if (!video)
        return;
    channel.stop();
    channel.waitForStop(0);
    position = ms;
    if (singleFrame) {
        current = {};
        surface->clear();
    }
    // stop() emits ended() synchronously with the previous position. Keep the requested
    // position on screen while the replacement decoder starts.
    updateTime();
    Source source{Source::Local, location, 1, ms,
                  rate->currentIndex() == 0   ? .5
                  : rate->currentIndex() == 1 ? 1.
                                              : 2.};
    source.singleFrame = singleFrame;
    source.audio = !singleFrame;
    if (singleFrame)
        source.rate = 1.;
    source.hardware = selectedDecoder();
    if (channel.start(source, tool("ffmpeg", preferred)) && !singleFrame)
        toggle->setText(ui::text("暂停"));
}

void Review::pause() {
    position = channel.playbackMs();
    channel.stop();
    channel.waitForStop(0);
    setNotice(ui::text("已暂停    ") + QFileInfo(location).fileName());
}

void Review::updateTime() {
    if (progress->isSliderDown())
        return;
    if (photosOnly() && !video) {
        const int row = files->currentRow();
        clock->setText(ui::text("第 %1 张").arg(row + 1));
        end->setText(ui::text("共 %1 张").arg(files->rowCount()));
        progress->setValue(qMax(0, row));
        return;
    }
    if (channel.ready() && playing())
        position = channel.playbackMs();
    if (duration)
        position = qMin(position, duration);
    clock->setText(clockText(position));
    end->setText(duration ? clockText(duration) : QString("--:--:--"));
    progress->setValue(duration ? int(position * 10000 / duration) : 0);
}

void Review::draw(const QImage &image) {
    current = image;
    if (!image.isNull()) {
        const auto bounds = surface->contentsRect().size();
        const auto target = video ? bounds : image.size().boundedTo(bounds);
        surface->setPixmap(
            QPixmap::fromImage(image).scaled(target, Qt::KeepAspectRatio, Qt::FastTransformation));
    }
}

void Review::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
#ifdef Q_OS_WIN
    // Workbench can hide and reshow this page without changing the video tab.
    if (applied.start.isValid() && invalidateChangedDirectories(mediaDirectories()))
        refresh();
#endif
    channel.setSound(sound->level());
}

void Review::hideEvent(QHideEvent *event) {
    sound->dismiss();
    channel.setSound(0);
    QWidget::hideEvent(event);
}

void Review::resizeEvent(QResizeEvent *event) {
    rail->setFixedWidth(width() < 850 ? 104 : 146);
    controls->setDirection(width() < 1040 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    QWidget::resizeEvent(event);
}

void Review::setNotice(const QString &message) {
    fullNotice = message;
    const auto text = pendingSearch() ? (ui::english() ? "Filters changed. Click Search." : "筛选条件已变，请点查询")
                                      : message;
    notice->setToolTip(text.toHtmlEscaped());
    notice->setText(notice->fontMetrics().elidedText(text, Qt::ElideMiddle,
                                                     qMax(0, notice->contentsRect().width() - 4)));
}

bool Review::eventFilter(QObject *watched, QEvent *event) {
    if (watched == notice && event->type() == QEvent::Resize)
        setNotice(fullNotice);
    if (watched == path && event->type() == QEvent::Resize) {
#ifdef Q_OS_WIN
        // Text elision is not a folder selection and must keep both queries.
        updateFolderLabel();
#else
        setFolder(folder, configuredFolders);
#endif
    }
    if (watched == surface && event->type() == QEvent::Resize && !current.isNull())
        draw(current);
    return QWidget::eventFilter(watched, event);
}
} // namespace media
