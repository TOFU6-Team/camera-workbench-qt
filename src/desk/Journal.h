#pragma once
#include <QtWidgets>
#include "Store.h"

class Journal : public QWidget {
    Q_OBJECT
  public:
    Journal(Store &s, bool logs, QWidget *parent = nullptr, bool loadNow = true);
    void refresh();
    static QString csv(QString s);
    void showAlarm(qint64 id = 0);
    void showStatistics();
    void bindHistory(class TofuPage *device, std::function<int(const QString &, int)> resolve);
    bool saveCsv(const QString &file);

  private:
    Store &store;
    bool logs;
    int page = 0;
    QDateEdit *from, *until;
    QCheckBox *fromEnabled = nullptr, *untilEnabled = nullptr;
    QLineEdit *source;
    QComboBox *category;
    QComboBox *channel, *logType = nullptr;
    QCheckBox *useChannel = nullptr, *useType = nullptr;
    struct LogFilter {
        QDate start, end;
        QString type;
    };
    LogFilter applied;
    LogFilter editedFilter() const;
    bool pendingFilter() const;
    void submitQuery();
    void updateLogActions();
    QList<QPushButton *> logActions, pageNumbers;
    QLabel *pendingNotice = nullptr;
    QCheckBox *compare = nullptr;
    int selectedChannel() const;
    bool comparing() const;
    QTableWidget *rows;
    QLabel *summary, *position;
    QPushButton *prev, *next, *first, *last, *jump, *ack = nullptr;
    QSpinBox *destination;
    QPlainTextEdit *detail = nullptr;
    QTimer *timer;
    class Histogram *chart = nullptr;
    QWidget *statisticsTools = nullptr, *statisticsBar = nullptr;
    QPushButton *readDevice = nullptr;
    QPushButton *searchButton = nullptr;
    QPointer<TofuPage> historyDevice;
    void updateDashboardActions(bool allowPair = true);
    void viewDeviceHistory();
    QPushButton *deleteStats = nullptr, *clearStats = nullptr;
    QPushButton *csvButton = nullptr;
    void showEvent();
    void exportData();
    void printLogs(bool pdf);
    QSqlQuery hourly(bool report);
    void outputStatistics(int mode);
    void deleteStatistics(bool all);
    void deleteLogs(bool filtered);
    void deleteLogRange(bool all);
    bool validRange() const;
    QSqlQuery query(bool all, bool countOnly = false, qint64 newerThan = 0);
};
