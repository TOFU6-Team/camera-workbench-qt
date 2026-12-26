#pragma once
#include <QDialog>
#include <QImage>
#include <QList>
#include <functional>

namespace lab {
// A tool only receives a bounded copy of a local image and a value in [0,255].
// Compiled extensions run in-process. Only build code reviewed by your team.
struct Tool {
    QString title;
    QString parameter;
    int initial;
    std::function<QImage(const QImage &, int)> process;
};
struct Entry {
    QString id;
    Tool tool;
};
QList<Entry> tools();
class FrameLab final : public QDialog {
  public:
    explicit FrameLab(QWidget *parent = nullptr);
};
} // namespace lab
