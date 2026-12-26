#include "simulation/Isolation.h"
#include "CaptureInput.h"
#include "ConsoleStyle.h"
#include "Language.h"
#include "Store.h"
#include "device/DeviceWire.h"
#include "video/VideoPage.h"
#include <QtConcurrentRun>
#include <QtNetwork>

namespace {
struct Batch {
    QDateTime now;
    QString normal, mirror, code;
    QMap<int, QImage> frames;
};
struct Outcome {
    int files = 0, copies = 0, failed = 0;
    QStringList savedChannels;
};
bool save(const QString &dir, const QString &name, const QByteArray &data) {
    if (dir.isEmpty() || !QDir::isAbsolutePath(dir) || !QDir().mkpath(dir))
        return false;
    QFile f(QDir(dir).filePath(name));
    if (!f.open(QIODevice::NewOnly | QIODevice::WriteOnly))
        return false;
    if (f.write(data) != data.size() || !f.flush()) {
        f.remove();
        return false;
    }
    return true;
}
Outcome writeFrames(const Batch &b) {
    Outcome result;
    const auto date = b.now.date().toString("yyyy-MM-dd");
    for (auto it = b.frames.cbegin(); it != b.frames.cend(); ++it) {
        auto name = QString("Ch%1_%2.jpg").arg(it.key()).arg(b.now.toString("yyyy-MM-dd-HH-mm-ss"));
        if (!b.code.isEmpty())
            name = b.code + "_" + name;
        const auto sub = QString("%1/Ch%2/click").arg(date).arg(it.key());
        const auto dir = QDir(b.normal).filePath(sub);
        if (QFileInfo::exists(QDir(dir).filePath(name)))
            name.insert(name.size() - 4, "_" + b.now.toString("zzz"));
        QBuffer jpg;
        if (!jpg.open(QIODevice::WriteOnly) || !it.value().save(&jpg, "JPG", 94) ||
            !save(dir, name, jpg.data())) {
            ++result.failed;
            continue;
        }
        ++result.files;
        result.savedChannels.append(QString("Ch%1").arg(it.key()));
        if (!b.mirror.isEmpty()) {
            if (save(QDir(b.mirror).filePath(date), name, jpg.data()))
                ++result.copies;
            else
                ++result.failed;
        }
    }
    return result;
}
struct Input {
    QTcpSocket socket;
    QTimer retry, timeout;
    QLineEdit *ip;
    QSpinBox *port;
    QCheckBox *enabled;
    QLabel *status;
    QByteArray buffer;
};
QString readCode(QByteArray data) {
    if (data.size() > 200 || data.contains('\0'))
        return {};
    QString text = QString::fromUtf8(data).trimmed();
    if (text.contains(QChar::ReplacementCharacter))
        return {};
    text.remove(QRegularExpression(R"([^\p{L}\p{N}_-])"));
    while (!text.isEmpty() && text.toUtf8().size() > 112)
        text.chop(1);
    return text;
}
} // namespace
struct CaptureInput::Controller {
    Input io, qr;
    QString code;
    bool latched = false;
    int busy = 0;
    QLabel *summary;
    QLineEdit *path;
    Store &store;
    CaptureInput *owner;
    std::function<QImage(int)> frame;
    Controller(CaptureInput *view, Store &s, std::function<QImage(int)> source, bool test)
        : store(s), owner(view), frame(std::move(source)) {
        auto *g = new QGridLayout(view);
        g->setContentsMargins(7, 7, 7, 6);
        int row = 0;
        for (auto *client : {&io, &qr}) {
            bool plc = client == &io;
            auto id = QString(plc ? "plc" : "qr");
            QSettings cfg;
            client->enabled = new QCheckBox(plc ? "IO 采集" : "二维码服务");
            client->enabled->setObjectName(id + "Enabled");
            client->ip = new QLineEdit(cfg.value("capture/" + id + "IP").toString());
            client->ip->setObjectName(id + "IP");
            client->ip->setPlaceholderText("设备 IPv4");
            client->port = new QSpinBox;
            client->port->setObjectName(id + "Port");
            client->port->setRange(1, 65535);
            client->port->setValue(cfg.value("capture/" + id + "Port", plc ? 4000 : 4001).toInt());
            client->status = new QLabel("已关闭");
            client->status->setObjectName(id + "Status");
            g->addWidget(client->enabled, row, 0);
            g->addWidget(client->ip, row, 1);
            g->addWidget(client->port, row, 2);
            g->addWidget(client->status, row, 3);
            ++row;
            client->retry.setSingleShot(true);
            client->timeout.setSingleShot(true);
            client->socket.setProxy(QNetworkProxy::NoProxy);
            client->socket.setReadBufferSize(32768);
            QObject::connect(&client->socket, &QTcpSocket::connected, owner, [client] {
                client->timeout.stop();
                client->status->setText("已接入");
            });
            QObject::connect(&client->socket, &QTcpSocket::readyRead, owner,
                             [this, client] { parse(*client); });
            auto disconnected = [this, client] {
                client->timeout.stop();
                reset(*client);
                if (client->enabled->isChecked() && !client->retry.isActive()) {
                    client->status->setText("等待重连");
                    client->retry.start(3000);
                }
            };
            QObject::connect(&client->socket, &QTcpSocket::disconnected, owner, disconnected);
            QObject::connect(&client->socket, &QTcpSocket::errorOccurred, owner, disconnected);
            QObject::connect(&client->timeout, &QTimer::timeout, owner, [client, disconnected] {
                client->socket.abort();
                disconnected();
            });
            QObject::connect(&client->retry, &QTimer::timeout, owner, [this, client] { dial(*client); });
            QObject::connect(client->enabled, &QCheckBox::toggled, owner, [this, client, id](bool on) {
                const QString ip = client->ip->text().trimmed();
                if (on && (ip.isEmpty() || CameraWire::canonical(ip) != ip)) {
                    client->enabled->setChecked(false);
                    client->status->setText("地址无效");
                    return;
                }
                QSettings st;
                auto prefix = "capture/" + id;
                st.setValue(prefix + "Enabled", on);
                client->ip->setEnabled(!on);
                client->port->setEnabled(!on);
                if (on) {
                    st.setValue(prefix + "IP", ip);
                    st.setValue(prefix + "Port", client->port->value());
                    dial(*client);
                } else
                    shutdown(*client);
            });
            if (!test && s.permissions == 127 && cfg.value("capture/" + id + "Enabled", false).toBool())
                QTimer::singleShot(0, client->enabled, [client] { client->enabled->setChecked(true); });
        }
        path = new QLineEdit(QSettings().value("capture/mirror").toString());
        path->setObjectName("qrFolder");
        path->setReadOnly(true);
        path->setPlaceholderText("可选，保存带码副本");
        auto *pick = new QPushButton("选择目录"), *clear = new QPushButton("清除");
        pick->setObjectName("qrBrowse");
        clear->setObjectName("qrClear");
        g->addWidget(new QLabel("服务保存路径"), row, 0);
        g->addWidget(path, row, 1);
        g->addWidget(pick, row, 2);
        g->addWidget(clear, row, 3);
        ++row;
        QObject::connect(pick, &QPushButton::clicked, owner, [this] {
            const auto folder =
                QFileDialog::getExistingDirectory(owner, "选择二维码图片副本目录", path->text());
            if (!folder.isEmpty()) {
                path->setText(folder);
                QSettings().setValue("capture/mirror", folder);
            }
        });
        QObject::connect(clear, &QPushButton::clicked, owner, [this] {
            path->clear();
            QSettings().remove("capture/mirror");
        });
        summary = new QLabel("启用后会自动重连，IO 触发时保存所有已播放画面。");
        summary->setWordWrap(true);
        summary->setTextFormat(Qt::PlainText);
        summary->setObjectName("captureStatus");
        g->addWidget(summary, row, 0, 1, 4);
    }
    ~Controller() {
        for (auto *target : {&io, &qr}) {
            QObject::disconnect(&target->socket, nullptr, owner, nullptr);
            target->socket.abort();
        }
    }
    void reset(Input &input) {
        input.buffer.clear();
        if (&input == &io)
            latched = false;
        else
            code.clear();
    }
    void shutdown(Input &input) {
        input.socket.abort();
        input.timeout.stop();
        input.retry.stop();
        reset(input);
        input.status->setText("已关闭");
    }
    void dial(Input &input) {
        if (isolation::simulated())
            return input.status->setText(isolation::notice());
        if (!input.enabled->isChecked())
            return;
        input.socket.abort();
        input.retry.stop();
        input.status->setText("连接中");
        input.timeout.start(5000);
        input.socket.connectToHost(QHostAddress(input.ip->text().trimmed()), quint16(input.port->value()));
    }
    void parse(Input &input) {
        auto &buf = input.buffer;
        buf += input.socket.readAll();
        if (&input == &qr) {
            while (true) {
                int pos = buf.indexOf(char(0xeb));
                if (pos < 0) {
                    buf.clear();
                    break;
                }
                buf.remove(0, pos);
                int end = buf.indexOf(char(0xfa), 1);
                if (end < 0) {
                    if (buf.size() > 202)
                        buf.clear();
                    break;
                }
                code = readCode(buf.mid(1, end - 1));
                buf.remove(0, end + 1);
                summary->setText(code.isEmpty() ? "二维码内容无效，未使用。" : "收到二维码   " + code);
            }
        } else {
            static const auto start = QByteArray::fromHex("114400");
            while (buf.size() >= 3) {
                int i = buf.indexOf(start);
                if (i < 0) {
                    buf = buf.right(2);
                    break;
                }
                buf.remove(0, i);
                if (buf.size() < 11)
                    break;
                auto tail = buf.mid(9, 2);
                buf.remove(0, 11);
                if (tail == QByteArray::fromHex("69ee"))
                    latched = false;
                else if (!latched && tail == QByteArray::fromHex("281e")) {
                    latched = true;
                    capture();
                }
            }
        }
    }
    void capture() {
        if (busy >= 4) {
            summary->setText("保存队列已满，已跳过本次触发。");
            return;
        }
        Batch batch;
        batch.now = QDateTime::currentDateTime();
        QSettings st;
        batch.normal = st.value("media/photo").toString();
        if (batch.normal.isEmpty())
            batch.normal = st.value("video/folder").toString();
        if (batch.normal.isEmpty()) {
            const auto root = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
            batch.normal = QDir(root.isEmpty() ? QDir::homePath() : root).filePath("TOFU6");
        }
        if (qr.enabled->isChecked() && !code.isEmpty()) {
            batch.code = code;
            batch.mirror = path->text();
        }
        for (int i = 1; i <= VideoPage::ChannelCount; ++i) {
            const auto image = frame(i);
            if (!image.isNull())
                batch.frames.insert(i, image);
        }
        if (batch.frames.isEmpty()) {
            summary->setText("收到 IO 信号，当前没有可保存的画面。");
            return;
        }
        ++busy;
        auto *task = new QFutureWatcher<Outcome>(owner);
        QObject::connect(task, &QFutureWatcher<Outcome>::finished, owner, [this, task] {
            --busy;
            const auto out = task->result();
            task->deleteLater();
            summary->setText(QString("IO 采集完成  ·  图片 %1 张  ·  副本 %2 张  ·  失败 %3 项")
                                 .arg(out.files)
                                 .arg(out.copies)
                                 .arg(out.failed));
            store.log("视频", summary->text());
            if (!out.savedChannels.isEmpty())
                console::showTip(owner, ui::text("%1 截图已保存到文件夹").arg(out.savedChannels.join(',')));
        });
        task->setFuture(QtConcurrent::run([batch] { return writeFrames(batch); }));
    }
};
CaptureInput::CaptureInput(Store &store, std::function<QImage(int)> source, bool testing, QWidget *parent)
    : QGroupBox("IO 采集设置", parent), d(new Controller(this, store, std::move(source), testing)) {
}
CaptureInput::~CaptureInput() = default;
void CaptureInput::stop() {
    d->shutdown(d->io);
    d->shutdown(d->qr);
}
