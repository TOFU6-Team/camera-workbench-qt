#pragma once
#include "Stream.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QtWidgets>
#include <algorithm>

namespace tofu {
// A temporary crop of the JPEG before any labels or tracking graphics are drawn.
class PressImage final : public QLabel {
    QTimer delay{this}, expiry{this};
    QFutureWatcher<QImage> crop;
    QPoint focus;
    QImage current;
    Frame source;
    bool decoding = false;
    quint64 revision = 0, decodingRevision = 0;

    QRect bounds() const {
        const auto size = source.size;
        const auto side = std::min({512, size.width(), size.height()});
        return QRect(qBound(0, focus.x() - side / 2, size.width() - side),
                     qBound(0, focus.y() - side / 2, size.height() - side), side, side);
    }
    void render() {
        if (!expiry.isActive() || current.isNull() || source.size.isEmpty())
            return;
        const auto region = bounds();
        if (current.size() == source.size) {
            setPixmap(QPixmap::fromImage(current.copy(region)));
            return;
        }
        // Show a matching crop immediately, then replace it with native pixels.
        const auto scale = QTransform::fromScale(double(current.width()) / source.size.width(),
                                                  double(current.height()) / source.size.height());
        setPixmap(QPixmap::fromImage(current.copy(scale.mapRect(region))));
        if (decoding || (source.jpeg.isEmpty() && source.path.isEmpty()))
            return;
        decoding = true;
        decodingRevision = revision;
        crop.setFuture(QtConcurrent::run([region, bytes = source.jpeg, path = source.path, size = source.size] {
            QBuffer input;
            QImageReader reader;
            if (path.isEmpty()) {
                input.setData(bytes);
                input.open(QIODevice::ReadOnly);
                reader.setDevice(&input);
            } else {
                const QFileInfo file(path);
                if (!file.isFile() || file.isSymLink())
                    return QImage{};
                reader.setFileName(path);
            }
            reader.setFormat("jpeg");
            if (reader.size() != size)
                return QImage{};
            reader.setClipRect(region);
            return reader.read();
        }));
    }

  public:
    explicit PressImage(QWidget *viewport) : QLabel(viewport) {
        setObjectName("tofuPressImage");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setScaledContents(true);
        setStyleSheet("QLabel#tofuPressImage {background:#11161c;border:2px solid #ddd;}");
        delay.setSingleShot(true);
        delay.setInterval(300);
        expiry.setObjectName("tofuPressExpiry");
        expiry.setSingleShot(true);
        expiry.setInterval(10000);
        connect(&expiry, &QTimer::timeout, this, &PressImage::dismiss);
        connect(&delay, &QTimer::timeout, this, [this] {
            if (current.isNull() || !QRect(QPoint(), source.size).contains(focus))
                return;
            expiry.start();
            place();
            render();
            show();
            raise();
        });
        connect(&crop, &QFutureWatcher<QImage>::finished, this, [this] {
            decoding = false;
            if (!expiry.isActive())
                return;
            if (revision != decodingRevision) {
                render();
                return;
            }
            if (!crop.result().isNull())
                setPixmap(QPixmap::fromImage(crop.result()));
        });
        hide();
    }
    void place() {
        const QSize area = parentWidget()->size();
        const int side = std::min({260, area.height() / 2, area.width() / 2});
#ifdef Q_OS_WIN
        const int left = area.width() - side;
#else
        const int left = (area.width() - side) / 2;
#endif
        setGeometry(left, area.height() - side, side, side);
    }
    void select(const QPoint &pixel) {
        dismiss();
        focus = pixel;
        delay.start();
    }
    void updateFrame(const Frame &frame, const QImage &preview) {
        ++revision;
        source = frame;
        current = preview;
        if (preview.isNull())
            dismiss();
        else if (expiry.isActive())
            render();
    }
    void dismiss() {
        ++revision;
        delay.stop();
        expiry.stop();
        hide();
        clear();
    }
};
} // namespace tofu
