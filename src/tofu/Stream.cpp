#include "Stream.h"
#include "TofuPage.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>

namespace tofu {

QByteArray request(int type, const QJsonObject &obj) {
    const QByteArray body = obj.isEmpty() ? QByteArray() : QJsonDocument(obj).toJson(QJsonDocument::Compact);
    QByteArray head = QByteArray::fromHex("ec910000000000");
    head[2] = char(type);
    qToBigEndian<quint32>(quint32(body.size()), head.data() + 3);
    return head + body;
}

static QRect box(const QJsonObject &p) {
    int x = p.value("Left").toInt(-1), y = p.value("Top").toInt(-1);
    int r = p.value("Right").toInt(-1), b = p.value("Bottom").toInt(-1);
    if (x < 0 || y < 0 || r <= x || b <= y)
        return {};
    return QRect(x, y, r - x, b - y);
}

bool parseInfo(const QJsonObject &obj, QList<Target> &targets) {
    const QJsonObject items = obj.value("Object").toObject();
    if ((obj.contains("Object") && !obj.value("Object").isObject()) || items.size() > 128 ||
        obj.value("ObjectCount").toInt(-1) != items.size())
        return false;
    static const QRegularExpression digits("^[0-9]+$");
    QList<Target> result;
    for (auto it = items.begin(); it != items.end(); ++it) {
        if (!digits.match(it.key()).hasMatch())
            return false;
        const auto item = it.value().toObject();
        Target target;
        target.bounds = box(item.value("Points").toObject());
        target.label = item.value("Class").toInt(-1);
        if (target.bounds.isEmpty() || (item.contains("Class") && target.label < 0))
            return false;
        target.tracked = item.value("Track").toInt() == 1;
        target.lost = item.value("Lost").toInt() != 0;
        const auto chain = item.value("TrackChain").toArray();
        for (qsizetype i = std::max<qsizetype>(0, chain.size() - 128); i < chain.size(); ++i) {
            const auto rect = box(chain.at(i).toObject());
            if (!rect.isEmpty())
                target.history << QRectF(rect).center();
        }
        result << target;
    }
    targets = result;
    return true;
}

bool inside(const QSize &size, const QList<Target> &targets) {
    const QRect extent(QPoint(), size);
    for (const auto &t : targets)
        if (!extent.contains(t.bounds))
            return false;
    return true;
}

bool Decoder::consumeJson(int type, const QByteArray &body) {
    // Legacy streams can carry an empty pulse response. It is never a positive ACK.
    if (body.isEmpty() || type == 0x11)
        return true;
    if (type == 0x12) {
        if (ack)
            ack(qFromBigEndian<quint16>(body.constData()));
        return true;
    }
    const auto doc = QJsonDocument::fromJson(body);
    auto obj = doc.object();
    const auto kind = obj.value("ControlType").toString().trimmed();
    if (kind != obj.value("ControlType").toString())
        obj.insert("ControlType", kind);
    if (kind.isEmpty())
        return fail("8089 消息缺少 ControlType 或 JSON 不完整");
    if (control)
        control(type, obj);
    QString id;
    if (kind == "AIInfo") {
        // The monitoring client also uses AIInfo for aggregate counts without geometry.
        const auto first = obj.value("Object").toObject().value("01").toObject();
        if (obj.value("WorkMode").toInt() == 1 &&
            ((!obj.contains("Index") && obj.value("ObjectCount").toInt() == 0) ||
             (first.contains("Count") && !first.contains("Points")))) {
            if (message)
                message({}, obj);
            return true;
        }
        const auto index = obj.value("Index");
        const qint64 integer = index.toInteger(-1);
        if (integer >= 0) {
            id = QString::number(integer);
        } else {
            // Above signed 64 bits Qt converts JSON numbers to doubles. Recover only
            // an unambiguous decimal Index literal, never a rounded floating point ID.
            static const QRegularExpression pattern(R"re("Index"\s*:\s*([0-9]+)\s*[,}])re");
            auto matches = pattern.globalMatch(QString::fromUtf8(body));
            if (!index.isDouble() || !matches.hasNext())
                return fail("目标缺少有效图号");
            const auto token = matches.next().captured(1);
            bool ok;
            const quint64 n = token.toULongLong(&ok);
            if (!ok || matches.hasNext() || double(n) != index.toDouble())
                return fail("目标图号无效");
            id = QString::number(n);
            obj.insert("Index", id);
        }
        QList<Target> boxes;
        if (!parseInfo(obj, boxes))
            return fail("AIInfo 目标计数、类别或坐标异常");
    }
    if (message)
        message(id, obj);
    return true;
}

bool Decoder::consumePart(const char *p, int m) {
    quint8 sum = 0;
    for (int i = 3; i < 13; ++i)
        sum += quint8(p[i]);
    if (sum != quint8(p[25 + m]) || quint8(p[26 + m]) != 0xeb || quint8(p[27 + m]) != 0x90 ||
        quint8(p[28 + m]) != 0x0a)
        return fail("JPEG 分片校验或尾标错误");
    const quint64 id = qFromLittleEndian<quint64>(p + 3);
    const quint32 total = qFromLittleEndian<quint32>(p + 11);
    const int count = qFromLittleEndian<quint16>(p + 15);
    const int seq = qFromLittleEndian<quint16>(p + 19);
    const quint32 offset = qFromLittleEndian<quint32>(p + 21);
    if (total > 64 * 1024 * 1024 || total < quint32(count) || total > quint32(count * 4096) || seq >= count ||
        quint64(offset) + m > total)
        return fail("JPEG 长度、片号或偏移异常");
    auto &image = pictures[id];
    if (pictures.size() > 64)
        return fail("同时未完成的图像过多");
    if (image.count && (image.count != count || image.length != total))
        return fail("同一图号存在不同的长度或片数");
    image.length = total;
    image.count = count;
    const QByteArray payload(p + 25, m);
    const auto old = image.pieces.constFind(seq);
    if (old != image.pieces.cend()) {
        if (old->offset == offset && old->payload == payload)
            return true;
        return fail("同号分片内容冲突");
    }
    image.actual += m;
    held += m;
    if (image.actual > total || held > 128 * 1024 * 1024 || ++heldPieces > 131072)
        return fail("分片缓存超限");
    image.pieces.insert(seq, {offset, payload});
    if (image.pieces.size() < count)
        return true;
    auto list = image.pieces.values();
    std::sort(list.begin(), list.end(), [](const Part &a, const Part &b) { return a.offset < b.offset; });
    QByteArray jpeg;
    jpeg.reserve(image.actual);
    for (const auto &piece : list) {
        if (piece.offset != jpeg.size())
            return fail("分片交叠或缺失");
        jpeg += piece.payload;
    }
    if (jpeg.size() != total || imageSize(jpeg).isEmpty())
        return fail("JPEG 长度或尺寸无效");
    held -= image.actual;
    heldPieces -= count;
    pictures.remove(id);
    // Several devices interleave images. Discard only exact retransmissions,
    // without suppressing an out-of-order image or a reused ID with new bytes.
    const auto identity = qMakePair(id, QCryptographicHash::hash(jpeg, QCryptographicHash::Sha256));
    if (recentImages.contains(identity))
        return true;
    recentImages.append(identity);
    if (recentImages.size() > 8)
        recentImages.removeFirst();
    if (picture)
        picture(QString::number(id), jpeg);
    return true;
}

bool Decoder::feed(const QByteArray &chunk) {
    if (!error.isEmpty())
        return false;
    buffer += chunk;
    qsizetype pos = 0;
    while (buffer.size() - pos >= 7) {
        const char *p = buffer.constData() + pos;
        const qsizetype available = buffer.size() - pos;
        const quint16 magic = qFromBigEndian<quint16>(p);
        const int type = quint8(p[2]);
        if (magic == 0xeb90 && type == 0x0d) {
            if (available < 25)
                break;
            const int n = qFromLittleEndian<quint16>(p + 17);
            if (n < 1 || n > 4096)
                return fail("JPEG 分片超出 1–4096 字节");
            if (available < n + 29)
                break;
            if (!consumePart(p, n))
                return false;
            pos += n + 29;
        } else if (magic == 0xec91 || magic == 0xeb92) {
            const quint32 n = qFromBigEndian<quint32>(p + 3);
            const bool isJson = magic == 0xec91;
            if (isJson && type == 0x12 && n != 0 && n != 2)
                return fail("8089 ACK 长度无效");
            if (n > (isJson ? 4u : 20u) * 1024 * 1024)
                return fail("8089 消息超过大小限制");
            const qsizetype size = n + (isJson ? 7 : 18);
            if (available < size)
                break;
            if (isJson) {
                if (!consumeJson(type, QByteArray(p + 7, n)))
                    return false;
            } else if (type == 4) {
                // Alarm snapshot integrity only covers the seven-byte header, not the image.
                quint8 sum = 0;
                for (int i = 0; i < 7; ++i)
                    sum += quint8(p[i]);
                if (sum != quint8(p[15 + n]) || quint8(p[16 + n]) != 0xfb ||
                    quint8(p[17 + n]) != 0x92)
                    return fail("EB 92 告警图校验或尾标错误");
                // The extension bytes have no confirmed frame index. Never pair with AIInfo.
                const QByteArray jpeg(p + 15, n);
                if (imageSize(jpeg).isEmpty())
                    return fail("EB 92 告警图格式或尺寸无效");
                if (snapshot)
                    snapshot(jpeg);
            }
            pos += size;
        } else
            return fail("未识别的数据头，请核对端口和输入格式");
        ++packets;
    }
    buffer.remove(0, pos);
    return true;
}

static bool validSize(const QSize &s) {
    return !s.isEmpty() && qint64(s.width()) * s.height() <= 200000000 && s.width() <= 65535 &&
           s.height() <= 65535;
}

QSize imageSize(const QByteArray &jpeg) {
    if (!jpeg.startsWith("\xff\xd8") || !jpeg.endsWith("\xff\xd9"))
        return {};
    QBuffer buffer;
    buffer.setData(jpeg);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "jpeg");
    auto size = reader.size();
    return validSize(size) ? size : QSize();
}

QImage preview(const Frame &frame) {
    QBuffer data;
    QImageReader reader;
    if (frame.path.isEmpty()) {
        data.setData(frame.jpeg);
        data.open(QIODevice::ReadOnly);
        reader.setDevice(&data);
    } else
        reader.setFileName(frame.path);
    reader.setFormat("jpeg");
    const QSize size = reader.size();
    if (!validSize(size) || size != frame.size)
        return {};
    if (size.width() > 3200 || size.height() > 3200)
        reader.setScaledSize(size.scaled(3200, 3200, Qt::KeepAspectRatio));
    return reader.read();
}

bool writeFile(const QString &path, const QByteArray &data, bool newOnly) {
    if (newOnly) {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return false;
        if (f.write(data) == data.size() && f.flush())
            return true;
        f.remove();
        return false;
    }
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

QByteArray annotations(const Frame &f, TxtFormat format) {
    QByteArray result;
    int i = 0;
    for (const auto &t : f.targets) {
        auto r = t.bounds;
        if (format == TxtFormat::TvmsCoordinates) {
            // TVMS pads the index to three columns and coordinates to four, all
            // left-aligned. The trailing space and LF are part of each record.
            result += QStringLiteral("index=%1_left=%2_top=%3_right=%4_bottom=%5 \n")
                          .arg(i++, -3)
                          .arg(r.x(), -4)
                          .arg(r.y(), -4)
                          .arg(r.right() + 1, -4)
                          .arg(r.bottom() + 1, -4)
                          .toLatin1();
            continue;
        }
        result += QString("index=%1  _left=%2_top=%3_right=%4_bottom=%5")
                      .arg(i++)
                      .arg(r.x())
                      .arg(r.y())
                      .arg(r.right() + 1)
                      .arg(r.bottom() + 1)
                      .toUtf8();
        if (t.label >= 0)
            result += " class=" + QByteArray::number(t.label);
        result += '\n';
    }
    return result;
}

static QString quote(QString s) {
    if (!s.isEmpty() && QString("=-+@\t\r\n").contains(s.front()))
        s.prepend('\'');
    return '"' + s.replace("\"", "\"\"") + '"';
}

QByteArray csv(const QList<Frame> &frames) {
    QByteArray out = QByteArray::fromHex("efbbbf");
    out += QStringLiteral("图号,图像,框序号,类别,左,上,右,下,跟踪,丢失,备注\r\n").toUtf8();
    for (const auto &f : frames) {
        const auto prefix = quote(f.id) + "," + quote(f.name) + ",";
        if (f.targets.isEmpty())
            out += (prefix + ",,,,,,,," + quote(f.note) + "\r\n").toUtf8();
        int i = 0;
        for (const auto &t : f.targets) {
            const auto r = t.bounds;
            const auto line = QString("%1,%2,%3,%4,%5,%6,%7,%8,")
                                  .arg(++i)
                                  .arg(t.label < 0 ? QString() : QString::number(t.label))
                                  .arg(r.x())
                                  .arg(r.y())
                                  .arg(r.right() + 1)
                                  .arg(r.bottom() + 1)
                                  .arg(int(t.tracked))
                                  .arg(int(t.lost));
            out += (prefix + line + quote(f.note) + "\r\n").toUtf8();
        }
    }
    return out;
}

static QString frameId(const QString &stem) {
    static const QRegularExpression number("^([0-9]+)(?:[-_]|$)");
    const auto value = number.match(stem).captured(1);
    bool ok;
    const auto n = value.toULongLong(&ok);
    return ok ? QString::number(n) : QString();
}

static void loadText(Frame &frame, const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 2097152) {
        frame.note = "标注无法读取或超过 2 MiB";
        return;
    }
    frame.hasInfo = true;
    // V2.7 writes a space before _top. Accept horizontal separators, never join lines.
    static const QRegularExpression coords(
        R"(_left=(\d+)[ \t]*_top=(\d+)[ \t]*_right=(\d+)[ \t]*_bottom=(\d+)(?!\d))",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression category(R"((?:^|[^a-z])class(?:_?id)?\s*=\s*(\d+)\b)",
                                             QRegularExpression::CaseInsensitiveOption);
    int skipped = 0;
    for (const auto &line : QString::fromUtf8(file.read(2097153)).split('\n')) {
        if (line.trimmed().isEmpty())
            continue;
        const auto match = coords.match(line);
        if (!match.hasMatch() || frame.targets.size() >= 4096) {
            ++skipped;
            continue;
        }
        auto value = [](const QString &s) {
            bool ok;
            int result = s.toInt(&ok);
            return ok ? result : -1;
        };
        int x = value(match.captured(1)), y = value(match.captured(2));
        int r = value(match.captured(3)), b = value(match.captured(4));
        if (x < 0 || y < 0 || r <= x || b <= y || r > frame.size.width() || b > frame.size.height()) {
            ++skipped;
            continue;
        }
        Target target;
        target.bounds = QRect(x, y, r - x, b - y);
        target.label = value(category.match(line).captured(1));
        frame.targets << target;
    }
    if (skipped)
        frame.note = QString("跳过 %1 行无效或超限标注").arg(skipped);
}

QList<Frame> openFolder(const QString &path) {
    QList<Frame> frames;
    QMap<QString, QStringList> exact, byId;
    QMap<QString, int> imageCounts;
    const auto files = QDir(path).entryInfoList(QDir::Files | QDir::NoSymLinks | QDir::Readable, QDir::Name);
    for (const auto &file : files) {
        const auto ext = file.suffix().toLower();
        const auto stem = file.completeBaseName(), id = frameId(stem);
        if (ext == "txt") {
            exact[stem] << file.absoluteFilePath();
            // Standalone records may belong to a prior session which reused this ID.
            // Only match these sidecars by identical filenames, never by ID alone.
            if (!id.isEmpty() && !stem.startsWith(id + "_48mtarget_"))
                byId[id] << file.absoluteFilePath();
        } else if (ext == "jpg" || ext == "jpeg") {
            ++imageCounts[id];
            ++imageCounts["s:" + stem];
        }
    }
    qsizetype total = 0;
    for (const auto &file : files) {
        const auto ext = file.suffix().toLower();
        if (ext != "jpg" && ext != "jpeg")
            continue;
        const auto stem = file.completeBaseName();
        Frame frame;
        frame.path = file.absoluteFilePath();
        frame.name = file.fileName();
        frame.id = frameId(stem);
        frame.size = QImageReader(frame.path, "jpeg").size();
        if (!validSize(frame.size)) {
            frame.note = "图像格式或尺寸无效";
        } else if (total >= 200000) {
            frame.note = "目录标注达到上限，请分批导入";
        } else if (exact.value(stem).size() == 1 && imageCounts.value("s:" + stem) == 1) {
            loadText(frame, exact.value(stem).first());
        } else if (byId.value(frame.id).size() == 1 && imageCounts.value(frame.id) == 1) {
            loadText(frame, byId.value(frame.id).first());
        } else if (exact.contains(stem) || byId.contains(frame.id))
            frame.note = "配对冲突";
        else
            frame.note = "无同帧标注";
        total += frame.targets.size();
        frames << frame;
    }
    std::stable_sort(frames.begin(), frames.end(),
                     [](const Frame &a, const Frame &b) { return a.id.toULongLong() < b.id.toULongLong(); });
    return frames;
}

} // namespace tofu

QJsonObject TofuPage::unpack(const QString &file, const QString &destination) {
    using namespace tofu;
    auto fail = [](const QString &issue) -> QJsonObject { return {{"issue", issue}}; };
    const QFileInfo src(file), dst(destination);
    if (src.isSymLink() || !src.isFile() || src.size() < 1 || src.size() > 134217728)
        return fail("请选择不超过 128 MiB 的非空普通数据文件");
    if (destination.isEmpty() || dst.exists() || dst.isSymLink() || !dst.dir().exists())
        return fail("请指定尚未创建的输出目录，父目录必须存在");
    QFile input(file);
    if (!input.open(QIODevice::ReadOnly))
        return fail("回放文件无法打开");
    QTemporaryDir tmp(dst.dir().absoluteFilePath(".replay-XXXXXX"));
    if (!tmp.isValid())
        return fail("无法创建临时目录");
    QMap<QString, QSize> saved;
    QMap<QString, QList<Target>> records;
    qsizetype snapshots = 0, count = 0, parsed = 0;
    Decoder reader;
    QString problem;
    auto save = [&](const QString &id, const QByteArray &jpeg) {
        if (!problem.isEmpty())
            return;
        if (saved.contains(id) || saved.size() >= 4096) {
            problem = "图像重复或超过 4096 张";
            return;
        }
        if (!writeFile(tmp.filePath(id + ".jpg"), jpeg))
            problem = "无法写入图像";
        saved.insert(id, imageSize(jpeg));
    };
    reader.picture = save;
    reader.snapshot = [&](const QByteArray &jpeg) { save(QString("snapshot_%1").arg(++snapshots), jpeg); };
    reader.message = [&](const QString &id, const QJsonObject &obj) {
        if (id.isEmpty() || !problem.isEmpty())
            return;
        if (records.contains(id) || records.size() >= 8192) {
            problem = "标注图号重复或数量超限";
            return;
        }
        QList<Target> targets;
        if (!parseInfo(obj, targets)) {
            problem = "目标格式错误";
            return;
        }
        parsed += targets.size();
        if (parsed > 65536) {
            problem = "标注总数超限";
            return;
        }
        records.insert(id, targets);
    };
    qint64 size = src.size();
    while (size > 0) {
        const auto data = input.read(qMin<qint64>(size, 262144));
        if (data.isEmpty())
            return fail("读取中断");
        size -= data.size();
        if (!reader.feed(data))
            return fail(reader.error);
        if (!problem.isEmpty())
            return fail(problem);
    }
    if (!input.atEnd() || !reader.complete() || saved.isEmpty())
        return fail("无完整图像、数据截断或分片缺失");
    for (auto it = records.cbegin(); it != records.cend(); ++it) {
        if (!saved.contains(it.key()))
            continue;
        Frame frame;
        frame.targets = it.value();
        if (!inside(saved.value(it.key()), frame.targets))
            return fail("目标框越界");
        if (!writeFile(tmp.filePath(it.key() + ".txt"), annotations(frame)))
            return fail("无法写入标注");
        count += it.value().size();
    }
    if (!QDir().rename(tmp.path(), dst.absoluteFilePath()))
        return fail("无法创建输出目录，目标可能已存在");
    tmp.setAutoRemove(false);
    return {{"images", int(saved.size())}, {"boxes", int(count)}};
}
