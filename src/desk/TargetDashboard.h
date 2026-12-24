#pragma once

#include <QWidget>
#include <array>

namespace desk {
class TargetDashboard final : public QWidget {
    Q_OBJECT
  public:
    struct Series {
        QString label;
        std::array<qint64, 24> hours{};
        bool received = false;
    };
    struct Data {
        Series query, comparison;
        std::array<qint64, 4> classes{};
        void setRange(const QString &from, const QString &until, bool compare);
        void add(int hour, int id, qint64 count, bool comparisonDay);
    };
    explicit TargetDashboard(QWidget *parent = nullptr);
    static bool enabled();
    static QImage report(const Data &data);
    void display(const Data &data);
    const Data &data() const { return stats; }

  protected:
    void paintEvent(QPaintEvent *) override;
    bool event(QEvent *event) override;

  private:
    Data stats;
    std::array<QString, 4> names;
    QRectF trend;
};
} // namespace desk
