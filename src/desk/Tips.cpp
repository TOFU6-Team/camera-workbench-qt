#include "ConsoleStyle.h"
#include "Language.h"

namespace console {
namespace {
// Ordinary notices only. These dialogs have no affirmative result or operation callback.
class Notice final : public QDialog {
    Q_OBJECT
  public:
    Notice(QWidget *owner, bool corner)
        : QDialog(owner, Qt::Tool | Qt::FramelessWindowHint), corner(corner), slide(this, "pos") {
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_QuitOnClose, false);
        owner->installEventFilter(this);
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *frame = new QFrame;
        frame->setFrameShape(QFrame::StyledPanel);
        outer->addWidget(frame);
        auto *layout = new QVBoxLayout(frame);
        auto *header = new QHBoxLayout;
        title = new QLabel;
        title->setTextFormat(Qt::PlainText);
        auto font = title->font();
        font.setBold(true);
        title->setFont(font);
        header->addWidget(title);
        header->addStretch();
        remaining = new QLabel;
        remaining->setObjectName("tipCountdown");
        header->addWidget(remaining);
        auto *close = new QToolButton;
        close->setObjectName(corner ? "tipClose" : "infoClose");
        close->setText(QString(QChar(0x00d7)));
        close->setStyleSheet("QToolButton {font-size:20px;padding:0;}");
        close->setFixedSize(26, 26);
        close->setAccessibleName(ui::text("关闭"));
        close->setToolTip(close->accessibleName());
        connect(close, &QToolButton::clicked, this, &QDialog::reject);
        header->addWidget(close);
        layout->addLayout(header);
        body = new QPlainTextEdit;
        body->setObjectName("tipBody");
        body->setReadOnly(true);
        body->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        body->setFrameShape(QFrame::NoFrame);
        body->setStyleSheet("QPlainTextEdit {background:transparent;border:0;}");
        layout->addWidget(body);
        if (!corner) {
            auto *ok = new QPushButton(ui::text("确定"));
            ok->setObjectName("infoOk");
            connect(ok, &QPushButton::clicked, this, &QDialog::reject);
            layout->addWidget(ok, 0, Qt::AlignCenter);
        }
        slide.setDuration(500);
        slide.setEasingCurve(QEasingCurve::InOutQuad);
        timer.setTimerType(Qt::PreciseTimer);
        timer.setInterval(1000);
        connect(&timer, &QTimer::timeout, this, [this] {
            if (--seconds == 0)
                hide();
            else
                updateCountdown();
        });
    }

    void present(const QString &caption, const QString &message, int duration) {
        timer.stop();
        slide.stop();
        seconds = duration;
        updateCountdown();
        setWindowTitle(caption);
        title->setText(caption);
        body->setPlainText(message);
        body->verticalScrollBar()->setValue(0);
        auto *owner = parentWidget();
        auto *screen = owner->screen();
        const QRect area = owner->isFullScreen() ? screen->geometry() : screen->availableGeometry();
        const int width =
            qMin(area.width(), qBound(300, body->fontMetrics().horizontalAdvance(message) + 48, 520));
        const int textHeight =
            body->fontMetrics()
                .boundingRect(QRect(0, 0, width - 40, 10000), Qt::TextWrapAnywhere, message)
                .height();
        const int height = qMin(area.height(), qBound(150, textHeight + (corner ? 80 : 122), 270));
        setFixedSize(width, height);
        QPoint end = corner ? QPoint(area.right() + 1 - width, area.bottom() + 1 - height)
                            : owner->frameGeometry().center() - rect().center();
        end.setX(qBound(area.left(), end.x(), area.right() + 1 - width));
        end.setY(qBound(area.top(), end.y(), area.bottom() + 1 - height));
        const bool animate = corner && !isVisible();
        move(animate ? QPoint(end.x(), area.bottom() + 1) : end);
        show();
        if (animate) {
            slide.setStartValue(pos());
            slide.setEndValue(end);
            slide.start();
        }
        if (seconds)
            timer.start();
    }

  private:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (object == parentWidget() &&
            (event->type() == QEvent::Hide || event->type() == QEvent::WindowBlocked))
            hide();
        return QDialog::eventFilter(object, event);
    }
    void hideEvent(QHideEvent *event) override {
        slide.stop();
        timer.stop();
        QDialog::hideEvent(event);
    }
    void updateCountdown() {
        remaining->setText(seconds ? ui::text("关闭倒计时 %1 s").arg(seconds) : QString());
        remaining->setVisible(seconds > 0);
    }
    const bool corner;
    QPropertyAnimation slide;
    QTimer timer;
    int seconds = 0;
    QLabel *title, *remaining;
    QPlainTextEdit *body;
};

void present(QWidget *parent, bool corner, const QString &caption, const QString &message) {
    if (!parent || message.isEmpty())
        return;
    auto *owner = parent->window();
    if (auto *modal = QApplication::activeModalWidget(); modal && modal != owner)
        return;
    const int seconds = QSettings().value("desktop/tipSeconds", 3).toInt();
    const auto name = corner ? "videoTip" : "infoMessage";
    auto *notice = owner->findChild<Notice *>(name, Qt::FindDirectChildrenOnly);
    if (seconds == 10000) {
        if (notice)
            notice->hide();
        return;
    }
    if (!notice) {
        notice = new Notice(owner, corner);
        notice->setObjectName(name);
    }
    notice->present(ui::text(caption), ui::text(message), seconds >= 0 && seconds <= 120 ? seconds : 3);
}
} // namespace

void information(QWidget *parent, const QString &title, const QString &body) {
    present(parent, false, title, body);
}
void showTip(QWidget *parent, const QString &body) {
    present(parent, true, "提示", body);
}
void dismissTips(QWidget *parent) {
    for (auto *notice : parent->findChildren<Notice *>())
        notice->hide();
}
} // namespace console

#include "Tips.moc"
