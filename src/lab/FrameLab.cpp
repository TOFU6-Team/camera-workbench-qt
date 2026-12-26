#include "FrameLab.h"
#include "desk/Language.h"
#include <QtWidgets>

namespace lab {
#include "catalog.inc"
namespace {
QString label(const char *zh, const char *en) {
    return ui::english() ? QString::fromUtf8(en) : QString::fromUtf8(zh);
}

QImage pattern() {
    QImage image(800, 450, QImage::Format_RGB32);
    QPainter p(&image);
    QLinearGradient gradient(0, 0, 800, 0);
    gradient.setColorAt(0, QColor("#172536"));
    gradient.setColorAt(1, Qt::white);
    p.fillRect(image.rect(), gradient);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#13b5ac"));
    p.drawEllipse(QPoint(235, 225), 127, 127);
    p.setBrush(Qt::white);
    p.drawEllipse(QPoint(235, 225), 55, 55);
    for (int i = 0; i < 14; ++i)
        p.fillRect(432 + i * 19, 118, 11, 214, i % 2 ? Qt::black : Qt::white);
    return image;
}
class Canvas final : public QWidget {
  public:
    QImage image;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#121922"));
        if (image.isNull())
            return;
        QRect dest(QPoint(), image.size().scaled(size(), Qt::KeepAspectRatio));
        dest.moveCenter(rect().center());
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(dest, image);
    }
};
} // namespace

FrameLab::FrameLab(QWidget *parent) : QDialog(parent) {
    setObjectName("frameLab");
    setWindowTitle(label("图像扩展调试", "Frame extension lab"));
    resize(1000, 510);
    auto *layout = new QVBoxLayout(this);
    auto *bar = new QHBoxLayout;
    auto *open = new QPushButton(label("打开图片", "Open image"));
    auto *sample = new QPushButton(label("测试图", "Test pattern"));
    auto *tool = new QComboBox;
    auto *parameter = new QLabel;
    auto *value = new QSpinBox;
    auto *run = new QPushButton(label("运行", "Run"));
    auto *save = new QPushButton(label("导出 PNG", "Export PNG"));
    tool->setObjectName("labTool");
    value->setObjectName("labValue");
    run->setObjectName("labRun");
    save->setObjectName("labSave");
    value->setRange(0, 255);
    const auto list = tools();
    for (const auto &entry : list)
        tool->addItem(entry.tool.title, entry.id);
    for (auto *w : QList<QWidget *>{open, sample, tool, parameter, value, run, save})
        bar->addWidget(w);
    layout->addLayout(bar);
    auto *pair = new QGridLayout;
    auto *input = new Canvas, *output = new Canvas;
    pair->addWidget(new QLabel(label("输入图片", "Input")), 0, 0);
    pair->addWidget(new QLabel(label("处理结果", "Output")), 0, 1);
    pair->addWidget(input, 1, 0);
    pair->addWidget(output, 1, 1);
    pair->setRowStretch(1, 1);
    pair->setColumnStretch(0, 1);
    pair->setColumnStretch(1, 1);
    layout->addLayout(pair, 1);
    auto *status = new QLabel;
    status->setObjectName("labStatus");
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);
    layout->addWidget(new QLabel(label("本机调试 · 输入最长边限制为 1280 像素 · 结果不会写入设备",
                                       "Local preview · Up to 1280 pixels · No device writes")));
    auto clear = [=] {
        output->image = {};
        output->update();
        save->setEnabled(false);
        status->setText(label("参数已变更，请点击运行", "Settings changed. Click Run."));
    };
    connect(value, &QSpinBox::valueChanged, this, clear);
    auto select = [=](int index) {
        clear();
        if (index < 0)
            return;
        parameter->setText(list[index].tool.parameter);
        value->setValue(list[index].tool.initial);
    };
    connect(tool, &QComboBox::currentIndexChanged, this, select);
    connect(run, &QPushButton::clicked, this, [=] {
        clear();
        if (tool->currentIndex() < 0)
            return;
        const auto &entry = list[tool->currentIndex()];
        QElapsedTimer timer;
        timer.start();
        try {
            output->image = entry.tool.process(input->image.copy(), value->value());
        } catch (...) {
            output->image = {};
        }
        if (output->image.isNull()) {
            status->setText(label("扩展执行失败或返回了空图", "Tool failed or returned an empty image"));
            return;
        }
        status->setText(QString("%1   ·   %2 × %3   ·   %4 ms").arg(entry.id)
                            .arg(output->image.width()).arg(output->image.height())
                            .arg(timer.nsecsElapsed() / 1e6, 0, 'f', 2));
        save->setEnabled(true);
        output->update();
    });
    connect(sample, &QPushButton::clicked, this, [=] {
        input->image = pattern();
        input->update();
        run->click();
    });
    connect(open, &QPushButton::clicked, this, [=] {
        const auto file = QFileDialog::getOpenFileName(this, open->text(), {}, "PNG / JPEG (*.png *.jpg *.jpeg)");
        if (file.isEmpty())
            return;
        QImageReader reader(file);
        reader.setAutoTransform(true);
        auto size = reader.size();
        if (size.isEmpty() || qint64(size.width()) * size.height() > 64000000) {
            QMessageBox::warning(this, open->text(), label("图片无效或超过 6400 万像素", "Invalid image or over 64 MP"));
            return;
        }
        if (qMax(size.width(), size.height()) > 1280)
            reader.setScaledSize(size.scaled(1280, 1280, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
        const auto image = reader.read();
        if (image.isNull()) {
            QMessageBox::warning(this, open->text(), reader.errorString());
            return;
        }
        input->image = image;
        input->update();
        run->click();
    });
    connect(save, &QPushButton::clicked, this, [=] {
        const auto file = QFileDialog::getSaveFileName(this, save->text(), "result.png", "PNG (*.png)");
        if (file.isEmpty())
            return;
        QSaveFile target(file);
        if (!target.open(QIODevice::WriteOnly) || !output->image.save(&target, "PNG") || !target.commit())
            QMessageBox::warning(this, save->text(), label("图片保存失败", "Failed to save image"));
    });
    select(tool->currentIndex());
    run->setEnabled(!list.isEmpty());
    sample->click();
    if (list.isEmpty())
        status->setText(label("未配置图像扩展", "No frame tools configured"));
}
} // namespace lab
