#include "Inference.h"

#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QtConcurrent/QtConcurrentRun>
#include <cmath>
#include <limits>
#include <utility>

namespace ai {
namespace {
constexpr int maxConfig = 512 * 1024;
constexpr int maxReply = 1024 * 1024;

QByteArray encode(const QImage &image, int id) {
    const auto rgb = image.convertToFormat(QImage::Format_RGB888);
    if (rgb.isNull())
        return {};
    // Qt scan lines may include alignment bytes. Never transmit the padding.
    const int stride = 3 * rgb.width();
    QByteArray pixels;
    pixels.reserve(stride * rgb.height());
    for (int y = 0; y < rgb.height(); ++y)
        pixels.append(reinterpret_cast<const char *>(rgb.constScanLine(y)), stride);
    // Append the ASCII payload directly to avoid a second, UTF-16 sized copy.
    QByteArray line;
    line.reserve(128 + 4 * ((pixels.size() + 2) / 3));
    line += "{\"v\":1,\"type\":\"frame\",\"id\":";
    line += QByteArray::number(id);
    line += ",\"width\":";
    line += QByteArray::number(rgb.width());
    line += ",\"height\":";
    line += QByteArray::number(rgb.height());
    line += ",\"rgb\":\"";
    line += pixels.toBase64();
    line += "\"}\n";
    return line;
}

bool parseResult(const QJsonObject &message, Result &out) {
    out.ms = message.value("ms").toDouble(-1);
    const auto items = message.value("detections");
    if (message.value("id").toInt(-1) != out.id || !std::isfinite(out.ms) || out.ms < 0 || !items.isArray() ||
        items.toArray().size() > 300)
        return false;
    // Low-confidence OBB predictions at small network sizes can extend several
    // frame widths past an edge. Reject extreme values without clipping the geometry.
    constexpr double coordinateLimit = 1048576.0;
    for (const auto &item : items.toArray()) {
        const auto obj = item.toObject();
        Detection box;
        box.classId = obj.value("class_id").toInt(-1);
        box.label = obj.value("label").toString();
        box.score = obj.value("score").toDouble(-1);
        const auto points = obj.value("points").toArray();
        if (box.classId < 0 || box.label.trimmed().isEmpty() || box.label.size() > 200 ||
            box.label.toUcs4().size() > 100 || !std::isfinite(box.score) || box.score < 0 || box.score > 1 ||
            points.size() != 4)
            return false;
        for (const auto &point : points) {
            const auto pair = point.toArray();
            if (pair.size() != 2 || !pair[0].isDouble() || !pair[1].isDouble())
                return false;
            const double x = pair[0].toDouble(), y = pair[1].toDouble();
            if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > coordinateLimit ||
                std::abs(y) > coordinateLimit)
                return false;
            box.points << QPointF(x, y);
        }
        if (box.points.boundingRect().isEmpty())
            return false;
        out.detections.append(std::move(box));
    }
    return true;
}
} // namespace

Inference::Inference(QObject *parent) : QObject(parent), deadline(this) {
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, [this] {
        if (running())
            fail(phase == Loading ? "加载本地模型超时" : "本地模型推理超时");
    });
}

Inference::~Inference() {
    stop();
    // The event loop may already be gone. Reap any workers still in their grace period.
    for (auto *child : findChildren<QProcess *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (child->state() != QProcess::NotRunning) {
            child->kill();
            child->waitForFinished(1000);
        }
    }
}

void Inference::start(const QString &python, const QString &worker, const QJsonObject &config) {
    stop();
    backend = config.value("backend").toString();
    task = config.value("task").toString();
    if (python.trimmed().isEmpty() || !QFileInfo(worker).isFile())
        return fail("请检查 Python 解释器和推理脚本路径");
    if ((backend != "ultralytics" && backend != "onnx" && backend != "tensorrt" && backend != "custom") ||
        (task != "detect" && task != "obb"))
        return fail("不支持的推理后端或检测任务");
    auto init = config;
    init.insert("v", 1);
    init.insert("type", "init");
    init.insert("include_model_info", true);
    const auto line = QJsonDocument(init).toJson(QJsonDocument::Compact) + '\n';
    if (line.size() > maxConfig)
        return fail("本地模型配置过大");

    phase = Loading;
    frameId = 0;
    auto *p = new QProcess(this);
    process = p;
    p->setStandardErrorFile(QProcess::nullDevice());
    connect(p, &QProcess::started, this, [this, p, line] {
        if (p->write(line) != line.size() && process == p)
            fail("本地模型配置发送失败");
    });
    connect(p, &QProcess::readyReadStandardOutput, this, &Inference::receive);
    connect(p, &QProcess::errorOccurred, this,
            [this, p](QProcess::ProcessError) { fail("本地推理进程错误：" + p->errorString()); });
    connect(p, &QProcess::finished, this, [this, p](int code, QProcess::ExitStatus) {
        if (p->bytesAvailable())
            receive();
        if (process == p)
            fail(QString("本地推理进程已退出（%1），请检查 Python 环境与依赖").arg(code));
    });
    deadline.start(120000);
    p->start(python, {"-B", "-u", "-X", "utf8", QFileInfo(worker).absoluteFilePath()});
}

void Inference::stop() {
    deadline.stop();
    pending = {};
    metadata = {};
    input.clear();
    auto *p = std::exchange(process, nullptr);
    if (!p)
        return;
    p->disconnect(this);
    if (p->state() == QProcess::NotRunning) {
        p->deleteLater();
        return;
    }
    connect(p, &QProcess::finished, p, &QObject::deleteLater);
    if (p->state() == QProcess::Starting)
        connect(p, &QProcess::started, p, &QProcess::kill);
    connect(p, &QProcess::errorOccurred, p, [p](QProcess::ProcessError reason) {
        if (reason == QProcess::FailedToStart)
            p->deleteLater();
    });
    p->closeWriteChannel(); // EOF lets the worker shut down without blocking the UI.
    QTimer::singleShot(1000, p, &QProcess::kill);
}

void Inference::fail(const QString &message) {
    stop();
    emit failed(message);
}

bool Inference::submit(const QImage &image) {
    if (!ready() || image.isNull() || image.width() > 4096 || image.height() > 4096 ||
        image.width() * image.height() > 10000000)
        return false;
    phase = Encoding;
    pending = image;
    frameId = frameId == std::numeric_limits<int>::max() ? 1 : frameId + 1;
    deadline.start(60000);
    auto *p = process;
    auto *watch = new QFutureWatcher<QByteArray>(p);
    connect(watch, &QFutureWatcher<QByteArray>::finished, this, [this, p, watch] {
        watch->deleteLater();
        if (process != p)
            return;
        const auto line = watch->result();
        phase = Awaiting;
        if ((line.isEmpty() || p->write(line) != line.size()) && process == p)
            fail("本地推理图像发送失败");
    });
    watch->setFuture(QtConcurrent::run(encode, image, frameId));
    return true;
}

void Inference::receive() {
    input += process->readAllStandardOutput();
    if (input.size() > maxReply)
        return fail("本地推理回复过大");
    const auto end = input.indexOf('\n');
    if (end < 0)
        return;
    // The worker may fragment a reply, but may never reply twice to a request.
    if (end != input.size() - 1)
        return fail("本地推理进程返回了多余数据");
    const auto message = QJsonDocument::fromJson(input).object();
    input.clear();
    if (message.value("v").toInt() != 1)
        return fail("本地推理回复格式或协议版本错误");
    const auto type = message.value("type").toString();
    if (type == "error") {
        const auto detail = message.value("message").toString().simplified().left(500);
        return fail(detail.isEmpty() ? QStringLiteral("本地推理失败") : detail);
    }
    if (phase == Loading && type == "ready" && message.value("backend").toString() == backend &&
        message.value("task").toString() == task) {
        metadata = message.value("model_info").toObject();
        deadline.stop();
        phase = Idle;
        emit started();
        return;
    }
    if (phase != Awaiting || type != "result")
        return fail("本地推理回复与当前请求不符");
    Result frame;
    frame.id = frameId;
    frame.image = std::move(pending);
    if (!parseResult(message, frame))
        return fail("本地推理返回了错误的帧号、坐标或类别数据");
    deadline.stop();
    phase = Idle;
    emit result(frame);
}
} // namespace ai
