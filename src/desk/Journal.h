#pragma once
#include <QtWidgets>
#include "Store.h"

class Journal : public QWidget {
    Q_OBJECT
  public:
    Journal(Store &s, bool logs, QWidget *parent = nullptr);
    void refresh();
    static QString csv(QString s);
    void showAlarm();

  private:
    Store &store;
    bool logs;
    int page = 0;
    QDateEdit *from, *until;
    QLineEdit *source;
    QComboBox *category;
    QTableWidget *rows;
    QLabel *summary, *position;
    QPushButton *prev, *next;
    QPlainTextEdit *detail = nullptr;
    QTimer *timer;
    class Histogram *chart = nullptr;
    void showEvent();
    void exportData();
    QSqlQuery query(bool all);
};
