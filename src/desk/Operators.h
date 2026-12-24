#pragma once
#include "Store.h"
#include "CredentialStore.h"
#include <QtWidgets>
class Operators final : public QWidget {
    Q_OBJECT
  public:
    explicit Operators(Store &store);
    using KeyStore = std::function<bool(vault::Action, const QString &, QString &, QString &)>;
    static bool login(Store &store, KeyStore credentials = {});
    static bool confirmExit(Store &store, QWidget *parent);
    static void invalidateLogin(Store &store);
    static bool authenticate(Store &store, const QString &name, const QString &password);
    static bool allowed(int mask, int page);
    static int landing(int mask);

  private:
    Store &s;
    QTableWidget *table;
    QLineEdit *name, *password, *repeat, *remarks;
    QCheckBox *admin;
    QList<QCheckBox *> rights;
    QLabel *status;
    QPushButton *remove;
    qint64 id = 0;
    void reload();
    void showRow(int row);
    void save();
    void erase(bool all);
    void output(int mode);
    void importList();
};
