#include "desk/Language.h"
#include "LocalAIPage.h"
#include "Inference.h"
#include "tofu/TofuPage.h"
#include "video/VideoPage.h"
#include <QtWidgets>

namespace {
class Preview final : public QWidget {
  public:
    ai::Result frame;
    QLabel *notice = new QLabel(this);
    Preview() {
        setMinimumSize(310, 180);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        notice->setObjectName("aiFrameNotice");
        notice->setTextFormat(Qt::PlainText);
        notice->setWordWrap(true);
        notice->setAlignment(Qt::AlignCenter);
        notice->setAttribute(Qt::WA_TransparentForMouseEvents);
        notice->setStyleSheet("QLabel#aiFrameNotice {background:#573a12;color:#ffe6ad;"
                              "padding:5px;font-weight:600;border-bottom:1px solid #c29443}");
        notice->hide();
        auto *banner = new QVBoxLayout(this);
        banner->setContentsMargins(0, 0, 0, 0);
        banner->addWidget(notice);
        banner->addStretch();
    }

    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#101f2b"));
        p.setRenderHint(QPainter::Antialiasing);
        if (frame.image.isNull()) {
            p.setPen(QColor("#b1c9d6"));
            p.drawText(rect(), Qt::AlignCenter,
                       ui::text("本地推理预览\n加载模型后，在这里查看送检画面与检测框"));
            return;
        }
        QRectF target(QPointF(), frame.image.size().scaled(size(), Qt::KeepAspectRatio));
        target.moveCenter(QRectF(rect()).center());
        p.drawImage(target, frame.image);
        p.setClipRect(target);
        QTransform t;
        t.translate(target.left(), target.top());
        t.scale(target.width() / frame.image.width(), target.height() / frame.image.height());
        QList<QRectF> badges;
        for (const auto &d : frame.detections) {
            auto polygon = t.map(d.points);
            QColor color = QColor::fromHsv((quint64(d.classId) * 47 + 164) % 360, 165, 246);
            p.setPen(QPen(color, 2));
            p.drawPolygon(polygon);
            auto label =
                p.fontMetrics().elidedText(QString("%1  %2%").arg(d.label).arg(qRound(d.score * 100)),
                                           Qt::ElideRight, qMin(260, qMax(1, int(target.width()) - 12)));
            QRectF badge(0, 0, p.fontMetrics().horizontalAdvance(label) + 12, p.fontMetrics().height() + 6);
            const auto corner = polygon.boundingRect().topLeft();
            badge.moveTo(
                qMax(target.x(), qMin(corner.x(), target.right() - badge.width())),
                qMax(target.y(), qMin(corner.y() - badge.height(), target.bottom() - badge.height())));
            // Keep both labels legible when two classifiers disagree about the same object.
            auto freeSpace = [&](const QRectF &candidate) {
                if (!target.contains(candidate))
                    return false;
                for (const auto &previous : badges)
                    if (candidate.intersects(previous))
                        return false;
                return true;
            };
            if (!freeSpace(badge)) {
                for (int step : {-1, 1, -2, 2}) {
                    auto next = badge.translated(0, step * (badge.height() + 2));
                    if (freeSpace(next)) {
                        badge = next;
                        break;
                    }
                }
            }
            badges.append(badge);
            p.fillRect(badge, QColor(8, 23, 32, 225));
            p.setPen(color);
            p.drawText(badge, Qt::AlignCenter, label);
        }
    }
};

#ifdef Q_OS_WIN
QString portablePython() {
    const QDir bin(QCoreApplication::applicationDirPath());
    if (bin.dirName().compare("01_Windows", Qt::CaseInsensitive) != 0)
        return {};
    const auto path = QDir::cleanPath(bin.filePath("../03_Resources/Python312/python.exe"));
    return QFileInfo(path).isExecutable() ? path : QString();
}
#endif

QString defaultPython() {
#ifdef Q_OS_WIN
    const QString relative = ".venv/Scripts/python.exe";
    const QString command = "python";
#else
    const QString relative = ".venv/bin/python";
    const QString command = "python3";
#endif
    const QDir bin(QCoreApplication::applicationDirPath());
#ifdef Q_OS_WIN
    const auto embedded = portablePython();
    if (!embedded.isEmpty())
        return embedded;
#endif
#ifdef Q_OS_MACOS
    const auto embedded = QDir::cleanPath(bin.filePath("../Resources/runtime/bin/python3"));
    if (QFileInfo(embedded).isExecutable())
        return embedded;
#endif
    const auto path = QDir::cleanPath(bin.filePath("../../" + relative));
    if (QFileInfo(path).isExecutable())
        return path; // Preserve the virtual environment symlink.
    const auto found = QStandardPaths::findExecutable(command);
    return found.isEmpty() ? command : found;
}
QString restoredPython(const QString &saved) {
#ifdef Q_OS_WIN
    // A copied portable folder can leave the previous interpreter in QSettings.
    // Never replace an existing interpreter or an unrelated custom environment.
    if (QDir::fromNativeSeparators(saved).endsWith("/03_Resources/Python312/python.exe",
                                                  Qt::CaseInsensitive) &&
        !QFileInfo::exists(saved)) {
        const auto current = portablePython();
        if (!current.isEmpty())
            return current;
    }
#endif
    return saved;
}
QString absolute(const QLineEdit *edit) {
    const QString path = edit->text().trimmed();
    return path.isEmpty() ? QString() : QFileInfo(path).absoluteFilePath();
}

QByteArray labelFile(const QString &path) {
    QFile f(path);
    constexpr qint64 limit = 256 * 1024;
    if (!f.open(QIODevice::ReadOnly))
        return {};
    auto bytes = f.read(limit + 1);
    if (f.error() != QFileDevice::NoError || bytes.size() > limit)
        return {};
    return bytes.isNull() ? QByteArray("") : bytes;
}

QString labelDigest(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString scriptDigest(const QString &path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        return {};
    return QString::fromLatin1(hash.result().toHex());
}

QString stamp(const QFileInfo &file) {
    return file.canonicalFilePath() + "|" + QString::number(file.size()) + "|" +
           QString::number(file.lastModified().toMSecsSinceEpoch());
}
} // namespace

struct LocalAIPage::Impl {
    LocalAIPage *q;
    VideoPage *video;
    TofuPage *tofu;
    ai::Inference worker;
    QTimer sampling, freshness;
    Preview *preview = new Preview;
    QWidget *settings = new QWidget;
    QComboBox *source = new QComboBox, *backend = new QComboBox, *task = new QComboBox,
              *device = new QComboBox;
    QSpinBox *size = new QSpinBox, *fps = new QSpinBox;
    QDoubleSpinBox *confidence = new QDoubleSpinBox, *iou = new QDoubleSpinBox;
    QLineEdit *model, *plugin, *labels, *python, *picture, *version = new QLineEdit;
    QTableWidget *table = new QTableWidget(0, 3);
    QLabel *status = new QLabel, *summary = new QLabel;
    QPushButton *start = new QPushButton("加载并运行"), *halt = new QPushButton("停止并卸载"),
                *pause = new QPushButton("暂停取帧"), *save = new QPushButton("导出结果 JSON…");
    QPushButton *details = new QPushButton(ui::text("类别与版本…"));
    QJsonObject config, result, info;
    QString modelStamp, labelsStamp, scriptStamp, torchDemo;
    std::unique_ptr<QTemporaryDir> numpyFiles;
    QPushButton *custom;
    QAction *restore;
    bool threePreset = false;
    QImage still;
    qint64 previous = 0;
    QString pendingSource, timestamp;
    bool paused = false;
    quint64 sourceEpoch = 0, submittedEpoch = 0;
    QPushButton *demo, *three;
    int accepted = 0;
    // Keep the image's original age separate from inference latency. A new input
    // can be in flight while the previous result is still on screen.
    struct FrameTime {
        QElapsedTimer submitted;
        qint64 receivedAge = -1;
        bool history = false;
    } pendingTime, displayedTime;

    Impl(LocalAIPage *page, VideoPage *v, TofuPage *t) : q(page), video(v), tofu(t) {
        auto *root = new QHBoxLayout(page);
        root->setContentsMargins(6, 4, 6, 4);
        root->setSpacing(16);
        auto *left = new QVBoxLayout;
        auto *right = new QVBoxLayout;
        left->setSpacing(7);
        right->setSpacing(6);
        root->addLayout(left, 5);
        root->addLayout(right, 3);
        auto *bar = new QHBoxLayout;
        bar->addWidget(new QLabel("画面来源"));
        source->setObjectName("aiSource");
        source->addItems({"本地图片", "48M 当前预览", "本地回放画面"});
        for (int i = 1; i <= VideoPage::ChannelCount; ++i)
            source->addItem(ui::text("视频监控  ·  CH %1").arg(i, 2, 10, QChar('0')));
        source->setCurrentIndex(1);
        bar->addWidget(source, 1);
        fps->setRange(1, 30);
        fps->setValue(5);
        fps->setSuffix(" 帧/秒");
        fps->setToolTip("最高取样频率。模型忙时不排队，空闲后取最新预览帧。");
        bar->addWidget(new QLabel("上限"));
        bar->addWidget(fps);
        bar->addWidget(pause);
        left->addLayout(bar);
        auto *fileRow = new QWidget;
        auto *fileLayout = new QHBoxLayout(fileRow);
        fileLayout->setContentsMargins(0, 0, 0, 0);
        picture = new QLineEdit;
        picture->setObjectName("aiPicture");
        picture->setPlaceholderText("图片路径");
        auto *choose = new QPushButton("选择图片…");
        fileLayout->addWidget(picture, 1);
        fileLayout->addWidget(choose);
        left->addWidget(fileRow);
        QObject::connect(choose, &QPushButton::clicked, q, [this] {
            const auto path =
                QFileDialog::getOpenFileName(q, "选择图片", {}, "图片 (*.jpg *.jpeg *.png *.bmp)");
            if (!path.isEmpty())
                picture->setText(path);
        });
        QObject::connect(source, &QComboBox::currentIndexChanged, q, [this, fileRow](int i) {
            fileRow->setVisible(i == 0);
            fps->setEnabled(i != 0);
            pause->setVisible(i != 0);
            reset();
        });
        fileRow->hide();
        left->addWidget(preview, 4);
        summary->setTextFormat(Qt::PlainText);
        summary->setWordWrap(true);
        left->addWidget(summary);
        table->setHorizontalHeaderLabels({"类别 ID", "本地类别", "置信度"});
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table->verticalHeader()->hide();
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setAlternatingRowColors(true);
        table->setMinimumHeight(108);
        left->addWidget(table, 1);
        auto *foot = new QHBoxLayout;
        foot->addWidget(new QLabel("只显示本机预测，不触发设备告警"));
        foot->addStretch();
        save->setObjectName("aiSave");
        details->setObjectName("aiDetails");
        QObject::connect(details, &QPushButton::clicked, q, [this] { showDetails(); });
        foot->addWidget(details);
        foot->addWidget(save);
        left->addLayout(foot);
        settings->setMinimumWidth(330);
        auto *form = new QFormLayout(settings);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setContentsMargins(0, 0, 0, 0);
        form->setVerticalSpacing(5);
        right->addWidget(settings);
        backend->setObjectName("aiBackend");
        backend->addItem("Ultralytics  ·  PyTorch (.pt)", "ultralytics");
        backend->addItem("ONNX Runtime (.onnx)", "onnx");
        backend->addItem("自定义 PyTorch / Python", "custom");
        backend->addItem("NVIDIA TensorRT · YOLO (.engine)", "tensorrt");
        form->addRow("推理后端", backend);
        auto field = [this, form](QString title, QString id, QString hint, QString filter) {
            auto *line = new QLineEdit;
            line->setObjectName(id);
            line->setPlaceholderText(hint);
            auto *button = new QPushButton("选择…");
            auto *wrapper = new QWidget;
            auto *row = new QHBoxLayout(wrapper);
            row->setContentsMargins(0, 0, 0, 0);
            row->addWidget(line, 1);
            row->addWidget(button);
            form->addRow(title, wrapper);
            QObject::connect(button, &QPushButton::clicked, q, [this, line, filter, title] {
                auto path = QFileDialog::getOpenFileName(q, "选择" + title, {}, filter, nullptr,
                                                         QFileDialog::DontResolveSymlinks);
                if (!path.isEmpty())
                    line->setText(QDir::toNativeSeparators(path));
            });
            return line;
        };
        model = field("模型文件", "aiModel", "仅加载可信的本地文件",
                      "模型 (*.pt *.onnx *.engine *.pth *.ckpt *.safetensors);;全部文件 (*)");
        plugin = field("适配脚本", "aiPlugin", "仅自定义后端需要", "Python (*.py)");
        labels =
            field("类别表", "aiLabels", "可选，UTF-8 每行一个类别", "类别表 (*.txt *.names);;全部文件 (*)");
        version->setObjectName("aiVersion");
        version->setPlaceholderText("可选，例如训练批次或版本号");
        version->setMaxLength(100);
        form->addRow("版本备注", version);
        task->setObjectName("aiTask");
        task->addItem("目标检测  ·  矩形框", "detect");
        task->addItem("旋转检测  ·  OBB", "obb");
        form->addRow("任务", task);
        device->setObjectName("aiDevice");
        device->addItem("CPU", "cpu");
        device->addItem("Apple MPS", "mps");
        device->addItem("NVIDIA CUDA 0", "cuda:0");
        form->addRow("计算设备", device);
        size->setObjectName("aiSize");
        size->setRange(32, 4096);
        size->setSingleStep(32);
        size->setValue(640);
        size->setSuffix(" px");
        form->addRow("输入边长", size);
        for (auto *ctrl : {confidence, iou}) {
            ctrl->setRange(0.0, 1.0);
            ctrl->setSingleStep(0.05);
        }
        confidence->setValue(0.25);
        iou->setValue(0.45);
        confidence->setObjectName("aiConfidence");
        form->addRow("置信度", confidence);
        form->addRow("NMS IoU", iou);
        python = field("Python", "aiPython", "虚拟环境中的解释器", "全部文件 (*)");
        auto adjust = [this] {
            const bool adapter = backend->currentData() == "custom";
            plugin->parentWidget()->setEnabled(adapter);
            size->setSingleStep(adapter ? 1 : 32);
            size->setMinimum(adapter ? 1 : 32);
            if (backend->currentData() == "onnx")
                device->setCurrentIndex(0);
            if (backend->currentData() == "tensorrt")
                device->setCurrentIndex(device->findData("cuda:0"));
            device->setEnabled(backend->currentData() != "onnx" && backend->currentData() != "tensorrt");
        };
        QObject::connect(backend, &QComboBox::currentIndexChanged, q, adjust);
        QSettings saved;
        saved.beginGroup("localAI");
        python->setText(restoredPython(saved.value("python", defaultPython()).toString()));
        model->setText(saved.value("model").toString());
        plugin->setText(saved.value("plugin").toString());
        labels->setText(saved.value("labels").toString());
        version->setText(saved.value("version").toString());
        modelStamp = saved.value("stamp").toString();
        scriptStamp = saved.value("plugin_sha256").toString();
        backend->setCurrentIndex(qMax(0, backend->findData(saved.value("backend", "ultralytics"))));
        task->setCurrentIndex(qMax(0, task->findData(saved.value("task", "detect"))));
        device->setCurrentIndex(qMax(0, device->findData(saved.value("device", "cpu"))));
        size->setValue(saved.value("size", 640).toInt());
        fps->setValue(saved.value("fps", 5).toInt());
        confidence->setValue(saved.value("conf", 0.25).toDouble());
        iou->setValue(saved.value("iou", 0.45).toDouble());
        adjust();
        auto *warning =
            new QLabel("启动识别会调用本机 Python。模型和脚本可能执行代码，请只加载可信文件。");
        warning->setWordWrap(true);
        warning->setStyleSheet("color:#ffd891;background:#514b40;padding:6px;border-radius:5px");
        right->addWidget(warning);
        auto *buttons = new QHBoxLayout;
        start->setObjectName("aiStart");
        start->setProperty("primary", true);
        halt->setObjectName("aiStop");
        demo = new QPushButton("填入示例");
        demo->setObjectName("aiDemo");
#ifdef Q_OS_WIN
        if (!portablePython().isEmpty())
            demo->setText(ui::english() ? "NumPy sample" : "试用 NumPy 示例");
#endif
        QObject::connect(demo, &QPushButton::clicked, q, [this] {
#ifdef Q_OS_WIN
            // The portable runtime has NumPy and ONNX Runtime, but no PyTorch.
            const auto embedded = portablePython();
            if (!embedded.isEmpty()) {
                python->setText(embedded);
                loadNumpyDemo();
                return;
            }
#endif
            QDir dir(QDir::current().filePath("local/ai-demo"));
            if (!dir.exists("demo.pth") || !dir.exists("input.png"))
                dir = QDir(QCoreApplication::applicationDirPath() + "/../../local/ai-demo");
            if (!dir.exists("demo.pth") || !dir.exists("input.png"))
                return status->setText(
                    "先在项目目录使用推理环境运行 python adapters/example_custom.py --demo");
            reset();
            source->setCurrentIndex(0);
            picture->setText(dir.absoluteFilePath("input.png"));
            backend->setCurrentIndex(backend->findData("custom"));
            torchDemo = dir.absoluteFilePath("demo.pth");
            model->setText(torchDemo);
            plugin->setText(QCoreApplication::applicationDirPath() + "/adapters/example_custom.py");
            labels->clear();
            task->setCurrentIndex(0);
            device->setCurrentIndex(0);
            version->setText(ui::text("红色区域样例"));
            confidence->setValue(0.25);
            iou->setValue(0.45);
            size->setValue(640);
            status->setText("已填入固定卷积示例。点击加载并运行，检查是否框出红色区域。");
        });
        three = new QPushButton("三类模型");
        three->setObjectName("aiThree");
        three->setToolTip("填入本地人、无人机、鸟检测配置。默认组合的无人机最低置信度为 0.50。");
        QObject::connect(three, &QPushButton::clicked, q, [this] { loadThree(); });
        auto *presets = new QHBoxLayout;
        presets->addWidget(demo);
#ifdef Q_OS_MACOS
        if (QFileInfo(QCoreApplication::applicationDirPath() + "/../Resources/flight-eval/sample.jpg")
                .isFile()) {
            demo->setText("试用样图");
            QObject::disconnect(demo, &QPushButton::clicked, q, nullptr);
            QObject::connect(demo, &QPushButton::clicked, q, [this] {
                picture->clear();
                three->click();
            });
        }
#endif
        presets->addWidget(three);
        custom = new QPushButton(ui::english() ? "Custom" : "自研模型");
        custom->setObjectName("aiCustom");
        auto *menu = new QMenu(custom);
        auto *setup = menu->addAction(ui::english() ? "Set up a custom model" : "配置自研模型");
        setup->setObjectName("aiSetupCustom");
        QObject::connect(setup, &QAction::triggered, q, [this] {
            if (worker.running())
                return;
            if (backend->currentData() != "custom") {
                backend->setCurrentIndex(backend->findData("custom"));
                model->clear();
                plugin->clear();
            }
            model->setFocus();
            status->setText(ui::english() ? "Select a local model and a trusted Python script with load(config)."
                                          : "请选择本地模型文件和提供 load(config) 的可信 Python 适配脚本。");
        });
        restore = menu->addAction(ui::english() ? "Restore last custom setup" : "恢复上次自研配置");
        restore->setObjectName("aiRestoreCustom");
        restore->setEnabled(saved.contains("customProfile/model"));
        QObject::connect(restore, &QAction::triggered, q, [this] { restoreCustom(); });
        auto *numpy = menu->addAction(ui::english() ? "Try NumPy example" : "试用 NumPy 示例");
        numpy->setObjectName("aiNumpyDemo");
        QObject::connect(numpy, &QAction::triggered, q, [this] { loadNumpyDemo(); });
        custom->setMenu(menu);
        presets->addWidget(custom);
        right->addLayout(presets);
        buttons->addWidget(start, 1);
        buttons->addWidget(halt);
        right->addLayout(buttons);
        status->setObjectName("aiStatus");
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        right->addWidget(status);
        right->addStretch();
        QObject::connect(start, &QPushButton::clicked, q, [this] { begin(); });
        QObject::connect(halt, &QPushButton::clicked, q, [this] { q->stop(); });
        QObject::connect(save, &QPushButton::clicked, q, [this] { writeResult(); });
        QObject::connect(pause, &QPushButton::clicked, q, [this] {
            paused = !paused;
            pause->setText(paused ? "继续取帧" : "暂停取帧");
            status->setText(paused ? "已暂停取帧，已提交的帧将处理完毕" : "取帧已恢复");
            updateNotice();
        });
        QObject::connect(tofu, &TofuPage::previewReset, q, [this] {
            if (source->currentIndex() == 1) {
                ++sourceEpoch;
                reset();
                status->setText("48M 来源已变化，旧结果已清除");
            }
        });
        QObject::connect(video, &VideoPage::selectedSourceChanged, q, [this](int channel, const QString &) {
            if (source->currentIndex() == channel + 2) {
                ++sourceEpoch;
                reset();
                video->setDetections(channel, {});
            }
        });
        QObject::connect(&sampling, &QTimer::timeout, q, [this] { sample(); });
        freshness.setInterval(250);
        QObject::connect(&freshness, &QTimer::timeout, q, [this] { updateNotice(); });
        QObject::connect(&worker, &ai::Inference::failed, q, [this](const QString &message) {
            enable(false);
            reset();
            const int split = message.indexOf(" · ");
            const auto issue =
                split > 0 ? message.left(split + 3) + ui::text(message.mid(split + 3)) : ui::text(message);
            status->setText(ui::text("推理已停止  ·  ") + issue);
            if (source->currentIndex() >= 3) {
                video->setDetections(source->currentIndex() - 2, {});
                emit q->streamAnalysis(0, status->text());
            }
        });
        QObject::connect(&worker, &ai::Inference::started, q, [this] {
            if (modelStamp != stamp(QFileInfo(absolute(model)))) {
                q->stop();
                discardModelNotes();
                return;
            }
            info = worker.modelInfo();
            details->setEnabled(true);
            // A broken adapter may load but fail on its first image. Preserve the
            // last working setup until a custom detector has returned a valid result.
            if (config.value("backend").toString() != "custom") {
                remember("localAI");
                rememberChannel();
            }
            status->setText("模型已加载，等待画面");
            if (source->currentIndex() >= 3)
                emit q->streamAnalysis(source->currentIndex() - 2, "本地识别运行中");
            pause->setEnabled(true);
            sampling.start(qCeil(1000.0 / fps->value()));
            sample();
        });
        QObject::connect(&worker, &ai::Inference::result, q, [this](const ai::Result &r) { showResult(r); });
        QObject::connect(fps, &QSpinBox::valueChanged, q, [this] {
            if (sampling.isActive())
                sampling.setInterval(qCeil(1000.0 / fps->value()));
        });
        QObject::connect(model, &QLineEdit::textChanged, q, [this] {
            threePreset = false;
            modelStamp.clear();
            labels->clear();
            version->clear();
        });
        QObject::connect(plugin, &QLineEdit::textChanged, q, [this] { scriptStamp.clear(); });
        for (auto *edit : {model, plugin, labels, picture, python, version})
            QObject::connect(edit, &QLineEdit::textChanged, q, [this] { reset(); });
        for (auto *combo : {task, backend, device})
            QObject::connect(combo, &QComboBox::currentIndexChanged, q, [this] { reset(); });
        QObject::connect(size, &QSpinBox::valueChanged, q, [this] { reset(); });
        for (auto *spin : {confidence, iou})
            QObject::connect(spin, &QDoubleSpinBox::valueChanged, q, [this] { reset(); });
        enable(false);
        reset();
#ifdef Q_OS_MACOS
        if (QFileInfo(QCoreApplication::applicationDirPath() + "/../Resources/flight-eval/three-1280.onnx")
                .isFile() &&
            model->text().trimmed().isEmpty())
            three->click();
#endif
    }

    void remember(const QString &root) const {
        QSettings out;
        out.beginGroup(root);
        out.setValue("stamp", modelStamp);
        for (const auto &k : config.keys())
            if (k != "labels")
                out.setValue(k, config[k].toVariant());
        out.setValue("labels", absolute(labels));
        out.setValue("labelsStamp", labelsStamp);
        out.setValue("python", python->text().trimmed());
        out.setValue("fps", fps->value());
        if (!config.contains("plugin_sha256"))
            out.remove("plugin_sha256");
    }

    void restoreCustom() {
        QSettings saved;
        saved.beginGroup("localAI/customProfile");
        if (worker.running() || !saved.contains("model"))
            return;
        threePreset = false;
        backend->setCurrentIndex(backend->findData("custom"));
        model->setText(saved.value("model").toString());
        plugin->setText(saved.value("plugin").toString());
        python->setText(restoredPython(saved.value("python").toString()));
        modelStamp = saved.value("stamp").toString();
        scriptStamp = saved.value("plugin_sha256").toString();
        version->setText(saved.value("version").toString());
        labels->setText(saved.value("labels").toString());
        task->setCurrentIndex(qMax(0, task->findData(saved.value("task"))));
        device->setCurrentIndex(qMax(0, device->findData(saved.value("device"))));
        size->setValue(saved.value("size").toInt());
        confidence->setValue(saved.value("conf").toDouble());
        iou->setValue(saved.value("iou").toDouble());
        fps->setValue(saved.value("fps", 5).toInt());
        reset();
        if (!absolute(labels).isEmpty() &&
            labelDigest(labelFile(absolute(labels))) != saved.value("labelsStamp").toString()) {
            labels->clear();
            status->setText(ui::english() ? "Labels changed. Select the class list again."
                                          : "类别表已更改或不可读，请重新选择类别表。");
            return;
        }
        status->setText(ui::english() ? "Settings restored. Check the script and input before starting."
                                      : "已恢复自研配置。请核对可信脚本和当前画面来源后手动加载。");
    }

    void loadNumpyDemo(bool streaming = false) {
        if (worker.running())
            return;
        // Never overwrite a project file or retain a path to temporary data in settings.
        if (!numpyFiles)
            numpyFiles = std::make_unique<QTemporaryDir>();
        if (!numpyFiles->isValid())
            return status->setText(ui::english() ? "Cannot create sample folder." : "无法创建示例目录。");
        const auto params = numpyFiles->filePath("example.json");
        const auto frame = numpyFiles->filePath("example.png");
        QFile f(params);
        const auto payload = QJsonDocument(QJsonObject{{"minimum_red", 180}, {"margin", 80},
                                                       {"name", "red"}, {"version", "demo-1"}}).toJson();
        QImage image(512, 320, QImage::Format_RGB32);
        image.fill(QColor("#142635"));
        {
            QPainter draw(&image);
            draw.fillRect(56, 96, 128, 128, QColor("#3282e0"));
            draw.fillRect(272, 64, 176, 192, QColor("#ff3232"));
        }
        if (!f.open(QIODevice::WriteOnly) || f.write(payload) != payload.size() || !f.flush() ||
            !image.save(frame))
            return status->setText(ui::english() ? "Cannot write sample files." : "无法写入示例文件。");
        threePreset = false;
        source->setCurrentIndex(streaming ? 1 : 0);
        picture->setText(frame);
        backend->setCurrentIndex(backend->findData("custom"));
        model->setText(params);
        plugin->setText(QCoreApplication::applicationDirPath() + "/adapters/example_numpy.py");
        labels->clear();
        version->clear();
        task->setCurrentIndex(0);
        device->setCurrentIndex(0);
        size->setValue(512);
        confidence->setValue(0.25);
        modelStamp.clear();
        reset();
        if (streaming)
            return status->setText("点击加载并运行，用 NumPy 示例检测 48M 画面中的红色标记。");
        status->setText(ui::english() ? "NumPy example. Run to detect the red rectangle on the right."
                                      : "仅需 NumPy。点击加载并运行，检查是否仅框出右侧红色矩形。");
    }

    bool loadThree() {
        const QString file = "three-1280.onnx";
        const QDir bin(QCoreApplication::applicationDirPath());
        QDir dir(QDir::current().filePath("local/flight-eval"));
        if (!QFileInfo(dir.filePath(file)).isFile())
            dir = QDir(bin.filePath("../../local/flight-eval"));
#ifdef Q_OS_WIN
        const QDir bundled(bin.filePath("local/flight-eval"));
        if (bin.dirName().compare("01_Windows", Qt::CaseInsensitive) == 0 &&
            QFileInfo(bundled.filePath(file)).isFile())
            dir = bundled;
#endif
#ifdef Q_OS_MACOS
        const QDir embedded(bin.filePath("../Resources/flight-eval"));
        if (QFileInfo(embedded.filePath(file)).isFile()) {
            dir = embedded;
            const auto runtime = QDir::cleanPath(bin.filePath("../Resources/runtime/bin/python3"));
            if (QFileInfo(runtime).isExecutable())
                python->setText(runtime);
        }
#endif
        const QFileInfo candidate(dir.filePath(file));
        if (!candidate.isFile() || !candidate.isReadable() || candidate.size() <= 0) {
            reset();
            status->setText(ui::text(
                "三类预设未安装或不可读，未启动识别。请查看 docs/three-classes.md 或手动选择本地模型。"));
            return false;
        }
        reset();
        source->setCurrentIndex(0);
        if (picture->text().trimmed().isEmpty() && dir.exists("sample.jpg"))
            picture->setText(dir.absoluteFilePath("sample.jpg"));
        backend->setCurrentIndex(backend->findData("onnx"));
        model->setText(QDir::cleanPath(dir.absoluteFilePath(file)));
        plugin->clear();
        labels->clear();
        task->setCurrentIndex(0);
        device->setCurrentIndex(0);
        version->clear();
        threePreset = true;
        modelStamp = stamp(candidate);
        confidence->setValue(0.25);
        iou->setValue(0.45);
        size->setValue(1280);
        status->setText(ui::text("已填入三类模型。默认无人机阈值下限为 0.50。请确认图片或切换来源后加载。"));
        return true;
    }

    void enable(bool running) {
        settings->setEnabled(!running);
        start->setEnabled(!running);
        demo->setEnabled(!running);
        three->setEnabled(!running);
        custom->setEnabled(!running);
        source->setEnabled(!running);
        picture->parentWidget()->setEnabled(!running);
        halt->setEnabled(running);
        pause->setEnabled(false);
        pause->setText("暂停取帧");
        paused = false;
        if (!running) {
            sampling.stop();
            still = {};
        }
    }

    void reset() {
        previous = 0;
        accepted = 0;
        freshness.stop();
        preview->notice->clear();
        preview->notice->hide();
        preview->frame = {};
        preview->update();
        table->setRowCount(0);
        summary->setText("未收到本地检测结果");
        result = {};
        save->setEnabled(false);
        if (!worker.running()) {
            info = {};
            details->setEnabled(false);
            const int index = source->currentIndex();
            if (index == 0)
                status->setText("确认本地图片和模型后，点击「加载并运行」。");
            else if (index == 1)
                status->setText("使用「48M 管理」中的当前预览画面。");
            else if (index == 2)
                status->setText("使用「视频回放」中打开的图片或录像画面。");
            else
                status->setText(ui::text("使用「视频监控」通道 %1 的当前画面。").arg(index - 2));
        }
    }

    QString channelKey() const {
        const int ch = source->currentIndex() - 2;
        return ch == 1 || ch == 2 ? QStringLiteral("localModel/channel") + QString::number(ch) : QString();
    }
    void rememberChannel() const {
        const auto key = channelKey();
        QSettings settings;
        const QFileInfo chosen(absolute(model));
        if (key.isEmpty() || settings.value(key).toString().isEmpty() ||
            chosen != QFileInfo(settings.value(key).toString()) || backend->currentData() == "custom")
            return;
        settings.beginGroup(key + "/profile");
        for (auto k : {"task", "backend", "device", "size", "conf", "iou", "version"})
            settings.setValue(k, config[k].toVariant());
        settings.setValue("model", chosen.canonicalFilePath());
        settings.setValue("bytes", chosen.size());
        settings.setValue("mtime", chosen.lastModified().toMSecsSinceEpoch());
        settings.setValue("python", python->text().trimmed());
        settings.setValue("labels", absolute(labels));
        settings.setValue("labelsStamp", labelsStamp);
    }
    bool prepareChannel(int channel) {
        if ((channel != 1 && channel != 2) || worker.running())
            return false;
        QSettings saved;
        const auto key = QStringLiteral("localModel/channel") + QString::number(channel);
        const auto path = saved.value(key).toString();
        if (path.isEmpty())
            return false;
        const QFileInfo file(path);
        const QString format = file.suffix().toLower();
        const QString type = format == "engine" ? "tensorrt" : format == "pt" ? "ultralytics" : "onnx";
        source->setCurrentIndex(channel + 2);
        backend->setCurrentIndex(backend->findData(type));
        model->setText(path);
        plugin->clear();
        saved.beginGroup(key + "/profile");
        const bool known = file.isFile() && file.isReadable() && saved.value("backend").toString() == type &&
                           saved.value("model").toString() == file.canonicalFilePath() &&
                           saved.value("bytes").toLongLong() == file.size() &&
                           saved.value("mtime").toLongLong() == file.lastModified().toMSecsSinceEpoch();
        auto value = [&](const QString &k, QVariant fallback) {
            return known ? saved.value(k, fallback) : fallback;
        };
        const bool packaged = file.fileName() == "three-1280.onnx";
        threePreset = false;
        modelStamp = known ? stamp(file) : QString();
        labels->setText(value("labels", QString()).toString());
        version->setText(value("version", QString()).toString());
        task->setCurrentIndex(qMax(0, task->findData(value("task", "detect"))));
        device->setCurrentIndex(type == "tensorrt" ? device->findData("cuda:0")
                                : type == "onnx"   ? 0
                                                   : qMax(0, device->findData(value("device", "cpu"))));
        size->setValue(value("size", packaged ? 1280 : 640).toInt());
        confidence->setValue(value("conf", 0.25).toDouble());
        iou->setValue(value("iou", 0.45).toDouble());
        if (known)
            python->setText(restoredPython(value("python", defaultPython()).toString()));
        reset();
        if (!file.isFile() || !file.isReadable()) {
            status->setText("通道模型不可读，请重新选择模型文件。");
            return false;
        }
        if (known && !absolute(labels).isEmpty()) {
            const auto bytes = labelFile(absolute(labels));
            if (bytes.isEmpty() || labelDigest(bytes) != saved.value("labelsStamp").toString()) {
                status->setText(ui::text("通道类别表已更改或不可读，请核对类别顺序后重新加载。"));
                return false;
            }
        }
        status->setText(type == "tensorrt"
                            ? "仅支持兼容的 YOLO TensorRT 引擎。请核对 NVIDIA 环境、任务和输入尺寸。"
                            : "请核对该通道的模型、输入尺寸和类别，再点击加载并运行。");
        return known;
    }
    void discardModelNotes() {
        modelStamp.clear();
        labels->clear();
        version->clear();
        reset();
        status->setText(ui::text("模型文件已更改，已清除旧类别表和版本备注。请核对后重新加载。"));
    }
    void begin() {
        reset();
        if (!QFileInfo(absolute(model)).isFile())
            return status->setText("请选择本机模型文件");
        const auto selected = stamp(QFileInfo(absolute(model)));
        if (!modelStamp.isEmpty() && modelStamp != selected)
            return discardModelNotes();
        modelStamp = selected;
        if (backend->currentData() == "tensorrt") {
#ifdef Q_OS_MACOS
            return status->setText("TensorRT 需要 NVIDIA CUDA，当前 Mac 无法运行。请改用 ONNX 模型。");
#else
            if (QFileInfo(absolute(model)).suffix().toLower() != "engine")
                return status->setText("请选择本机 YOLO .engine 文件。");
#endif
        }
        if (backend->currentData() == "custom") {
            const auto path = absolute(plugin);
            if (!QFileInfo(path).isFile() || !path.endsWith(".py", Qt::CaseInsensitive))
                return status->setText("自定义后端需要选择包含 load(config) 的 Python 适配脚本");
            const auto digest = scriptDigest(path);
            if (digest.isEmpty())
                return status->setText(ui::english() ? "Cannot read adapter." : "无法读取适配脚本。");
            if (!scriptStamp.isEmpty() && digest != scriptStamp) {
                scriptStamp.clear();
                return status->setText(ui::english() ? "Adapter changed. Verify it before running again."
                                                     : "适配脚本已更改，请核对后手动重新加载。");
            }
            scriptStamp = digest;
        } else if (size->value() % 32)
            return status->setText("输入边长需要是 32 的倍数");
        QJsonArray names;
        labelsStamp.clear();
        if (!absolute(labels).isEmpty()) {
            const auto bytes = labelFile(absolute(labels));
            if (bytes.isNull())
                return status->setText("无法打开类别表，文件应小于 256 KiB");
            labelsStamp = labelDigest(bytes);
            auto lines = QString::fromUtf8(bytes).split('\n');
            if (!lines.isEmpty() && lines.last().trimmed().isEmpty())
                lines.removeLast();
            if (lines.isEmpty())
                return status->setText("类别表为空");
            for (const auto &line : lines) {
                auto name = line.trimmed();
                if (name.isEmpty() || name.contains(QChar::ReplacementCharacter))
                    return status->setText("类别表须为 UTF-8，不能有空白行，以免类别编号错位");
                names.append(name);
            }
        }
        if (source->currentIndex() == 0) {
            QImageReader reader(absolute(picture));
            reader.setAutoTransform(true);
            const auto dim = reader.size();
            if (dim.isEmpty() || qint64(dim.width()) * dim.height() > 200000000)
                return status->setText("请选择可读取的常规图片");
            if (dim.width() > 3100 || dim.height() > 3100)
                reader.setScaledSize(dim.scaled(3100, 3100, Qt::KeepAspectRatio));
            still = reader.read();
            if (still.isNull())
                return status->setText("读取图像失败，请确认格式和分辨率");
        }
        config = {{"backend", backend->currentData().toString()},
                  {"task", task->currentData().toString()},
                  {"model", absolute(model)},
                  {"plugin", backend->currentData() == "custom" ? absolute(plugin) : QString()},
                  {"device", device->currentData().toString()},
                  {"size", size->value()},
                  {"conf", confidence->value()},
                  {"iou", iou->value()},
                  {"labels", names},
                  {"version", version->text().trimmed()}};
        if (backend->currentData() == "custom")
            config.insert("plugin_sha256", scriptStamp);
        enable(true);
        status->setText("正在启动本地进程并加载模型…");
        auto request = config;
        if (threePreset && backend->currentData() == "onnx")
            request.insert("three_preset", true);
        worker.start(python->text().trimmed(), QCoreApplication::applicationDirPath() + "/adapters/worker.py",
                     request);
    }

    void updateNotice() {
        const int idx = source->currentIndex();
        if (result.isEmpty() || idx == 0)
            return;
        const bool en = ui::english();
        const auto age = displayedTime.submitted.elapsed() + qMax<qint64>(0, displayedTime.receivedAge);
        QString reason;
        if (!worker.running())
            reason = en ? "Stopped · Last result" : "识别已停止 · 最后结果";
        else if (paused)
            reason = en ? "Sampling paused" : "已暂停取帧";
        else if (idx == 1 && (displayedTime.history || !tofu->followingLive()))
            reason = tofu->connectedPort() ? (en ? "48M history" : "48M 历史回看")
                                           : (en ? "48M offline preview" : "48M 离线预览");
        else if (idx == 2)
            reason = en ? "Playback" : "本地回放";
        else if (age >= TofuPage::StaleFrameMs)
            reason = idx == 1 && tofu->previewAgeMs() >= TofuPage::StaleFrameMs
                         ? (en ? "No new frames" : "画面停更")
                         : (en ? "Result delayed" : "识别结果滞后");
        QString message;
        if (!reason.isEmpty()) {
            const QString elapsed = displayedTime.receivedAge >= 0
                ? (en ? "Frame received %1 s ago" : "画面接收于 %1 秒前")
                : (en ? "Sampled %1 s ago" : "画面取样于 %1 秒前");
            message = reason + "  ·  " + elapsed.arg(age / 1000);
        }
        if (preview->notice->text() != message) {
            preview->notice->setText(message);
            preview->notice->setVisible(!message.isEmpty());
        }
    }

    void sample() {
        if (paused || !worker.ready())
            return;
        int idx = source->currentIndex();
        QImage image;
        QString id;
        if (idx == 0)
            image = still;
        else if (idx == 1)
            image = tofu->previewFrame(&id);
        else
            image = video->previewFrame(idx - 2);
        if (image.isNull()) {
            if (!result.isEmpty())
                reset();
            status->setText("等待来源画面…");
            return;
        }
        if (image.cacheKey() == previous)
            return;
        const auto key = image.cacheKey();
        if (qint64(image.width()) * image.height() > 10000000 || image.width() > 4096 ||
            image.height() > 4096)
            image = image.scaled(3100, 3100, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (!worker.submit(image))
            return;
        submittedEpoch = sourceEpoch;
        previous = key;
        pendingSource = source->currentText();
        if (!id.isEmpty())
            pendingSource += "  ·  帧 " + id;
        timestamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        pendingTime.submitted.start();
        pendingTime.receivedAge = idx == 1 ? tofu->previewAgeMs() : -1;
        pendingTime.history = idx == 1 && !tofu->followingLive();
        if (!accepted)
            status->setText("已提交首帧，等待推理结果…");
    }

    void showResult(const ai::Result &r) {
        if (sourceEpoch != submittedEpoch)
            return;
        ++accepted;
        if (accepted == 1 && config.value("backend").toString() == "custom" &&
            (!numpyFiles || config.value("model").toString() != numpyFiles->filePath("example.json"))) {
            remember("localAI");
            const auto demoPath = QCoreApplication::applicationDirPath() + "/adapters/example_custom.py";
            if (absolute(model) != torchDemo || QFileInfo(absolute(plugin)) != QFileInfo(demoPath)) {
                remember("localAI/customProfile");
                restore->setEnabled(true);
            }
        }
        preview->frame = r;
        displayedTime = pendingTime;
        preview->update();
        QJsonArray detections;
        table->setRowCount(r.detections.size());
        int i = 0;
        for (const auto &item : r.detections) {
            table->setItem(i, 0, new QTableWidgetItem(QString::number(item.classId)));
            table->setItem(i, 1, new QTableWidgetItem(item.label));
            table->setItem(i, 2, new QTableWidgetItem(QString::number(item.score * 100, 'f', 1) + "%"));
            ++i;
            QJsonArray points;
            for (const auto &p : item.points)
                points.append(QJsonArray{p.x(), p.y()});
            detections.append(QJsonObject{{"class_id", item.classId},
                                          {"label", item.label},
                                          {"score", item.score},
                                          {"points", points}});
        }
        result = {{"v", 1},
                  {"origin", "local"},
                  {"source", pendingSource},
                  {"sampled_at", timestamp},
                  {"id", r.id},
                  {"width", r.image.width()},
                  {"height", r.image.height()},
                  {"ms", r.ms},
                  {"elapsed_ms", int(displayedTime.submitted.elapsed())},
                  {"detections", detections},
                  {"model", QFileInfo(config["model"].toString()).fileName()}};
        for (auto key : {"task", "version", "backend", "device", "conf", "iou", "size"})
            result[key] = config[key];
        result["model_info"] = info;
        result["class_names"] = classNames();
        if (source->currentIndex() >= 3)
            video->setDetections(source->currentIndex() - 2, result);
        save->setEnabled(true);
        summary->setText(ui::text("%1    %2 × %3    %4 个目标    推理 %5 ms    总耗时 %6 ms")
                             .arg(pendingSource)
                             .arg(r.image.width())
                             .arg(r.image.height())
                             .arg(i)
                             .arg(r.ms, 0, 'f', 1)
                             .arg(result["elapsed_ms"].toInt()));
        if (!paused)
            status->setText(ui::text("本地结果  ·  %1  ·  已处理 %2 帧  ·  %3")
                                .arg(result["model"].toString())
                                .arg(accepted)
                                .arg(QDateTime::currentDateTime().toString("hh:mm:ss")));
        if (source->currentIndex() == 0) {
            worker.stop();
            enable(false);
            status->setText("单图检测完成，模型已卸载。可选择下一张图片。");
        } else {
            if (!freshness.isActive())
                freshness.start();
            updateNotice();
        }
    }

    QJsonArray classNames() const {
        const auto aliases = config.value("labels").toArray();
        return aliases.isEmpty() ? info.value("names").toArray() : aliases;
    }

    void showDetails() {
        // Snapshot the loaded model, independent of detections arriving while the dialog is open.
        QDialog dialog(q);
        dialog.setObjectName("aiModelDetails");
        dialog.setWindowTitle(ui::text("类别与版本…"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *summary = new QPlainTextEdit;
        summary->setReadOnly(true);
        summary->setMinimumHeight(summary->fontMetrics().lineSpacing() * 5 + 14);
        summary->setObjectName("aiModelSummary");
        const auto missing = ui::text("未提供");
        const auto note = config.value("version").toString();
        summary->setPlainText(ui::text("模型文件") + "   " +
                              QFileInfo(config["model"].toString()).fileName() + "\nmodel_version   " +
                              info.value("model_version").toString(missing) + "\n" +
                              ui::text("元数据 version（可能是工具版本）") + "   " +
                              info.value("metadata_version").toString(missing) + "\n" + ui::text("版本备注") +
                              "   " + (note.isEmpty() ? missing : note));
        layout->addWidget(summary, 1);
        auto *classes = new QTableWidget(&dialog);
        classes->setObjectName("aiClassNames");
        classes->setColumnCount(3);
        classes->setHorizontalHeaderLabels({ui::text("类别 ID"), ui::text("模型原名"), ui::text("本地类别")});
        classes->verticalHeader()->hide();
        classes->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        classes->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        classes->setEditTriggers(QAbstractItemView::NoEditTriggers);
        const auto embedded = info.value("names").toArray();
        const auto names = classNames();
        classes->setRowCount(names.size());
        for (int i = 0; i < names.size(); ++i) {
            classes->setItem(i, 0, new QTableWidgetItem(QString::number(i)));
            classes->setItem(i, 1, new QTableWidgetItem(embedded.at(i).toString(missing)));
            classes->setItem(i, 2, new QTableWidgetItem(names.at(i).toString()));
        }
        if (names.isEmpty()) {
            classes->hide();
            layout->addWidget(new QLabel(ui::text("适配器未提供完整类别表。")));
        } else
            layout->addWidget(classes, 3);
        auto *close = new QDialogButtonBox(QDialogButtonBox::Close);
        close->button(QDialogButtonBox::Close)->setText(ui::text("关闭"));
        QObject::connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(close);
        dialog.resize(520, 380);
        dialog.exec();
    }

    void writeResult() {
        // Pin the record before opening the modal file dialog. Sampling may continue meanwhile.
        const auto snapshot = QJsonDocument(result).toJson();
        auto file = QFileDialog::getSaveFileName(q, "导出当前帧的本地检测结果", "local-detection.json",
                                                 "JSON (*.json)");
        if (file.isEmpty())
            return;
        QSaveFile out(file);
        if (!out.open(QIODevice::WriteOnly) || out.write(snapshot) != snapshot.size() || !out.commit())
            QMessageBox::warning(q, "导出失败", "无法保存本地检测结果");
    }
};

LocalAIPage::LocalAIPage(VideoPage *video, TofuPage *tofu, QWidget *parent)
    : QWidget(parent), d(std::make_unique<Impl>(this, video, tofu)) {
}
LocalAIPage::~LocalAIPage() {
    stop();
}
bool LocalAIPage::prepareChannel(int channel) {
    return d->prepareChannel(channel);
}
bool LocalAIPage::analyzeChannel(int channel) {
    if (channel < 1 || channel > VideoPage::ChannelCount || d->worker.running())
        return false;
    QSettings settings;
    if (channel <= 2 && settings.value("localModel/useChannel", true).toBool() &&
        !settings.value("localModel/channel" + QString::number(channel)).toString().isEmpty()) {
        // Never substitute the demo detector for an assigned but missing or unverified file.
        if (!d->prepareChannel(channel))
            return false;
        d->begin();
        return d->worker.running();
    }
    if (!d->loadThree())
        return false;
    d->source->setCurrentIndex(channel + 2);
    d->begin();
    return d->worker.running();
}
int LocalAIPage::runningChannel() const {
    return d->worker.running() ? qMax(0, d->source->currentIndex() - 2) : 0;
}
void LocalAIPage::prepareSimulation() {
    d->loadNumpyDemo(true);
}

void LocalAIPage::stop() {
    const int channel = runningChannel();
    d->worker.stop();
    if (channel && d->video) {
        d->video->setDetections(channel, {});
        emit streamAnalysis(0, "本地识别已停止");
    }
    d->enable(false);
    d->status->setText("本地推理已停止");
    d->updateNotice();
}
QJsonObject LocalAIPage::currentResult() const {
    return d->result;
}
