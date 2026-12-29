#include "AlarmQueue.h"
#include "Language.h"

namespace {
constexpr int ImageRole = Qt::UserRole + 1;
constexpr int ChannelRole = ImageRole + 1;
constexpr int SourceRole = ChannelRole + 1;
constexpr int TimeRole = SourceRole + 1;

QString channelName(int channel) {
    return channel ? QStringLiteral("Ch %1").arg(channel) : ui::text("未绑定");
}

class AlarmRow final : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        const auto key = index.siblingAtColumn(0);
        if (!key.data(ImageRole).isValid()) {
            QStyledItemDelegate::paint(p, option, index);
            return;
        }
        auto opt = option;
        initStyleOption(&opt, index);
        opt.text.clear();
        opt.icon = {};
        const auto *widget = opt.widget;
        auto *style = widget ? widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, p, widget);
        p->save();
        const auto rect = opt.rect.adjusted(3, 1, -3, -1);
        p->setClipRect(rect);
        if (index.column() == 0) {
            auto font = opt.font;
            font.setBold(true);
            p->setFont(font);
            const bool selected = opt.state.testFlag(QStyle::State_Selected);
            p->setPen(opt.palette.color(selected ? QPalette::HighlightedText : QPalette::Text));
            const int mid = rect.center().y();
            p->drawText(QRect(rect.left(), mid - 36, rect.width(), 22), Qt::AlignCenter,
                        key.data().toString());
            font.setBold(false);
            p->setFont(font);
            p->drawText(QRect(rect.left(), mid - 11, rect.width(), 22), Qt::AlignCenter,
                        channelName(key.data(ChannelRole).toInt()));
            p->drawText(
                QRect(rect.left(), mid + 14, rect.width(), 22), Qt::AlignCenter,
                p->fontMetrics().elidedText(key.data(SourceRole).toString(), Qt::ElideMiddle, rect.width()));
        } else {
            const auto icon = index.data(Qt::DecorationRole).value<QIcon>();
            icon.paint(p, rect, Qt::AlignCenter);
        }
        p->restore();
    }
};
} // namespace

class AlarmCanvas final : public QWidget {
  public:
    QImage picture;
    QString emptyMessage;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#10161d"));
        if (picture.isNull()) {
            p.setPen(Qt::white);
            p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, emptyMessage);
            return;
        }
        QRect bounds({}, picture.size().scaled(size(), Qt::KeepAspectRatio));
        bounds.moveCenter(rect().center());
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(bounds, picture);
    }
};

AlarmQueue::AlarmQueue(QTableWidget *table, QWidget *owner)
    : QObject(table), list(table), window(new QDialog(owner)), caption(new QLabel), canvas(new AlarmCanvas) {
    owner->installEventFilter(this);
    list->setRowCount(0);
    list->horizontalHeader()->hide();
#ifdef Q_OS_WIN
    list->setColumnWidth(0, 66);
#else
    list->setColumnWidth(0, 92);
#endif
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    list->setItemDelegate(new AlarmRow(list));
    auto *stack = qobject_cast<QStackedWidget *>(list->parentWidget());
    Q_ASSERT(stack);
    const int index = stack->indexOf(list), current = stack->currentIndex();
    stack->removeWidget(list);
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(3);
    auto *bar = new QHBoxLayout;
#ifdef Q_OS_WIN
    // The hidden alarm page also sets the minimum width of the device list.
    if (ui::english())
        bar->setDirection(QBoxLayout::TopToBottom);
#endif
    auto *follow = new QPushButton(ui::text("最新告警图"));
    follow->setObjectName("alarmFollowLatest");
    auto *event = new QPushButton(ui::text("查看记录"));
    event->setObjectName("alarmOpenEvent");
    event->setEnabled(false);
    bar->addWidget(follow);
    bar->addWidget(event);
    layout->addLayout(bar);
    layout->addWidget(list, 1);
    list->show(); // removeWidget() explicitly hides the table.
    stack->insertWidget(index, panel);
    stack->setCurrentIndex(current);
    connect(follow, &QPushButton::clicked, this, &AlarmQueue::showLatest);
    connect(list, &QTableWidget::currentCellChanged, event,
            [event](int row) { event->setEnabled(row >= 0); });
    connect(event, &QPushButton::clicked, this, [this] {
        if (list->currentRow() >= 0) {
            window->close();
            emit openEvent(list->currentRow());
        }
    });
    connect(list, &QTableWidget::cellDoubleClicked, this, &AlarmQueue::activate);
    connect(list->model(), &QAbstractItemModel::rowsAboutToBeRemoved, this,
            [this](const QModelIndex &, int first, int last) {
                for (int i = first; i <= last; ++i)
                    if (const auto *item = list->item(i, 0))
                        cache.remove(item->data(ImageRole).toULongLong());
            });

    window->setObjectName("alarmImageWindow");
    window->setMinimumSize(256, 256);
    window->resize(680, 470);
    caption->setObjectName("alarmImageCaption");
    caption->setTextFormat(Qt::PlainText);
    caption->setWordWrap(true);
    canvas->setObjectName("alarmImageCanvas");
    auto *body = new QVBoxLayout(window);
    body->addWidget(caption);
    body->addWidget(canvas, 1);
    connect(window, &QDialog::finished, this, [this] {
        following = false;
        canvas->picture = {};
    });

    dispatch.setInterval(1);
    dispatch.setTimerType(Qt::PreciseTimer);
    connect(&dispatch, &QTimer::timeout, this, [this] {
        if (!pending.isEmpty())
            present(pending.dequeue());
        if (pending.isEmpty())
            dispatch.stop();
    });
}

void AlarmQueue::append(const QString &message, qint64 event, int channel, const QString &source,
                        QImage image) {
    if (image.width() > 1600 || image.height() > 1600)
        image = image.scaled(1600, 1600, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const Alert alert{message, event, channel, source, image, QDateTime::currentDateTime()};
    if (image.isNull()) {
        // A text-only notification is synchronous. Keep earlier images ahead
        // of it without letting it evict an image or replacing its snapshot.
        while (!pending.isEmpty())
            present(pending.dequeue());
        dispatch.stop();
        present(alert);
        return;
    }
    if (pending.size() >= 6)
        pending.dequeue();
    pending.enqueue(alert);
    if (!dispatch.isActive())
        dispatch.start();
}

bool AlarmQueue::eventFilter(QObject *source, QEvent *event) {
    if (event->type() == QEvent::Hide && !event->spontaneous()) {
        cancelPending();
        window->close();
    }
    return QObject::eventFilter(source, event);
}

void AlarmQueue::cancelPending() {
    dispatch.stop();
    pending.clear();
}

void AlarmQueue::present(const Alert &alert) {
    emit prepend(alert.message);
    auto *time = list->item(0, 0);
    auto *message = list->item(0, 1);
    if (!time || !message)
        return;
    time->setText(alert.time.time().toString("HH:mm:ss"));
    time->setData(Qt::UserRole, alert.event);
    if (!alert.image.isNull()) {
        ++serial;
        time->setData(ImageRole, serial);
        time->setData(ChannelRole, alert.channel);
        time->setData(SourceRole, alert.source);
        time->setData(TimeRole, alert.time);
        time->setToolTip(message->toolTip());
        const auto thumb = alert.image.scaled(196, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        message->setIcon(QIcon(QPixmap::fromImage(thumb)));
        cache.insert(serial, new QImage(alert.image), int(alert.image.sizeInBytes() / 1024 + 1));
        list->setRowHeight(0, 130);
        if (window->isVisible() && following)
            display(0);
    }
    if (list->currentRow() < 0)
        list->setCurrentCell(0, 0);
}

void AlarmQueue::display(int row) {
    const auto *time = list->item(row, 0);
    const auto *item = list->item(row, 1);
    QString info;
    canvas->picture = {};
    canvas->emptyMessage = ui::text("等待设备告警图");
    if (time && item) {
        const auto *picture = cache.object(time->data(ImageRole).toULongLong());
        canvas->picture = picture ? *picture : item->icon().pixmap(196, 128).toImage();
        info = time->data(TimeRole).toDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz") + "  ·  " +
               channelName(time->data(ChannelRole).toInt()) + "  ·  " + time->data(SourceRole).toString();
        if (!picture)
            info += "  ·  " + ui::text("仅缩略图");
    }
    window->setProperty("eventId", time ? time->data(Qt::UserRole) : QVariant());
    window->setProperty("following", following);
    window->setWindowTitle(following ? ui::text("跟随最新告警图") : ui::text("查看选中告警图"));
    caption->setText(info);
    caption->setVisible(!info.isEmpty());
    canvas->update();
}

void AlarmQueue::showLatest() {
    following = true;
    int row = 0;
    while (row < list->rowCount() && (!list->item(row, 0) || !list->item(row, 0)->data(ImageRole).isValid()))
        ++row;
    display(row);
    window->show();
    window->raise();
    window->activateWindow();
}

#ifdef Q_OS_WIN
void AlarmQueue::showChannel(int channel) {
    if (channel < 1)
        return;
    // Pin this image, just as if the user had opened its row. Unrelated
    // incoming alarms must not replace it, including an empty result.
    following = false;
    int row = 0;
    for (; row < list->rowCount(); ++row) {
        const auto *time = list->item(row, 0);
        if (time && time->data(ChannelRole).toInt() == channel && time->data(ImageRole).isValid())
            break;
    }
    display(row);
    window->setWindowTitle(channelName(channel) + " · " + ui::text("最新告警图"));
    if (row == list->rowCount()) {
        canvas->emptyMessage = ui::english() ? "No alarm image for this channel." : "本通道暂无告警图片";
        canvas->update();
    }
    window->show();
    window->raise();
    window->activateWindow();
}
#endif

void AlarmQueue::activate(int row, int) {
    const auto *item = list->item(row, 0);
    if (!item)
        return;
    if (!item->data(ImageRole).isValid()) {
        window->close();
        emit openEvent(row);
        return;
    }
    following = false;
    display(row);
    window->show();
    window->raise();
    window->activateWindow();
}
