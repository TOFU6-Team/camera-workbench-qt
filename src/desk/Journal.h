#pragma once
#include <QtWidgets>
#include "Store.h"

class Journal : public QWidget {
    Q_OBJECT
  public:
    Journal(Store &s, bool logs, QWidget *parent = nullptr);
    void refresh();
    static QString csv(QString s);
    void showAlarm(qint64 id = 0);
    bool saveCsv(const QString &file);

  private:
    Store &store;
    bool logs;
    int page = 0;
    QDateEdit *from, *until;
    QCheckBox *fromEnabled = nullptr, *untilEnabled = nullptr;
    QLineEdit *source;
    QComboBox *category;
    QTableWidget *rows;
    QLabel *summary, *position;
    QPushButton *prev, *next, *first, *last, *jump, *ack = nullptr;
    QSpinBox *destination;
    QPlainTextEdit *detail = nullptr;
    QTimer *timer;
    class Histogram *chart = nullptr;
    void showEvent();
    void exportData();
    void printLogs(bool pdf);
    void deleteLogs(bool filtered);
    bool validRange() const;
    QSqlQuery query(bool all, bool countOnly = false, qint64 newerThan = 0);
};
