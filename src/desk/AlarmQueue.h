#pragma once
#include <QtWidgets>

// Only images waiting for display pass through this queue. Logging, recording
// and the original JPEG file are handled independently by Workbench.
class AlarmQueue final : public QObject {
    Q_OBJECT
  public:
    AlarmQueue(QTableWidget *list, QWidget *owner);
    void append(const QString &message, qint64 event, int channel, const QString &source, QImage image);
    void cancelPending();
    void showLatest();
#ifdef Q_OS_WIN
    void showChannel(int channel);
#endif
    void activate(int row, int column);

  signals:
    void prepend(const QString &message);
    void openEvent(int row);

  private:
    struct Alert {
        QString message;
        qint64 event;
        int channel;
        QString source;
        QImage image;
        QDateTime time;
    };
    QTableWidget *list;
    QQueue<Alert> pending;
    QTimer dispatch;
    QCache<quint64, QImage> cache{32 * 1024}; // KiB
    quint64 serial = 0;
    bool following = false;
    QDialog *window;
    QLabel *caption;
    class AlarmCanvas *canvas;
    bool eventFilter(QObject *source, QEvent *event) override;
    void present(const Alert &alert);
    void display(int row);
};
