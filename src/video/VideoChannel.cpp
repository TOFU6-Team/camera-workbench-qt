#include "simulation/Isolation.h"
#include "VideoChannel.h"
#include "PlaybackTools.h"
#include "MjpegDuration.h"
#ifdef Q_OS_WIN
#include "HttpRecording.h"
#endif

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QPointer>
#include <QStandardPaths>
#include <QSettings>
#include <QUrl>
#include <QHash>
#include <QRegularExpression>
#include <QUuid>
#include <QtEndian>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <fcntl.h>
#include <io.h>
#endif

namespace media {
namespace {
// FFmpeg 4.4 rejects the ffconcat "option" directive and has a different RTSP timeout key.
// Probe only the selected local executable, never a camera. Cache by file and modification time.
#ifdef Q_OS_WIN
using playback::burstOption;
using playback::initialBurst;

playback::Features playbackFeatures(const QString &exe) {
    static playback::ToolCache cache;
    return cache.lookup(exe, [&](const QStringList &args) -> QByteArray {
        QProcess probe;
        probe.setProcessEnvironment(toolEnvironment());
        probe.start(exe, args);
        if (!probe.waitForFinished(2500)) {
            probe.kill();
            probe.waitForFinished(500);
            return {};
        }
        if (probe.exitStatus() != QProcess::NormalExit || probe.exitCode() != 0)
            return {};
        return probe.readAllStandardOutput();
    });
}
bool legacyFFmpeg(const QString &exe) { return playbackFeatures(exe).legacy; }
bool supportsInitialBurst(const QString &exe) { return playbackFeatures(exe).burst; }
#else
bool legacyFFmpeg(const QString &exe) {
    static QHash<QString, bool> versions;
    const QString id = exe + QString::number(QFileInfo(exe).lastModified().toMSecsSinceEpoch());
    if (versions.contains(id))
        return versions.value(id);
    QProcess p;
    p.setProcessEnvironment(toolEnvironment());
    p.start(exe, {"-version"});
    if (!p.waitForFinished(2500)) {
        p.kill();
        p.waitForFinished(500);
        return false;
    }
    const auto banner = QString::fromLatin1(p.readAllStandardOutput());
    const bool legacy = QRegularExpression("^ffmpeg version [nN]?[0-4][.]").match(banner).hasMatch();
    versions.insert(id, legacy);
    return legacy;
}

#endif

QString newPath(const QString &folder, int number, const QString &extension, bool alarm) {
    QDir dir(folder);
    if (folder.isEmpty() || !dir.mkpath("."))
        return {};
    const QString name = QString("CH%1-%2-%3.%4")
                             .arg(number, 2, 10, QChar('0'))
                             .arg(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz"),
                                  QUuid::createUuid().toString(QUuid::WithoutBraces).left(8), extension);
    return dir.absoluteFilePath(alarm ? "ALARM-" + name : name);
}

bool createPrivate(QFile &file) {
    if (file.fileName().isEmpty() || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return false;
#ifndef Q_OS_WIN
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        file.remove();
        return false;
    }
#endif
    return true;
}

#ifdef Q_OS_WIN
// Only called on the still-open handle created by openRecording. Never remove
// or truncate a path that might now refer to a different file.
void discardNewRecording(HANDLE handle) {
    FILE_DISPOSITION_INFO disposition{TRUE};
    SetFileInformationByHandle(handle, FileDispositionInfo, &disposition, sizeof(disposition));
}
#endif

// A forced stop can interrupt the muxer. Keep every complete moof/mdat pair.
// Read or resize failures must not be mistaken for a file with no frames.
bool closeFragments(QFile &file, bool &empty, bool manualJpeg = false) {
#ifdef Q_OS_WIN
    MjpegDuration timing;
#else
    Q_UNUSED(manualJpeg)
#endif
    const qint64 total = file.size();
    if (total < 0)
        return false;
    qint64 end = 0, pos = 0;
    bool header = false, fragment = false;
    while (pos + 8 <= total) {
        if (!file.seek(pos))
            return false;
        const QByteArray h = file.read(8);
        if (h.size() != 8)
            return false;
        const quint32 size = qFromBigEndian<quint32>(h.constData());
        if (size < 8 || size > total - pos)
            break;
#ifdef Q_OS_WIN
        if (manualJpeg)
            manualJpeg = timing.observe(file, h, size);
#endif
        pos += size;
        const QByteArray type = h.mid(4);
        if (type == "moov")
            header = true;
        if (type == "moof")
            fragment = true;
        if (header && fragment && type == "mdat" && size > 8) {
            end = pos;
            fragment = false;
        }
        if (type == "mfra" && end > 0 && !fragment)
            end = pos;
    }
    empty = end == 0;
#ifdef Q_OS_WIN
    if (manualJpeg && !empty && end == total)
        return timing.finish(file);
#endif
    return !empty && (end == total || file.resize(end));
}
} // namespace

QProcessEnvironment toolEnvironment() {
    // A parent shell's FFREPORT can cause FFmpeg to persist diagnostics, including URLs.
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("FFREPORT");
    return env;
}

QString tool(const QString &name, const QString &preferred) {
    QStringList dirs;
    if (!preferred.isEmpty()) {
        const QFileInfo info(preferred);
        if (name == "ffmpeg" && info.isFile() && info.isExecutable())
            return info.absoluteFilePath();
        dirs << info.absolutePath();
    }
#ifdef Q_OS_WIN
    const QDir bin(QCoreApplication::applicationDirPath());
    if (bin.dirName().compare("01_Windows", Qt::CaseInsensitive) == 0)
        dirs << QDir::cleanPath(bin.filePath("../03_Resources/video"));
#endif
#ifdef Q_OS_MACOS
    dirs << QCoreApplication::applicationDirPath();
#endif
    if (!dirs.isEmpty()) {
        const QString result = QStandardPaths::findExecutable(name, dirs);
        if (!result.isEmpty())
            return result;
    }
    const auto found = QStandardPaths::findExecutable(name);
#ifdef Q_OS_MACOS
    if (found.isEmpty())
        return QStandardPaths::findExecutable(name,
                                              {"/opt/homebrew/bin", "/usr/local/bin", "/opt/local/bin"});
#endif
    return found;
}

QString selectedDecoder() {
    const auto pref = QSettings().value("video/hardware", "none").toString();
    return QStringList{"auto",    "videotoolbox", "qsv",   "cuda",  "dxva2",
                       "d3d11va", "d3d12va",      "vaapi", "vdpau", "vulkan"}
                   .contains(pref)
               ? pref
               : "none";
}

int selectedImageFlag() {
    const int flag = QSettings().value("video/imageFlag", 0).toInt();
    return flag >= 0 && flag <= 3 ? flag : 0;
}

QString clockText(qint64 ms) {
    qint64 sec = qMax(qint64(0), ms / 1000);
    return QString("%1:%2:%3")
        .arg(sec / 3600, 2, 10, QChar('0'))
        .arg(sec / 60 % 60, 2, 10, QChar('0'))
        .arg(sec % 60, 2, 10, QChar('0'));
}

bool Source::valid() const {
    if (mode == Demo)
        return true;
    if (mode == Local)
        return QFileInfo(location).isFile() && QDir::isAbsolutePath(location);
    const QUrl url(location, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || url.hasFragment() || url.port(1) < 1 ||
        location.toUtf8().size() > 2048 || location.contains('\'') || location.contains('"') ||
        location.contains('\\'))
        return false;
    for (QChar c : location)
        if (c.isSpace() || c.category() == QChar::Other_Control)
            return false;
    const QString decoded = QUrl::fromPercentEncoding(location.toUtf8());
    for (QChar c : decoded)
        if (c.category() == QChar::Other_Control)
            return false;
    if (decoded.count("://") != 1)
        return false;
    if (mode == Http)
        return url.scheme() == "http" || url.scheme() == "https";
    return url.scheme() == "rtsp" || url.scheme() == "rtsps";
}

Source Source::withCredentials(const QString &username, const QString &password) const {
    Source result = *this;
    result.location.clear();
    if ((mode != Tcp && mode != Udp) || !valid() || username.isEmpty() || username.contains(':'))
        return result;
    QUrl url(location, QUrl::StrictMode);
    url.setUserName(username, QUrl::DecodedMode);
    url.setPassword(password, QUrl::DecodedMode);
    // ffconcat quotes the complete URL with single quotes.
    result.location = QString::fromLatin1(url.toEncoded().replace("'", "%27"));
    return result;
}

bool Source::matchesIPv4(const QString &ip) const {
    if (mode == Demo || mode == Local || ip.isEmpty())
        return false;
    const QHostAddress addr(ip);
    if (addr.protocol() != QAbstractSocket::IPv4Protocol || addr.toString() != ip)
        return false;
    // Ignore credentials, port, path and query parameters. Never resolve host names.
    const QUrl url(location, QUrl::StrictMode);
    return url.isValid() && url.host() == ip;
}

QByteArray Source::manifest() const {
    if (mode == Demo || mode == Local)
        return {};
    QByteArray input =
        "ffconcat version 1.0\nfile '" + QUrl(location).toEncoded().replace("'", "%27") + "'\n";
    if (legacy)
        return mode == Http ? input : QByteArray{};
    const auto timeout = QByteArray::number(qBound(500, networkTimeoutMs, 30000) * 1000);
    if (mode == Http)
        input += "option rw_timeout " + timeout + "\n";
    else {
        input += mode == Udp ? "option rtsp_transport udp\n" : "option rtsp_transport tcp\n";
        input += audio ? "option allowed_media_types video+audio\n" : "option allowed_media_types video\n";
        input += "option timeout " + timeout + "\n";
    }
    return input;
}

QStringList Source::arguments(bool record, int segmentSeconds, int clipSeconds) const {
    const bool still = mode == Local && singleFrame && !record;
    // Near the end the requested time can fall after the last video timestamp.
    // Decode a short lead-in so the last frame is still available in that case.
    const qint64 lead = still ? qMin<qint64>(offsetMs, 1000) : 0;
    QStringList args{"-nostdin", "-hide_banner",    "-loglevel", "error", "-threads",
                     "2",        "-filter_threads", "1"};
#ifdef Q_OS_WIN
    // A generated source has a private, otherwise unused QProcess input pipe.
    // Network inputs instead consume a confidential ffconcat manifest there.
    if (record && mode == Demo)
        args[0] = "-stdin";
#endif
    if (!record && mode != Demo && !hardware.isEmpty() && hardware != "none")
        args << "-hwaccel" << hardware;
    // The original Fastest mode bypasses its timestamp wait for live RTSP. The CLI already
    // reads live packets without -re. Restrict decode threading to slices within each frame
    // so a frame need not wait for the next one. Keep codec reordering for B-frames intact.
    const bool direct = imageFlag == 3 && !record && !replay && (mode == Tcp || mode == Udp);
    if (direct)
        args << "-thread_type:v" << "slice";
#ifdef Q_OS_WIN
    if (limitInitialBurst && ((mode == Local && !record && !still) || (mode == Demo && record && !clipSeconds)))
        args << burstOption << initialBurst;
#endif
    if (mode == Demo) {
        args << "-re"
             << "-f"
             << "lavfi"
             << "-i"
             << QString("testsrc2=size=640x360:rate=25,hue=h=%1")
                    .arg(((demoPattern ? demoPattern : channel) - 1) * 73 % 360);
    } else if (mode == Local) {
        if (!still) {
            if (rate == 1.0)
                args << "-re";
            else
                args << "-readrate" << QString::number(rate);
        }
        args << "-protocol_whitelist"
             << "file"
             << "-ss" << QString::number((offsetMs - lead) / 1000., 'f', 3) << "-i" << location;
    } else {
        // Legacy RTSP uses a credential-free URL only. All other network inputs use a pipe.
        QString protocols = mode == Http ? "pipe,http,https,tcp,tls" : "pipe,rtsp,rtsps,tcp,tls";
        if (mode == Udp)
            protocols += ",udp,rtp";
        args << "-protocol_whitelist" << protocols << "-fflags"
             << "+genpts";
        if (legacy && mode != Http) {
            const QUrl url(location, QUrl::StrictMode);
            if (!url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment())
                return {};
            args << "-rtsp_transport" << (mode == Udp ? "udp" : "tcp") << "-stimeout"
                 << QString::number(qBound(500, networkTimeoutMs, 30000) * 1000) << "-i"
                 << QString::fromUtf8(url.toEncoded());
        } else {
            args << "-f"
                 << "concat"
                 << "-safe"
                 << "0"
                 << "-i"
                 << "pipe:0";
        }
    }
    args << "-map" << "0:v:0";
    if (audio) {
        args << "-map" << "0:a:0?" << "-map_metadata:s:a" << "-1"
             << "-c:a" << (record ? "aac" : "pcm_s16le") << "-ar" << "48000" << "-ac" << "2";
        if (!record && rate != 1.)
            args << "-af" << "atempo=" + QString::number(rate);
    } else
        args << "-an";
    args << "-sn"
         << "-dn"
         << "-map_metadata"
         << "-1"
         << "-map_metadata:s:v"
         << "-1"
         << "-map_chapters"
         << "-1";
    if (record) {
        if (mode == Demo) {
            args << "-c:v"
                 << "libx264"
                 << "-threads"
                 << "2"
                 << "-preset"
                 << "ultrafast"
                 << "-tune"
                 << "zerolatency"
                 << "-pix_fmt"
                 << "yuv420p"
                 << "-g"
                 << "25";
        } else {
            args << "-c:v"
                 << "copy";
        }
        args << "-avoid_negative_ts" << "make_zero";
        QString fragmentUs = "750000";
#ifdef Q_OS_WIN
        // Network recorders have no command pipe. Keep the uncommitted tail
        // short when a user stops the process between two key frames.
        if (mode != Demo) {
            fragmentUs = "100000";
            args << "-flush_packets" << "1";
        }
#endif
        if (segmentSeconds > 0) {
            // Same pipe for every segment. No extra RTSP sessions at segment boundaries.
            args << "-f" << "segment" << "-segment_format" << "mp4"
                 << "-segment_time" << QString::number(segmentSeconds) << "-reset_timestamps" << "1"
                 << "-segment_format_options"
                 << ("movflags=+frag_keyframe+empty_moov+default_base_moof:frag_duration=" + fragmentUs)
                 << "-strftime" << "1";
        } else {
            if (clipSeconds > 0)
                args << "-t" << QString::number(clipSeconds);
            args << "-movflags" << "+frag_keyframe+empty_moov+default_base_moof"
                 << "-frag_duration" << fragmentUs << "-f" << "mp4";
        }
        args << "pipe:1";
    } else {
        // Bound AVI interleaving when the optional live audio track goes quiet.
        if (direct && audio)
            args << "-max_interleave_delta" << "100000";
        if (still)
            args << "-frames:v" << "1";
        QString filters;
        if (lead)
            filters = "tpad=stop_mode=clone:stop_duration=1,trim=start=" +
                      QString::number(lead / 1000., 'f', 3) + ",setpts=PTS-STARTPTS,";
        filters += QString("scale=w=min(1280\\,iw):h=min(720\\,ih):force_original_aspect_ratio=decrease:"
                           "force_divisible_by=2:flags=%1")
                       .arg(imageFlag == 1   ? "bicubic"
                            : imageFlag == 2 ? "bilinear"
                                             : "fast_bilinear");
        args << "-vf" << filters;
        if (rgbPreview()) {
            args << "-c:v" << "ppm" << "-threads" << "1" << "-pix_fmt" << "rgb24"
                 << "-flush_packets" << "1" << "-f" << "image2pipe" << "pipe:1";
            return args;
        }
        args << "-c:v"
             << "mjpeg"
             << "-threads"
             << "1"
             << "-q:v"
             << "3"
             << "-pix_fmt"
             << "yuvj420p"
             << "-flush_packets"
             << "1"
             << "-f" << (audio ? "avi" : "image2pipe") << "pipe:1";
    }
    return args;
}

Channel::Channel(QObject *parent) : QObject(parent) {
    alarmStop.setSingleShot(true);
    alarmStop.setTimerType(Qt::PreciseTimer);
    connect(&alarmStop, &QTimer::timeout, this, [this] { finishRecording(true); });
    recorderKill.setSingleShot(true);
    connect(&recorderKill, &QTimer::timeout, this, &Channel::killRecorder);
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, this, [this] {
        shutdown(false, QString("%1 秒未收到画面，请检查网络和视频地址").arg(watchdog.interval() / 1000.));
    });
    connect(&player, &QProcess::readyReadStandardError, this, &Channel::readPlayerError);
    connect(&player, &QProcess::readyReadStandardOutput, this, &Channel::pumpFrames);
    connect(&recorder, &QProcess::readyReadStandardOutput, this, &Channel::pumpMovie);
    connect(&player, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            shutdown(false, "无法启动 FFmpeg");
    });
    connect(&recorder, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            writeError = true;
            finalize();
        }
    });
    connect(&player, &QProcess::finished, this, [this](int code, QProcess::ExitStatus result) {
        if (stopRequested)
            return;
        readPlayerError();
        pumpFrames();
        const bool complete =
            current.mode == Source::Local && frames && code == 0 && result == QProcess::NormalExit;
        if (playerError.isEmpty())
            playerError = "视频中断，请检查地址、权限与编码";
        shutdown(false, complete ? QString() : playerError);
    });
    connect(&recorder, &QProcess::finished, this, [this] {
        recorderKill.stop();
        pumpMovie();
        finalize();
    });
}

Channel::~Channel() {
    stop();
    waitForStop(1500);
}

void Channel::launch(QProcess &process, bool recordMode, int clipSeconds) {
    process.setProcessEnvironment(toolEnvironment());
    if (recordMode)
        process.setStandardErrorFile(QProcess::nullDevice());
    process.start(executable, current.arguments(recordMode, recordMode ? interval : 0, clipSeconds));
    if (process.state() == QProcess::NotRunning)
        return;
    const QByteArray input = current.manifest();
    if (!input.isEmpty())
        process.write(input);
#ifdef Q_OS_WIN
    if (recordMode && current.mode == Source::Demo)
        return;
#endif
    process.closeWriteChannel();
}

bool Channel::start(const Source &source, const QString &program) {
    if (isolation::simulated() && source.mode != Source::Demo && source.mode != Source::Local) {
        emit status(isolation::notice(), true);
        return false;
    }
    if (active() || recording())
        return false;
    if (program.isEmpty() || !source.valid()) {
        emit status(program.isEmpty() ? "未找到 FFmpeg，请先选择可执行文件" : "地址或文件无效", true);
        return false;
    }
    const bool old = source.mode != Source::Demo && legacyFFmpeg(program);
    if (old && (source.mode == Source::Tcp || source.mode == Source::Udp)) {
        const QUrl url(source.location, QUrl::StrictMode);
        if (!url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()) {
            emit status("此版本 FFmpeg 无法隐藏 RTSP 账号或参数，请选用 FFmpeg 5 以上版本", true);
            return false;
        }
    }
    if (old && source.mode == Source::Local && source.rate != 1.) {
        emit status("当前 FFmpeg 仅支持 1 倍速回放", true);
        return false;
    }
    alarmStop.stop();
    alarmPhotoTime.invalidate();
    alarmMovieTime.invalidate();
    stopRequested = false;
    permanentError = false;
    diagnosticTail.clear();
    playerError.clear();
    current = source;
    if (current.imageFlag < 0)
        current.imageFlag = selectedImageFlag();
    if (current.mode == Source::Demo && !current.demoPattern)
        current.demoPattern = source.channel;
    current.legacy = old;
#ifdef Q_OS_WIN
    current.limitInitialBurst = current.mode == Source::Local && !current.singleFrame && !old &&
                                supportsInitialBurst(program);
#endif
    executable = program;
    frames = 0;
    movi = false;
    decoded = 0;
    sound.stop();
    bytes.clear();
    lastFrame.clear();
    lastRgb = {};
    rgb = {};
    previewTime.invalidate();
    // Keep the original frame watchdog grace period for slow initial decodes,
    // and never abort before a longer network timeout selected by the operator.
    watchdog.start(qBound(15000, current.networkTimeoutMs, 30000));
    emit status("正在缓冲…", false);
    if (stopRequested)
        return false;
    launch(player, false);
    return active();
}

void Channel::readPlayerError() {
    // Never forward FFmpeg output to the GUI or journal. It can contain credentials.
    const auto line = diagnosticTail + player.readAllStandardError().toLower();
    if (stopRequested || permanentError)
        return;
    // FFmpeg can split a single diagnostic over multiple pipe reads.
    diagnosticTail = line.right(64);
    if (current.rgbPreview() && (line.contains("unknown encoder 'ppm'") ||
                                 line.contains("encoder 'ppm' not found") ||
                                 line.contains("encoder (codec ppm) not found"))) {
        permanentError = true;
        playerError = "RGB 预览格式无效，请关闭 RGB 直传后重试";
        return;
    }
    if (current.mode == Source::Demo)
        return;
    if (!current.hardware.isEmpty() && current.hardware != "none" && current.hardware != "auto" &&
        (line.contains("no device available") || line.contains("device setup failed") ||
         line.contains("unrecognized hwaccel") || line.contains("unknown hwaccel") ||
         line.contains("device creation failed") || line.contains("failed setup for format"))) {
        permanentError = true;
        playerError = "硬件解码不可用，请在视频设置中选择软件解码并重试";
        return;
    }
    if (current.mode == Source::Local)
        return;
    if (line.contains("401 unauthorized") || line.contains("403 forbidden") ||
        line.contains("authorization failed") || line.contains("authentication failed") ||
        line.contains("server returned 401") || line.contains("server returned 403")) {
        permanentError = true;
        playerError = "视频访问被拒绝，请核对流地址中的账号、密码和预览权限";
    } else if (line.contains("404 not found")) {
        permanentError = true;
        playerError = "未找到视频流，请核对主辅码流路径";
    } else if (line.contains("461 unsupported transport")) {
        permanentError = true;
        playerError = "设备不支持当前传输方式，请尝试切换 RTSP 的 TCP 或 UDP";
    } else if (line.contains("connection refused"))
        playerError = "视频端口拒绝连接，请核对取流端口和设备服务";
    else if (line.contains("timed out") || line.contains("timeout reached"))
        playerError = "视频连接超时，请检查设备网络和视频端口";
}

// FFmpeg explicitly emits a non-seekable AVI with stream 00 MJPEG and optional
// stream 01 PCM. Read its chunk sizes, never search PCM for a JPEG end marker.
bool Channel::readAvi(QByteArray &latest) {
    if (!movi) {
        const auto start = bytes.indexOf(QByteArray::fromHex("4c495354ffffffff6d6f7669"));
        if (start < 0)
            return bytes.size() <= 1024 * 1024;
        if (!bytes.startsWith("RIFF") || bytes.mid(8, 4) != "AVI ")
            return false;
        bytes.remove(0, start + 12);
        movi = true;
    }
    while (bytes.size() >= 8) {
        const auto size = qFromLittleEndian<quint32>(bytes.constData() + 4);
        if (size > 8 * 1024 * 1024)
            return false;
        const auto span = 8u + size + (size & 1);
        if (bytes.size() < span)
            break;
        if (size && bytes.startsWith("00dc"))
            latest = bytes.mid(8, size);
        else if (size && bytes.startsWith("01wb")) {
            if (size % 4)
                return false;
            decoded += size;
            if (!sound.push(bytes.mid(8, size)))
                emit status("无法打开音频输出设备，请检查扬声器或 FFplay", true);
            if (stopRequested)
                return true;
        }
        bytes.remove(0, span);
#ifdef Q_OS_WIN
        if (current.mode == Source::Local && !latest.isEmpty())
            return true; // Leave any following AVI chunks for the next frame.
#endif
    }
    return true;
}

void Channel::pumpFrames() {
    if (stopRequested) {
        player.readAllStandardOutput();
        return;
    }
    if (current.rgbPreview()) {
        QImage latest;
        const auto input = player.readAllStandardOutput();
        if (!rgb.push(input, latest)) {
            permanentError = true;
            shutdown(false, "RGB 预览格式无效，请关闭 RGB 直传后重试");
            return;
        }
        if (!latest.isNull()) {
            lastRgb = latest;
            publish(latest);
        }
        return;
    }
    qsizetype search = qMax(qsizetype(0), bytes.size() - 1);
    bytes += player.readAllStandardOutput();
    const QByteArray eoi = QByteArray::fromHex("ffd9");
#ifdef Q_OS_WIN
    // A delayed pipe notification can contain multiple local playback frames.
    // Keep their order. Live preview still prioritizes the most recent image.
    const bool sequential = current.mode == Source::Local;
#else
    constexpr bool sequential = false;
#endif
    for (;;) {
        QByteArray latest;
        if (current.audio) {
            if (!readAvi(latest)) {
                shutdown(false, "音视频预览格式无效，请检查 FFmpeg");
                return;
            }
        } else {
            do {
                const qsizetype marker = bytes.indexOf(eoi, search);
                if (marker < 0)
                    break;
                latest = bytes.left(marker + 2);
                bytes.remove(0, marker + 2);
                search = 0;
            } while (!sequential);
        }
        if (bytes.size() > 8 * 1024 * 1024 && (!sequential || latest.isEmpty())) {
            shutdown(false, "预览帧过大或流无效");
            return;
        }
        if (latest.isEmpty() || stopRequested)
            return;
        const QImage image = QImage::fromData(latest, "JPEG");
        if (!image.isNull()) {
            lastFrame = latest;
            const QPointer<Channel> self(this);
            publish(image);
            if (!self || stopRequested)
                return;
        }
        if (!sequential || bytes.isEmpty())
            return;
    }
}

void Channel::publish(const QImage &image) {
    playerError.clear();
    watchdog.start();
    if (!frames) {
        previewTime.start();
        emit status(current.mode == Source::Demo    ? "合成源"
                    : current.mode == Source::Local ? "播放中"
                                                    : "实时",
                    false);
    }
    if (stopRequested)
        return;
    ++frames;
    emit frame(image);
}

qint64 Channel::playbackMs() const {
    return current.offsetMs + (previewTime.isValid() ? qint64(previewTime.elapsed() * current.rate) : 0);
}

qint64 Channel::recordingMs() const {
    return recording() && recordingTime.isValid() ? recordingTime.elapsed() : 0;
}

QString Channel::saveAlarmFrame(const QString &directory, int number, const QByteArray &jpeg) {
    if (number < 0 || number > 64 || jpeg.isEmpty())
        return {};
    // CH00 is reserved for a standalone data session without a bound video channel.
    QFile file(newPath(directory, number, "jpg", true));
    if (!createPrivate(file))
        return {};
    if (file.write(jpeg) != jpeg.size() || !file.flush()) {
        file.remove();
        return {};
    }
    return file.fileName();
}

// Keep JPEG work off the preview path. Only encode direct frames on a real capture request.
bool Channel::saveFrame(QFile &file) const {
    return lastRgb.isNull() ? file.write(lastFrame) == lastFrame.size() : lastRgb.save(&file, "JPEG", 95);
}

QString Channel::snapshot(const QString &directory, bool fromAlarm) {
    if (!ready())
        return {};
    QFile file(newPath(directory, current.channel, "jpg", fromAlarm));
    if (!createPrivate(file) || !saveFrame(file) || !file.flush()) {
        if (file.isOpen())
            file.remove();
        emit status("抓图失败，请检查磁盘和目录权限", true);
        return {};
    }
    file.close();
    emit saved(file.fileName());
    return file.fileName();
}

QString Channel::collect(const QString &directory) {
    if (!ready() || current.channel < 1 || current.channel > 64)
        return {};
    auto fail = [this] {
        emit status("抓图失败，请检查磁盘和目录权限", true);
        return QString();
    };
    const QFileInfo root(QDir::cleanPath(directory));
    if (directory.trimmed().isEmpty() || !root.isAbsolute() || root.isSymLink() || root.isJunction() ||
        !QDir().mkpath(root.absoluteFilePath()))
        return fail();
    const auto stamp = QDateTime::currentDateTime();
    const auto channel = QString("Ch%1").arg(current.channel);
    QDir folder(root.absoluteFilePath());
    // Only descend through real directories created for this date and channel.
    // Never follow a pre-existing link into a different media tree.
    const QStringList parts{stamp.toString("yyyy-MM-dd"), channel, "collect"};
    for (const auto &part : parts) {
        const QString parent = folder.canonicalPath();
        if (parent.isEmpty() || (!folder.exists(part) && !folder.mkdir(part)))
            return fail();
        const QFileInfo child(folder.filePath(part));
        if (!child.isDir() || child.isSymLink() || child.isJunction() ||
            child.canonicalFilePath() != QDir(parent).filePath(part))
            return fail();
        folder.setPath(child.absoluteFilePath());
    }
    const QString stem = channel + "_" + stamp.toString("yyyy-MM-dd-HH-mm-ss");
    QFile file(folder.filePath(stem + ".jpg"));
    if (!createPrivate(file)) {
        // Repeated captures within the same second, including a clock rollback.
        // Both opens are exclusive, so neither replaces an existing capture.
        if (!QFileInfo::exists(file.fileName()))
            return fail();
        file.setFileName(folder.filePath(stem + "_" + QUuid::createUuid().toString(QUuid::Id128) + ".jpg"));
        if (!createPrivate(file))
            return fail();
    }
    if (!saveFrame(file) || !file.flush()) {
        file.remove();
        return fail();
    }
    file.close();
    emit saved(file.fileName());
    return file.fileName();
}

AlarmResult Channel::react(const QString &directory, bool capture, int seconds, const QString &movieFolder,
                           int photoGapSeconds, int movieGapSeconds) {
    AlarmResult action;
    if (!ready() || current.mode == Source::Local)
        return action;
    // The original frame-grab path has a 200 ms minimum even with a zero interval.
    const qint64 photoGap = qMax(qint64(200), qint64(photoGapSeconds) * 1000);
    const qint64 movieGap = qMax(qint64(0), qint64(movieGapSeconds) * 1000);
    if (capture && (!alarmPhotoTime.isValid() || alarmPhotoTime.elapsed() >= photoGap)) {
        alarmPhotoTime.start();
        action.photo = snapshot(directory, true);
    }
    if (seconds <= 0)
        return action;
    const int duration = qBound(1, seconds, 300);
    const int delay = duration * 1000;
    if (recording()) {
        // Windows keeps the first alarm's deadline (§5.4). Photo throttling is independent.
#ifndef Q_OS_WIN
        if (automatic()) {
            alarmStop.start(qMax(delay, alarmStop.remainingTime()));
            action.extended = true;
        }
#endif
        return action;
    }
    if (!alarmMovieTime.isValid() || alarmMovieTime.elapsed() >= movieGap) {
        alarmMovieTime.start();
        if (record(movieFolder.isEmpty() ? directory : movieFolder, true, duration)) {
            alarmStop.start(delay);
            action.started = true;
        }
    }
    return action;
}

void Channel::cancelAlarm() {
    if (automatic())
        stopRecording();
}

bool Channel::openRecording(const QString &name) {
    movie.clear();
#ifdef Q_OS_WIN
    // CREATE_NEW refuses collisions. Keep this handle for validation and cleanup
    // and deny writes and renames until the recording is closed.
    if (name.isEmpty())
        return false;
    auto path = QDir::toNativeSeparators(name);
    if (path.size() >= MAX_PATH && !path.startsWith("\\\\?\\"))
        path = path.startsWith("\\\\") ? "\\\\?\\UNC\\" + path.mid(2) : "\\\\?\\" + path;
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ | GENERIC_WRITE | DELETE,
                                      FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDWR | _O_BINARY | _O_NOINHERIT);
    if (fd == -1 || !output.open(fd, QIODevice::ReadWrite, QFileDevice::AutoCloseHandle)) {
        discardNewRecording(handle);
        if (fd == -1)
            CloseHandle(handle);
        else
            _close(fd);
        return false;
    }
#else
    output.setFileName(name);
    if (!createPrivate(output))
        return false;
#endif
    // A QFile backed by a descriptor has no fileName().
    movie = name;
    return true;
}

bool Channel::record(const QString &directory, bool fromAlarm, int seconds) {
    if (!ready() || recording() || current.mode == Source::Local)
        return false;
    if (!openRecording(newPath(directory, current.channel, "mp4", fromAlarm))) {
        emit status("无法创建录像，请检查磁盘和目录权限", true);
        return false;
    }
    writeError = false;
    interval = fromAlarm ? 0 : qMax(0, seconds);
    segmentFolder = directory;
    boxHeader.clear();
    leftInBox = 0;
    recordingTime.start();
    // A timed alarm can finish its own trailer at the requested output timestamp.
    int clipSeconds = 0;
#ifdef Q_OS_WIN
    // Only silent, manually stopped HTTP video is eligible. Do not change
    // timed alarms, segment boundaries, RTSP or audio interleaving.
    tail = !fromAlarm && !interval && current.mode == Source::Http && !current.audio
               ? MjpegTail::Probe
               : MjpegTail::Off;
    if (fromAlarm)
        clipSeconds = seconds;
    if (current.mode == Source::Demo)
        current.limitInitialBurst = !fromAlarm && supportsInitialBurst(executable);
#endif
    recorderKill.stop();
#ifdef Q_OS_WIN
    if (tail == MjpegTail::Probe) {
        auto *job = new HttpRecording(this, executable, current.arguments(true), current.manifest(),
                                      toolEnvironment());
        httpRecording = job;
        if (!current.legacy)
            job->setInput(QUrl(current.location), current.networkTimeoutMs);
        job->ready = [this] { pumpMovie(); };
        connect(job, &QThread::finished, this, [this, job = QPointer<HttpRecording>(job)] {
            if (job && httpRecording == job)
                finishHttpRecording();
        }, Qt::QueuedConnection);
        job->start();
        return true;
    }
#endif
    launch(recorder, true, clipSeconds);
    return recording();
}

// Parse only the top-level MP4 boxes produced here. A literal "ftyp" inside
// camera payload must never be mistaken for the beginning of a new file.
bool Channel::writeMovieBoxes(QByteArrayView chunk) {
    // The pipe may split even a header or a JPEG signature between reads.
    const auto havePrefix = [&](qsizetype needed) {
        if (boxHeader.size() < needed) {
            const auto take = qMin(needed - boxHeader.size(), chunk.size());
            boxHeader.append(chunk.data(), take);
            chunk = chunk.sliced(take);
        }
        return boxHeader.size() >= needed;
    };
    while (!chunk.empty()) {
        if (leftInBox == 0) {
            if (!havePrefix(8))
                return true;
            const auto size = qFromBigEndian<quint32>(boxHeader.constData());
            if (size < 8)
                return false;
#ifdef Q_OS_WIN
            if (size >= 11 && QByteArrayView(boxHeader).sliced(4, 4) == "mdat") {
                if (tail == MjpegTail::Probe) {
                    if (!havePrefix(11))
                        return true;
                    if (boxHeader.endsWith("\xff\xd8\xff"))
                        tail = MjpegTail::Detected;
                } else if (tail == MjpegTail::Pending) {
                    tail = MjpegTail::LastFrame;
                }
            }
#endif
            if (interval && boxHeader.endsWith("ftyp") && output.pos()) {
                finalize();
                if (movie.isEmpty())
                    return false;
                if (!openRecording(newPath(segmentFolder, current.channel, "mp4", false))) {
                    emit status("创建新录像分段失败，请检查保存目录", true);
                    return false;
                }
                recordingTime.start();
            }
            if (output.write(boxHeader) != boxHeader.size())
                return false;
            leftInBox = size - quint32(boxHeader.size());
            boxHeader.clear();
        }
        const auto take = qMin(qsizetype(leftInBox), chunk.size());
        if (take && output.write(chunk.data(), take) != take)
            return false;
        leftInBox -= quint32(take);
        chunk = chunk.sliced(take);
#ifdef Q_OS_WIN
        if (tail == MjpegTail::LastFrame && !leftInBox) {
            // Even if one read contains several frames, commit just the
            // pending one. Ignore queued bytes when finished() drains the pipe.
            tail = MjpegTail::Sealed;
            recorderKill.stop();
            killRecorder();
            return true;
        }
#endif
    }
    return true;
}

bool Channel::recording() const {
#ifdef Q_OS_WIN
    if (httpRecording)
        return true;
#endif
    return recorder.state() != QProcess::NotRunning;
}

void Channel::killRecorder() {
#ifdef Q_OS_WIN
    if (httpRecording) {
        httpRecording->cancel();
        return;
    }
#endif
    recorder.kill();
}

#ifdef Q_OS_WIN
void Channel::finishHttpRecording() {
    auto *job = httpRecording;
    recorderKill.stop();
    job->ready = {};
    if (job->wait(500)) {
        pumpMovie();
        writeError |= job->failed;
        if (job->forwardsJpeg() && tail == MjpegTail::Detected)
            tail = MjpegTail::Sealed;
        job->deleteLater();
    } else {
        // Even a blocked process launch must not hang Channel destruction.
        // The worker only owns its process and queue, never the output file.
        writeError = true;
        job->setParent(nullptr);
        connect(job, &QThread::finished, job, &QObject::deleteLater, Qt::QueuedConnection);
        if (job->isFinished())
            job->deleteLater();
    }
    httpRecording = nullptr;
    finalize();
}
#endif

void Channel::pumpMovie() {
#ifdef Q_OS_WIN
    if (httpRecording) {
        for (const auto &block : httpRecording->take())
            writeMovie(block.bytes);
        return;
    }
#endif
    writeMovie(recorder.readAllStandardOutput());
}

void Channel::writeMovie(const QByteArray &chunk) {
    bool parse = interval > 0;
#ifdef Q_OS_WIN
    if (tail == MjpegTail::Sealed || tail == MjpegTail::Discard)
        return;
    parse = parse || tail != MjpegTail::Off;
#endif
    if (output.isOpen() && !writeError &&
        (parse ? !writeMovieBoxes(chunk) : output.write(chunk) != chunk.size())) {
        writeError = true;
        killRecorder();
    }
}

void Channel::finalize() {
    alarmStop.stop();
    if (!output.isOpen())
        return;
    const QString name = movie;
    const bool flushed = output.flush();
    bool empty = false;
#ifdef Q_OS_WIN
    const bool complete = flushed && closeFragments(output, empty, !writeError && tail == MjpegTail::Sealed);
    if (empty)
        discardNewRecording(reinterpret_cast<HANDLE>(_get_osfhandle(output.handle())));
    output.close();
#else
    output.close();
    QFile file(name);
    const bool complete = flushed && !writeError && file.open(QIODevice::ReadWrite) && closeFragments(file, empty);
    file.close();
    if (!complete && QFileInfo(name).size() == 0)
        QFile::remove(name);
#endif
    if (complete && !writeError) {
        emit saved(name);
    } else {
        movie.clear();
        emit status("录像未形成完整片段，请检查连接数、编码和剩余空间", true);
    }
}

void Channel::stopRecording() {
    finishRecording(false);
}

void Channel::finishRecording(bool reachedAlarmDeadline) {
#ifdef Q_OS_WIN
    const auto cutoff = HttpRecording::Clock::now();
#endif
    alarmStop.stop();
    if (!recording())
        return;
#ifdef Q_OS_WIN
    if (reachedAlarmDeadline) {
        // The alarm's -t already limits the file. Allow a late input to drain,
        // but keep the watchdog in case the stream has stalled.
        recorderKill.start(1800);
        return;
    }
    if (current.mode == Source::Demo) {
        // Ask FFmpeg to close its trailer without the 1.8 s WM_CLOSE delay.
        constexpr int drainTimeout = 900;
        if (!recorderKill.isActive() || recorderKill.remainingTime() > drainTimeout) {
            recorderKill.start(drainTimeout);
            if (recorder.isWritable()) {
                recorder.write("q", 1);
                recorder.closeWriteChannel();
            }
        }
        return;
    }
    if (!stopRequested && !writeError) {
        if (httpRecording && httpRecording->forwardsJpeg()) {
            if (httpRecording->stopInput())
                recorderKill.start(650);
            return;
        }
        // With frag_keyframe every MJPEG frame is a fragment. FFmpeg emits
        // it when the next packet arrives. Consume only blocks received before
        // Stop, then allow one pending frame even if the GUI had a backlog.
        if (httpRecording && (tail == MjpegTail::Probe || tail == MjpegTail::Detected)) {
            for (const auto &block : httpRecording->take(cutoff))
                writeMovie(block.bytes);
            if (tail == MjpegTail::Detected && !writeError) {
                tail = MjpegTail::Pending;
                // Allow a delayed next packet to release the one in-flight
                // fragment. Count any time spent draining the backlog.
                constexpr int pendingTimeoutMs = 180;
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    HttpRecording::Clock::now() - cutoff);
                recorderKill.start(qMax(0, pendingTimeoutMs - int(elapsed.count())));
                return;
            }
            // With no confirmed JPEG, the first Stop is final. Ignore late
            // output, including when a second Stop races process startup.
            tail = MjpegTail::Discard;
        }
        if (tail == MjpegTail::Pending || tail == MjpegTail::LastFrame || tail == MjpegTail::Sealed)
            return;
    }
    // FFmpeg on Windows is a console process. terminate() normally does
    // nothing and leaves a live camera writing after Stop. finished() drains
    // the pipe and closeFragments() discards any incomplete moof/mdat pair.
    recorderKill.stop();
    killRecorder();
#else
    Q_UNUSED(reachedAlarmDeadline)
    recorderKill.start(1800);
    recorder.terminate();
#endif
}

void Channel::shutdown(bool userRequest, const QString &error) {
    if (stopRequested)
        return;
    stopRequested = true;
    watchdog.stop();
    sound.stop();
    stopRecording();
    if (active()) {
        player.terminate();
        const auto pid = player.processId();
        QTimer::singleShot(1300, this, [this, pid] {
            if (stopRequested && active() && player.processId() == pid)
                player.kill();
        });
    }
    current.location.clear();
    diagnosticTail.clear();
    bytes.clear();
    lastFrame.clear();
    lastRgb = {};
    rgb = {};
    emit status(error.isEmpty() ? (userRequest ? "已停止" : "播放结束") : error, !error.isEmpty());
    emit ended(!userRequest && error.isEmpty());
}

void Channel::stop() {
    if (active() || recording() || watchdog.isActive())
        shutdown(true);
}

void Channel::waitForStop(int timeoutMs) {
#ifdef Q_OS_WIN
    if (httpRecording) {
        if (!httpRecording->wait(qMax(0, timeoutMs)))
            httpRecording->cancel();
        finishHttpRecording();
    }
#endif
    if (recorder.state() != QProcess::NotRunning && !recorder.waitForFinished(qMax(0, timeoutMs))) {
        killRecorder();
        recorder.waitForFinished(400);
    }
    if (active()) {
        player.kill();
        player.waitForFinished(400);
    }
}

} // namespace media
