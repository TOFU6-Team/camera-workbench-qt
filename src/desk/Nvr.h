#pragma once
#include "Store.h"
#include <QDialog>

struct NvrRequest {
    int vendor = 0, port = 554, channel = 1, stream = 1;
    QString ip;
    bool replay = false;
    QDateTime from, to;
    QString address() const;
};

class Nvr final : public QDialog {
    Q_OBJECT
  public:
    explicit Nvr(const QList<Profile> &profiles, QWidget *parent = nullptr);
    ~Nvr() override;

  private:
    struct Ui;
    std::unique_ptr<Ui> ui;
};
