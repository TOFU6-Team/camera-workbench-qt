#include "FleetCsv.h"
#include "Language.h"
#include <algorithm>

namespace FleetCsv {
namespace {
constexpr int maxRows = 2000;
constexpr int maxBytes = 8 * 1024 * 1024;
constexpr int maxLine = 64 * 1024;
constexpr int maxCell = 2048;

// Public column captions from the three original initData() methods, in database order.
// These tables do not use the shorter XLS captions or quoted CSV fields.
struct Layout {
    QString zh, en;
    int count, model, address, login, enabled, ai, direction;
};

const Layout *layout(const QString &kind) {
    static const Layout camera{
        "编号,名称,录像机,厂家,产品代号,公网,AI端口,Json端口,设备地址,配置文件,视频文件,主码流地址,"
        "子码流地址,"
        "经纬度,地图,X坐标,Y坐标,用户姓名,用户密码,启用,最大范围,最大倍率,最小焦距,云台零点,云台编号,"
        "机芯类型,云台方向",
        "NO.,Name,Recorder,Manufacture,Device Code,External,AI Port,Json Port,OnvifAddr,ProfileToken,"
        "VideoSource,Main Stream,Sub Stream,Location,Map,IpcX,IpcY,User Name,Password,Activate,"
        "Max Coverage Distance,Max Zoom Num,Min FocalLen,PTZ Zero Point,PTZ No.,Camera Type,Direction",
        27,
        4,
        8,
        17,
        19,
        6,
        26};
    static const Layout recorder{
        "编号,设备名称,设备类型,设备地址,用户姓名,用户密码,启用,备注",
        "NO.,Device Name,Device Type,Device Address,User Name,User Password,Start Using,Remarks",
        8,
        2,
        3,
        4,
        6,
        -1,
        -1};
    static const Layout search{
        "编号,名称,产品代号,公网,IP地址,AI端口,Json端口,经纬度,地图,X坐标,Y坐标,用户姓名,用户密码,启用,"
        "最大范围,最大倍率,最小焦距,云台零点,云台编号,云台方向",
        "NO.,Name,Device Code,External,Ip address,AI Port,Json Port,Location,Map,IpcX,IpcY,"
        "User Name,Password,Activate,Max Coverage Distance,Max Zoom Num,Min FocalLen,PTZ Zero Point,PTZ "
        "No.,Direction",
        20,
        2,
        4,
        11,
        13,
        5,
        19};
    return kind == "IPC" ? &camera : kind == "NVR" ? &recorder : kind == "GSS" ? &search : nullptr;
}

QString wrongKind() {
    return ui::text("CSV 仅支持单类摄像机、录像机或广域光电搜索器档案。");
}

QString tooLarge() {
    return ui::text("CSV 需要 1 至 2000 条档案，文件最大为 8 MiB。");
}

QString atLine(int line, const QString &error) {
    return ui::text("CSV 第 %1 行。%2").arg(QString::number(line), error);
}

bool unsignedInt(const QString &cell, int &value) {
    if (cell.isEmpty() || cell.size() > 10)
        return false;
    for (QChar c : cell)
        if (c < '0' || c > '9')
            return false;
    bool ok = false;
    value = cell.toInt(&ok);
    return ok;
}

// No quoting or escaping in the original reader. Check Unicode equivalents of
// spreadsheet formula prefixes without normalizing the actual exported text.
bool safeCell(const QString &cell) {
    if (cell.isEmpty())
        return true;
    if (cell.size() > maxCell || !cell.isValidUtf16() || cell != cell.trimmed())
        return false;
    for (QChar c : cell) {
        if (c == ',' || c == '"' || c == '\'' || c == '\\' || c == ';' ||
            c.category() == QChar::Other_Control || c.category() == QChar::Other_Format ||
            c.category() == QChar::Separator_Line || c.category() == QChar::Separator_Paragraph)
            return false;
    }
    const auto folded = cell.normalized(QString::NormalizationForm_KC).trimmed();
    return !folded.isEmpty() && !QStringLiteral("=+-@'−").contains(folded.front());
}

// Restrict address fields to a canonical literal IPv4 and a simple public path.
// In particular, QUrl alone could normalize a non-canonical numeric host.
bool publicUrl(const QString &text, const QString &ip, bool service) {
    static const QRegularExpression urlShape(
        R"(\A(?:https?|rtsps?)://([0-9.]+)(?::[0-9]{1,5})?(?:/[\p{L}\p{M}\p{N}_./~-]*)?\z)",
        QRegularExpression::CaseInsensitiveOption);
    const auto match = urlShape.match(text);
    if (!match.hasMatch() || match.captured(1) != ip)
        return false;
    const QUrl url(text, QUrl::StrictMode);
    const QString path = url.path();
    const auto parts = path.split('/');
    if (!url.isValid() || url.host() != ip || url.port(1) <= 0 || path.contains("//") ||
        parts.contains("..") || parts.contains("."))
        return false;
    return !service || Profile::validOnvif(ip, text);
}

// Shared preflight for input and output. Only return a validated public projection.
QString project(const Layout &spec, const QString &kind, const QStringList &cells, Profile &p, int &id) {
    for (int i = 0; i < cells.size(); ++i) {
        const auto &value = cells.at(i);
        if (!safeCell(value))
            return ui::text("第 %1 列含分隔符、引号、转义、首尾空格、公式或超长内容。").arg(i + 1);
        if (kind == "IPC" && (i == spec.address || i == 11 || i == 12))
            continue;
        static const QRegularExpression link(R"(\A(?:file|data|javascript|vbscript|ftp|ssh|https?|rtsps?):)",
                                             QRegularExpression::CaseInsensitiveOption);
        if (value.contains("://") || value.startsWith("//") || value.contains(link))
            return ui::text("第 %1 列不能含链接。").arg(i + 1);
    }
    if (!unsignedInt(cells.at(0), id))
        return ui::text("档案编号应为非负整数。");
    p.kind = kind;
    p.name = cells.at(1);
    p.ip = cells.at(spec.address);
    p.model = cells.at(spec.model);
    const auto &flag = cells.at(spec.enabled);
    if (flag != "true" && flag != "false")
        return ui::text("启用列只能填写 true 或 false。");
    p.enabled = flag == "true";
    if (kind == "NVR") {
        p.note = cells.at(7);
    } else {
        if (!unsignedInt(cells.at(spec.ai), p.control) || !unsignedInt(cells.at(spec.ai + 1), p.data) ||
            p.control < 1 || p.control > 65535 || p.data < 1 || p.data > 65535)
            return ui::text("AI 端口和 Json 端口须为 1 至 65535 的整数。");
        const auto &direction = cells.at(spec.direction);
        if (direction == "正向" || direction == "No Flip")
            p.scanDirection = 0;
        else if (direction == "反向" || direction == "Flip")
            p.scanDirection = 1;
        else if (!direction.isEmpty())
            return ui::text("云台方向仅支持原版的正向、反向或留空。");
    }
    if (kind == "IPC") {
        p.recorderName = cells.at(2);
        p.vendor = cells.at(3);
        p.main = cells.at(11);
        p.sub = cells.at(12);
        if (p.ip.contains(':')) {
            p.onvifEndpoint = p.ip;
            p.ip = QUrl(p.onvifEndpoint, QUrl::StrictMode).host();
        }
        if ((!p.onvifEndpoint.isEmpty() && !publicUrl(p.onvifEndpoint, p.ip, true)) ||
            (!p.main.isEmpty() && !publicUrl(p.main, p.ip, false)) ||
            (!p.sub.isEmpty() && !publicUrl(p.sub, p.ip, false)))
            return ui::text("请核对同一 IPv4 下的服务和码流地址，移除用户信息、查询参数、片段和转义。");
    }
    return ui::text(p.validate());
}
} // namespace

QStringList columns(const QString &kind) {
    const auto *spec = layout(kind);
    if (!spec)
        return {};
    return (ui::english() ? spec->en : spec->zh).split(',');
}

QString describe(const QString &kind) {
    if (!layout(kind))
        return wrongKind();
    QString note;
    if (kind == "IPC")
        note = ui::text(
            "摄像机 27 "
            "列。保留名称、录像机名称、厂家、产品代号、启用、两个端口、设备地址、同机主子码流和云台方向。未设"
            "置 ONVIF 时仅填 IPv4。");
    else if (kind == "NVR")
        note = ui::text("录像机 8 列。只保留名称、设备类型、IPv4、启用和备注。");
    else
        note = ui::text("广域光电搜索器 20 列。只保留名称、产品代号、IPv4、启用、两个端口和云台方向。");
    return note + "\n" +
           ui::text("导入时重新编号。用户名和密码列必须留空，导出时也不写入这两项。分组、定位、设备绑定、控制"
                    "机型等其他设置不转移。备份请用 JSON。") +
           "\n" + ui::text("使用原版中英文表头及 UTF-8 编码。请删除英文逗号、引号、换行、转义和公式。");
}

QString decode(const QByteArray &bytes, const QString &kind, QJsonArray &out) {
    out = {};
    const auto *spec = layout(kind);
    if (!spec)
        return wrongKind();
    if (bytes.isEmpty() || bytes.size() > maxBytes)
        return tooLarge();

    qsizetype start = bytes.startsWith("\xef\xbb\xbf") ? 3 : 0;
    QJsonArray batch;
    QSet<QString> names;
    QSet<int> ids;
    for (int line = 1; start < bytes.size(); ++line) {
        if (line > maxRows + 1)
            return tooLarge();
        auto end = bytes.indexOf('\n', start);
        if (end < 0)
            end = bytes.size();
        auto length = end - start;
        if (end < bytes.size() && length > 0 && bytes.at(end - 1) == '\r')
            --length;
        const auto record = QByteArray::fromRawData(bytes.constData() + start, length);
        start = end + 1;
        if (line == 1) {
            if (record != spec->zh.toUtf8() && record != spec->en.toUtf8())
                return atLine(line, ui::text("表头与所选档案类别或原版列顺序不符。"));
            continue;
        }
        if (record.size() > maxLine || record.count(',') != spec->count - 1)
            return atLine(line, ui::text("需要 %1 列。请检查分隔符、空行、换行或超长行。").arg(spec->count));

        // Work with byte spans until the two credential fields are proven empty.
        // Their contents are never decoded, displayed or included in a Profile.
        QList<QByteArray> spans;
        qsizetype first = 0;
        for (int i = 0; i < spec->count; ++i) {
            const auto last = i + 1 == spec->count ? record.size() : record.indexOf(',', first);
            if ((i == spec->login || i == spec->login + 1) && first != last)
                return atLine(line, ui::text("请先在文件副本中清空用户名和密码两列。"));
            spans.append(QByteArray::fromRawData(record.constData() + first, last - first));
            first = last + 1;
        }
        QStringList cells;
        for (const auto &span : std::as_const(spans)) {
            if (span.size() > 4 * maxCell)
                return atLine(line, ui::text("单列内容过长。"));
            const QString value = QString::fromUtf8(span.constData(), span.size());
            if (value.toUtf8() != span)
                return atLine(line, ui::text("请检查 UTF-8 编码和多余的字节顺序标记。"));
            cells.append(value);
        }
        Profile p;
        int id = 0;
        const auto error = project(*spec, kind, cells, p, id);
        if (!error.isEmpty())
            return atLine(line, error);
        if (names.contains(p.name) || ids.contains(id))
            return atLine(line, ui::text("文件内的名称或编号重复。"));
        names.insert(p.name);
        ids.insert(id);
        batch.append(p.toJson());
    }
    if (batch.isEmpty())
        return tooLarge();
    out = batch;
    return {};
}

QString encode(const QList<Profile> &rows, const QString &kind, QByteArray &out) {
    out.clear();
    const auto *spec = layout(kind);
    if (!spec)
        return wrongKind();
    if (rows.isEmpty() || rows.size() > maxRows)
        return tooLarge();
    auto ordered = rows;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const Profile &a, const Profile &b) { return a.id < b.id; });
    QByteArray buffer("\xef\xbb\xbf");
    buffer += columns(kind).join(',').toUtf8() + '\n';
    QSet<QString> names;
    QSet<int> ids;
    int line = 1;
    for (const auto &p : std::as_const(ordered)) {
        ++line;
        if (p.kind != kind)
            return atLine(line, wrongKind());
        const auto issue = p.validate();
        if (!issue.isEmpty())
            return atLine(line, ui::text(issue));
        QStringList cells;
        cells.resize(spec->count);
        cells[0] = QString::number(p.id == 0 ? line - 1 : p.id);
        cells[1] = p.name;
        cells[spec->model] = p.model;
        cells[spec->address] = p.ip;
        cells[spec->enabled] = p.enabled ? "true" : "false";
        if (kind == "NVR") {
            cells[7] = p.note;
        } else {
            cells[spec->ai] = QString::number(p.control);
            cells[spec->ai + 1] = QString::number(p.data);
            if (p.scanDirection == 0)
                cells[spec->direction] = ui::english() ? "No Flip" : "正向";
            if (p.scanDirection == 1)
                cells[spec->direction] = ui::english() ? "Flip" : "反向";
        }
        if (kind == "IPC") {
            cells[2] = p.recorderName;
            cells[3] = p.vendor;
            if (!p.onvifEndpoint.isEmpty())
                cells[spec->address] = p.onvifEndpoint;
            cells[11] = p.main;
            cells[12] = p.sub;
        }
        Profile projected;
        int id = 0;
        const auto error = project(*spec, kind, cells, projected, id);
        if (!error.isEmpty())
            return atLine(line, error);
        if (names.contains(p.name) || ids.contains(id))
            return atLine(line, ui::text("文件内的名称或编号重复。"));
        names.insert(p.name);
        ids.insert(id);
        buffer += cells.join(',').toUtf8() + '\n';
        if (buffer.size() > maxBytes)
            return tooLarge();
    }
    out = buffer;
    return {};
}
} // namespace FleetCsv
