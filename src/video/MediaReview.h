#pragma once

#include "VideoChannel.h"
#include <QHash>
#ifdef Q_OS_WIN
#include <QDate>
#include <QStringList>
#include <QTableWidgetItem>
#endif
#include <QWidget>
#include <functional>

class QBoxLayout;
class QCheckBox;
class QComboBox;
class QDateEdit;
class QLabel;
class QPushButton;
class QSlider;
class QTableWidget;

namespace media {
class SoundButton;

class Review final : public QWidget {
    Q_OBJECT
  public:
    explicit Review(QWidget *parent = nullptr);
    void setFolder(const QString &directory, bool configured = false);
    void setTool(const QString &path) { preferred = path; }
    QImage previewFrame() const { return current; }
    void setImagesEnabled(bool on);
    void refresh();
    void stop();
    void clearMedia();
    std::function<bool(const QString &)> recording;

  signals:
    void showStatistics();
    void userAction(const QString &detail, int channel);

  private:
    void open(const QString &path);
    void play(qint64 ms, bool singleFrame = false);
    bool playing() const { return channel.active() && !channel.source().singleFrame; }
    void setNotice(const QString &message);
    void updateFolderLabel();
    void pause();
    void changeRow(int increment);
    void updateTime();
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void draw(const QImage &image);
    bool photosOnly() const;
    void syncMediaActions();
    QStringList checkedFiles(bool all = false) const;
    QString mediaType() const;
    bool stillSelected(quint64 revision, const QStringList &paths, bool all = false);
    void report(bool print);
    void moveToBin(bool all);
    void restore();

    Channel channel;
    SoundButton *sound;
    QProcess probe;
    QTimer slides;
    struct ListedFile {
        QString canonical;
        qint64 size, modified;
        bool alarm, bulk;
        bool unchanged(const QString &path) const;
    };
    QHash<QString, ListedFile> listedFiles;
    void filtersChanged();
    bool pendingSearch() const;
#ifdef Q_OS_WIN
    struct Criteria {
        int type = 0, channel = 0;
        QDate start, end;
        bool dated = false;
    };
    struct PlaybackView {
        Criteria edited, applied;
        QList<QTableWidgetItem> rows;
        QHash<QString, ListedFile> metadata;
        QString count;
    };
    // Local video and image playback retain independent last searches in TVMS.
    QHash<int, PlaybackView> savedViews;
    Criteria applied;
    QStringList queriedDirectories;
    int selectedType = 0;
    Criteria criteria() const;
    bool invalidateChangedDirectories(const QStringList &directories);
    void rememberView();
    void selectView(int page);
#endif
    quint64 queryRevision = 0;
    QList<QPair<QString, QString>> moved;
    QString folder, preferred, location, fullNotice;
    QImage current;
    qint64 duration = 0, position = 0;
    bool video = false, exporting = false, configuredFolders = false;
    QString defaultFolder;
    QBoxLayout *controls;
    QWidget *rail;
    QLabel *path, *surface, *notice, *clock, *end, *total;
    QTableWidget *files;
    QDateEdit *day, *until;
    QCheckBox *byDay;
    QComboBox *kind, *rate, *channelNumber;
    QPushButton *toggle, *save, *pdf, *print, *remove, *clearList, *prev, *next;
    QSlider *progress, *speed;
    QLabel *speedLabel;
};
} // namespace media
