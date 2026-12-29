#include "MapPreview.h"
#include <QtGlobal>
#ifdef Q_OS_WIN
#include "Access.h"
#include "ConsoleStyle.h"
#include "Language.h"
#include "Operators.h"
#include "video/VideoChannel.h"
#include <QtWidgets>
#include <algorithm>

namespace maps {
namespace {
QString title() { return ui::english() ? "Video Preview" : "视频预览"; }

class Picture final : public QWidget {
  public:
    QImage frame;
    QString message = ui::english() ? "Connecting…" : "正在连接…";

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::black);
        if (frame.isNull()) {
            painter.setPen(Qt::white);
            painter.drawText(rect().adjusted(16, 8, -16, -8), Qt::AlignCenter | Qt::TextWordWrap, message);
            return;
        }
        QRect target(QPoint(), frame.size().scaled(size(), Qt::KeepAspectRatio));
        target.moveCenter(rect().center());
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(target, frame);
    }
};

// A map preview owns just one silent decoder. It never selects, replaces or stops a monitor tile.
class Preview final : public QDialog {
  public:
    Preview(QWidget *owner, const media::Source &source)
        : QDialog(owner, Qt::Dialog | Qt::FramelessWindowHint) {
        setObjectName("frmVideoPreview");
        setWindowTitle(title());
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_QuitOnClose, false);
        setMinimumSize(400, 300);
        resize(800, 600);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(3, 0, 3, 3);
        layout->setSpacing(0);
        auto *bar = new QHBoxLayout;
        bar->setContentsMargins(6, 0, 0, 0);
        auto *logo = new QLabel;
        logo->setPixmap(console::brand(18));
        bar->addWidget(logo);
        bar->addWidget(new QLabel(windowTitle()), 1);
        auto *dismiss = new QToolButton;
        dismiss->setObjectName("btnMenu_Close");
        dismiss->setText(QString(QChar(0x00d7)));
        dismiss->setFixedSize(32, 32);
        dismiss->setStyleSheet("QToolButton{font-size:20px;padding:0;border:0;background:transparent}"
                               "QToolButton:hover{background:#be3941;color:white}");
        dismiss->setAccessibleName(ui::text("关闭"));
        dismiss->setToolTip(dismiss->accessibleName());
        connect(dismiss, &QToolButton::clicked, this, &QWidget::close);
        bar->addWidget(dismiss);
        layout->addLayout(bar);
        auto *picture = new Picture;
        layout->addWidget(picture, 1);
        auto *overlay = new QGridLayout(picture);
        overlay->setContentsMargins(0, 0, 0, 0);
        overlay->addWidget(new QSizeGrip(this), 0, 0, Qt::AlignBottom | Qt::AlignRight);
        auto *channel = new media::Channel(this);
        channel->setObjectName("mapPreviewChannel");
        connect(channel, &media::Channel::frame, picture, [picture](const QImage &image) {
            picture->frame = image;
            picture->update();
        });
        connect(channel, &media::Channel::status, picture, [picture](const QString &text, bool warning) {
            if (warning) {
                picture->message = ui::text(text);
                picture->update();
            }
        });
        connect(channel, &media::Channel::ended, picture, [picture](bool) {
            if (!picture->frame.isNull()) {
                picture->frame = {};
                picture->message = ui::english() ? "Preview ended" : "预览已结束";
                picture->update();
            }
        });
        connect(this, &QDialog::finished, channel, [channel] {
            channel->stop();
            channel->waitForStop(500);
        });
        channel->start(source, media::tool("ffmpeg"));
    }

  protected:
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && event->position().y() < 32 && windowHandle() &&
            windowHandle()->startSystemMove())
            return;
        QDialog::mousePressEvent(event);
    }
};

bool login(QWidget *owner, media::Source &source, const QString &ip) {
    QDialog dialog(owner);
    dialog.setObjectName("mapPreviewLogin");
    dialog.setWindowTitle(title() + " · " + ip);
    QFormLayout form(&dialog);
    QLineEdit user, password;
    user.setMaxLength(255);
    password.setMaxLength(4096);
    password.setEchoMode(QLineEdit::Password);
    form.addRow(ui::text("登录账号"), &user);
    form.addRow(ui::text("登录密码"), &password);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form.addRow(&buttons);
    auto validate = [&] {
        buttons.button(QDialogButtonBox::Ok)
            ->setEnabled(!password.text().isEmpty() &&
                         source.withCredentials(user.text(), password.text()).valid());
    };
    QObject::connect(&user, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(&password, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    validate();
    if (dialog.exec() != QDialog::Accepted || password.text().isEmpty())
        return false;
    source = source.withCredentials(user.text(), password.text());
    return source.valid() && source.matchesIPv4(ip);
}
} // namespace

void showPreview(QWidget *owner, Store &store, Profile profile) {
    const auto authorized = [who = store.operatorName, session = QPointer<Store>(&store)] {
        return session && who == session->operatorName && Operators::allowed(session->permissions, 0) &&
               Operators::allowed(session->permissions, 6);
    };
    const auto current = [authorized, profile, &store] {
        if (!authorized())
            return false;
        const auto records = store.profiles();
        return std::any_of(records.begin(), records.end(), [&](const Profile &p) {
            return p.id == profile.id && p.enabled && p.toJson() == profile.toJson();
        });
    };
    if (!profile.id || !profile.enabled || !profile.validate().isEmpty() || !current())
        return;
    const auto plan = Access::from(store, profile);
    const int mode = QSettings().value("desktop/stream", 0).toInt();
    const bool sub = mode == 2 || (mode != 1 && plan.sub);
    media::Source source;
    source.location = sub ? profile.sub : profile.main;
    const auto protocol = QUrl(source.location, QUrl::StrictMode).scheme();
    if (protocol == "http" || protocol == "https")
        source.mode = media::Source::Http;
    else if (QSettings().value("video/transport", "TCP").toString() == "UDP")
        source.mode = media::Source::Udp;
    if (!source.valid() || !source.matchesIPv4(profile.ip)) {
        console::information(owner, title(), ui::english() ? "Select a saved stream on this device."
                                                         : "请先在设备档案中填写本机对应的码流地址。");
        return;
    }
    if (source.mode != media::Source::Http && plan.shared && plan.needsLogin()) {
        if (!login(owner, source, profile.ip) || !current())
            return;
        const auto fresh = Access::from(store, profile);
        if (!fresh.shared || !fresh.needsLogin())
            return;
    }
    source.hardware = media::selectedDecoder();
    source.directPreview = QSettings().value("video/directPreview", false).toBool();
    auto *preview = new Preview(owner, source);
    QObject::connect(&store, &Store::devicesChanged, preview, [preview, current] {
        if (!current())
            preview->close();
    });
    // Login and rights changes have no signal. Poll the in-memory session only, never the database.
    auto *guard = new QTimer(preview);
    QObject::connect(guard, &QTimer::timeout, preview, [preview, authorized] {
        if (!authorized())
            preview->close();
    });
    guard->start(200);
    preview->show();
}
} // namespace maps
#endif
