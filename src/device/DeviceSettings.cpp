#include "DeviceSettings.h"
#include "DeviceWire.h"
#include "desk/Language.h"
#include <QDateTime>
#include <QtEndian>

namespace CameraWire {
bool Setting::writable() const {
    if (!writeCode || fields.isEmpty())
        return false;
    for (const auto &f : fields) {
        if (f.value < f.low || f.value > f.high || (!f.choices.isEmpty() && !f.choices.contains(f.value)))
            return false;
    }
    return true;
}

// Only validated replies are passed in. Unmapped or unsupported values are shown read-only.
Setting decode(int query, const QByteArray &p, int algorithm) {
    Setting r;
    if (p.isEmpty())
        return r;
    auto byte = [&](int i) { return int(quint8(p.at(i))); };
    auto u16 = [&](int i) { return number(p, i); };
    auto i32 = [&](int i) { return qFromBigEndian<qint32>(p.constData() + i); };
    auto value = [&](const QString &name, int n, int low = 0, int high = 65535) {
        r.fields.append(Field{name, n, low, high, {}});
    };
    auto choice = [&](const QString &name, int n, const QMap<int, QString> &options) {
        r.fields.append(Field{name, n, 0, 65535, options});
    };
    const QMap<int, QString> onOff{{0, "关"}, {1, "开"}};
    switch (query) {
    case 0x0E05:
        r.detail = pretty(inspect(encode(query, p)));
        break;
    case 0x0B1E: {
        r.writeCode = 0x0B1F;
        QMap<int, QString> options;
        for (int i = 1; i <= 8; ++i)
            options.insert(i, model(i));
        choice("当前模型", byte(1) & 15, options);
        r.detail = ui::text("波段  ") + ui::codedCaption(band(byte(1) >> 4)) +
                   ui::text("\n写入只发送所选算法的低位编号。部分双机固件会把 01 和 02 解释为波段切换。");
        break;
    }
    case 0x0B09:
        r.writeCode = 0x0B0A;
        choice("工作模式", byte(1),
               {{0, "关闭 AI"},
                {2, "目标识别"},
                {3, "自动跟踪"},
                {4, "动目标跟踪"},
                {5, "框选 / 波门跟踪"},
                {6, "点选跟踪"}});
        for (const auto &name : {"中心 X", "中心 Y", "宽度", "高度"})
            value(name, 0);
        r.detail = "后四项是待发送的图像像素坐标，设备只返回模式。关闭 AI、目标识别和自动跟踪时坐标置零。";
        break;
    case 0x0B05: {
        r.writeCode = 0x0B06;
        const auto names = labels(algorithm);
        for (int i = 0; i < 4; ++i)
            choice(ui::text("第 %1 项  %2").arg(i + 1).arg(ui::text(names.value(i))), (byte(1) >> i) & 1, onOff);
        if (byte(1) & 0xf0)
            r.writeCode = 0;
        r.detail = ui::text("掩码  0x") + hex(byte(1)) +
                   ui::text("    ·    名称按最近一次查询到的模型显示，与 8089 的 Class 不直接对应。");
        break;
    }
    case 0x0B34: {
        r.writeCode = 0x0B35;
        const QStringList names = {"SOT 模式",   "最小像素阈值", "最大像素阈值", "速度 / 视场比",
                                   "云台协议",   "静态参数 1",   "静态参数 2",   "识别阈值",
                                   "扩展参数 9", "扩展参数 10"};
        for (int i = 0; i < (p.size() - 1) / 2; ++i)
            value(names.at(i), u16(1 + i * 2));
        r.detail = "按设备返回的 8 项或 10 项原始整数原长写回。";
        break;
    }
    case 0x0B13:
    case 0x0B29:
    case 0x0B31:
    case 0x0B38: {
        QStringList names{"设备地址", "子网掩码", "默认网关", "第四段"};
        if (query != 0x0B13)
            names[0] = query == 0x0B29   ? "串口服务器地址"
                       : query == 0x0B31 ? "激光测距 IP 地址"
                                         : "激光补光 IP 地址";
        int n = 0;
        QStringList lines;
        for (int i = 0; i < p.size() && n < 4;) {
            const int count = byte(i);
            lines << ui::text(names.at(n++)) + "    " + QString::fromLatin1(p.mid(i + 1, count)).trimmed();
            if (query != 0x0B13)
                break;
            i += 1 + count;
        }
        r.detail = lines.join('\n');
        break;
    }
    case 0x0B0D:
        r.writeCode = 0x0B0E;
        value("连续帧差数", byte(1), 0, 200);
        value("变焦有效区域", byte(2), 0, 100);
        value("最小调焦像素", byte(4) + ((byte(8) & 240) << 4), 0, 4095);
        value("最大调焦像素", 2 * (byte(5) + ((byte(8) & 15) << 8)), 0, 8190);
        value("重捕间隔", byte(6), 0, 60);
        choice("自动变焦", byte(7), onOff);
        r.detail = "最大调焦像素应为偶数。第三字节沿用设备回包。";
        break;
    case 0x0B10:
        r.writeCode = 0x0B0F;
        value("同步到本地时间", 0, 0, 1);
        r.detail =
            ui::text("设备时间  ") + QString::fromLatin1(p.mid(1, 14)) +
            ui::text("\n将值改为 1 并确认，按本机时区设置时间。");
        break;
    case 0x0B11: {
        r.writeCode = 0x0B12;
        const QStringList names{"启动帧数", "最大速度", "差分系数", "运动系数", "积分系数"};
        for (int i = 0; i < 5; ++i)
            value(names.at(i), u16(3 + i * 2));
        break;
    }
    case 0x0B17: {
        auto le = [&](int i) { return qFromLittleEndian<qint32>(p.constData() + i); };
        QStringList zones;
        for (int z = 0; z < 3; ++z) {
            int base = 1 + z * 76;
            QStringList points;
            if (le(base) == 1) {
                for (int j = base + 4; j < base + 76 && le(j) > 0; j += 12)
                    points << QString("(%1, %2)").arg(le(j + 4)).arg(le(j + 8));
            }
            zones << ui::text("区域 %1    ").arg(z + 1) +
                         (points.size() >= 3 ? points.join("  ") : ui::text("无有效多边形"));
        }
        r.detail = zones.join('\n');
        break;
    }
    case 0x0B20:
        r.writeCode = 0x0B1B;
        choice("画中画", byte(1),
               {{0x10, "大图红外"}, {0, "大图可见光"}, {2, "全图可见光"}, {1, "全图红外"}, {3, "融合显示"}});
        break;
    case 0x0B21: {
        r.writeCode = 0x0B22;
        value("原点 X", qint16(u16(1)), -32768, 32767);
        value("原点 Y", qint16(u16(3)), -32768, 32767);
        value("X 缩放 × 10000", i32(9), -2147483647, 2147483647);
        value("Y 缩放 × 10000", i32(13), -2147483647, 2147483647);
        const QStringList names{"左上 X", "左上 Y", "右下 X", "右下 Y"};
        for (int i = 0; i < 4; ++i)
            value(names.at(i), qint16(u16(17 + i * 2)), -32768, 32767);
        r.detail = ui::text("当前倍率  %1 × %2，两个未解释字段原样保留。")
                       .arg(i32(9) / 10000., 0, 'f', 4)
                       .arg(i32(13) / 10000., 0, 'f', 4);
        break;
    }
    case 0x0B23:
    case 0x0B40:
    case 0x0B42:
        r.writeCode = query + 1;
        choice(commandName(query), byte(1), onOff);
        break;
    case 0x0B25:
    case 0x0B27:
    case 0x0B44:
        r.writeCode = query + 1;
        value(ui::text(commandName(query)) + (ui::english() ? " · " : "") + ui::text("原值"), byte(1), 0, 255);
        r.detail = "设备专用原始数值，含义按对应固件确认。";
        break;
    case 0x0D08:
        r.writeCode = 0x0D09;
        for (int i = 0; i < 3; ++i)
            value(ui::text("串口参数 %1").arg(i + 1), byte(i + 2), 0, 255);
        value("云台 ID", byte(5) & 15, 0, 15);
        value("相机 ID", byte(5) >> 4, 0, 15);
        break;
    case 0x0E0E:
        r.writeCode = 0x0E0F;
        choice("分辨率", byte(4), {{0, "1080P"}, {1, "720P"}, {2, "PAL D1"}, {3, "1440P"}});
        value("码率", u16(7));
        choice("编码", byte(9), {{0, "H.264"}, {1, "H.265"}});
        r.detail = "修改可能导致视频断开。前十字节内未知项沿用设备回包。";
        break;
    case 0x0C08:
        r.detail = ui::text("变倍 %1 倍，水平 %2°，俯仰 %3°")
                       .arg(u16(0) / 100.)
                       .arg(i32(2) / 100.)
                       .arg(i32(6) / 100.);
        break;
    case 0x0C02:
        if (byte(5) == 0)
            r.detail = ui::text("斜距 %1 米").arg(quint32(i32(14)) / 10.);
        break;
    default:
        break;
    }
    return r;
}

QByteArray pack(int query, const QByteArray &response, const QList<int> &v) {
    QByteArray p;
    auto put32 = [&](int x) { p += be16(quint32(x) >> 16) + be16(x); };
    switch (query) {
    case 0x0B09:
        p += char(v[0]);
        for (int i = 1; i < 5; ++i)
            p += be16(v[0] <= 3 ? 0 : v[i]);
        break;
    case 0x0B05:
        p += char(v[0] + 2 * v[1] + 4 * v[2] + 8 * v[3]);
        p += char(0);
        break;
    case 0x0B0D:
        if ((v[3] & 1) || v[2] > v[3])
            return {};
        p += char(v[0]);
        p += char(v[1]);
        p += response.at(3);
        p += char(v[2]);
        p += char(v[3] >> 1);
        p += char(v[4]);
        p += char(v[5]);
        p += char(((v[2] >> 8) << 4) | (v[3] >> 9));
        p += QByteArray(4, 0);
        break;
    case 0x0B10:
        if (v[0])
            p = QDateTime::currentDateTime().toString("yyyyMMddHHmmss").toLatin1();
        break;
    case 0x0B11:
    case 0x0B34:
        for (int x : v)
            p += be16(x);
        if (query == 0x0B11)
            p = QByteArray(2, 0) + p + QByteArray(2, 0);
        break;
    case 0x0B21:
        p += be16(v[0]) + be16(v[1]) + response.mid(5, 4);
        put32(v[2]);
        put32(v[3]);
        for (int i = 4; i < 8; ++i)
            p += be16(v[i]);
        break;
    case 0x0D08:
        for (int i = 0; i < 3; ++i)
            p += char(v[i]);
        p += char(v[3] | (v[4] << 4));
        p += char(1);
        break;
    case 0x0E0E:
        p = response.mid(1, 10) + QByteArray(8, 0);
        p[3] = char(v[0]);
        p[6] = char(v[1] >> 8);
        p[7] = char(v[1]);
        p[8] = char(v[2]);
        break;
    case 0x0B1E:
    case 0x0B20:
    case 0x0B23:
    case 0x0B25:
    case 0x0B27:
    case 0x0B40:
    case 0x0B42:
    case 0x0B44:
        p += char(v[0]);
        break;
    default:
        break;
    }
    return p;
}

bool testSettings() {
    if (pack(0x0B05, {}, {1, 0, 1, 0}).toHex() != "0500")
        return false;
    if (pack(0x0B09, {}, {2, 1, 2, 3, 4}).toHex() != "020000000000000000")
        return false;
    if (pack(0x0D08, {}, {1, 2, 3, 4, 5}).toHex() != "0102035401")
        return false;
    for (const auto &pair : QList<QPair<int, int>>{
             {0x0B34, 17}, {0x0B34, 21}, {0x0B21, 25}, {0x0B11, 15}, {0x0E0E, 19}, {0x0B0D, 13}}) {
        QByteArray raw(pair.second, 0);
        if (pair.first == 0x0B0D)
            raw = QByteArray::fromHex("0001010250A001011100000000");
        if (pair.first == 0x0B21)
            raw = QByteArray::fromHex("00FFFF00020007000800002710FFFFD8F00004000500060007");
        const auto def = decode(pair.first, raw, 0);
        QList<int> values;
        for (const auto &f : def.fields)
            values << f.value;
        if (pack(pair.first, raw, values) != raw.mid(1))
            return false;
    }
    return true;
}
} // namespace CameraWire
