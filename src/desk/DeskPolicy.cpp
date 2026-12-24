#include "desk/Language.h"
#include "DeskPolicy.h"
#include "Store.h"
#include <QtConcurrentRun>

namespace {
QString loginFile(bool test, const QString &tmp) {
    if (test)
        return QDir(tmp).absoluteFilePath("test-login");
#ifdef Q_OS_MACOS
    return QDir::home().filePath("Library/LaunchAgents/com.cameraworkbench.tofu6.plist");
#elif defined(Q_OS_WIN)
    return QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation) +
           "/Startup/TOFU6-Login.lnk";
#else
    return QDir(QStandardPaths::writableLocation(QStandardPaths::ConfigLocation))
        .filePath("autostart/tofu6.desktop");
#endif
}
QByteArray loginContents(const QString &exe) {
#ifdef Q_OS_MACOS
    QByteArray data;
    QXmlStreamWriter xml(&data);
    xml.setAutoFormatting(true);
    xml.writeStartDocument();
    xml.writeStartElement("plist");
    xml.writeAttribute("version", "1.0");
    xml.writeStartElement("dict");
    xml.writeTextElement("key", "Label");
    xml.writeTextElement("string", "com.cameraworkbench.tofu6");
    xml.writeTextElement("key", "ProgramArguments");
    xml.writeStartElement("array");
    xml.writeTextElement("string", exe);
    xml.writeEndElement();
    xml.writeTextElement("key", "RunAtLoad");
    xml.writeEmptyElement("true");
    xml.writeEndElement();
    xml.writeEndElement();
    xml.writeEndDocument();
    return data;
#else
    QString path = exe;
    path.replace("%", "%%");
    for (auto c : QString("\\\"\x60$"))
        path.replace(QString(c), QString("\\") + c);
    path.replace("\\", "\\\\");
    return QString("[Desktop Entry]\nType=Application\nName=TOFU6指挥系统\nExec=\"%1\"\nTerminal=false\n")
        .arg(path)
        .toUtf8();
#endif
}
bool setLogin(const QString &file, bool on, bool test) {
    const auto exe = QCoreApplication::applicationFilePath();
    if (file.isEmpty() || !QFileInfo(file).isAbsolute() || exe.contains('\n') || exe.contains('\r'))
        return false;
    if (!on)
        return QFile::remove(file);
    if (!QDir().mkpath(QFileInfo(file).absolutePath()))
        return false;
#ifdef Q_OS_WIN
    if (!test)
        return QFile::link(exe, file);
#else
    Q_UNUSED(test)
#endif
    QSaveFile out(file);
    const auto data = loginContents(exe);
    return out.open(QIODevice::WriteOnly) && out.write(data) == data.size() && out.commit();
}

struct Plan {
    int days = 0;
    QString photo, movie;
    bool operator==(const Plan &o) const { return days == o.days && photo == o.photo && movie == o.movie; }
};
Plan plan(int days) {
    QSettings st;
    auto root = st.value("video/folder").toString();
    if (root.isEmpty()) {
        const auto movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        root = QDir(movies.isEmpty() ? QDir::homePath() : movies).filePath("TOFU6");
    }
    auto path = [&](const QString &key) {
        auto value = st.value("media/" + key).toString();
        return value.isEmpty() ? root : value;
    };
    return {days, path("alarmPhoto"), path("alarmVideo")};
}
struct FileRecord {
    QString path;
    QDateTime mtime;
    qint64 bytes;
};
using List = QList<FileRecord>;
bool eligible(const QFileInfo &info, const Plan &p) {
    if (p.days < 1 || !info.isFile() || info.isSymLink())
        return false;
    static const QRegularExpression named(
        R"(^ALARM-CH(?:(?=00-.*\.jpg\z)00|0[1-9]|[1-5][0-9]|6[0-4])-(\d{8})-\d{6}-\d{3}-[0-9a-fA-F]{8}\.(jpg|mp4)\z)");
    const auto m = named.match(info.fileName());
    if (!m.hasMatch())
        return false;
    const auto path = m.captured(2) == "jpg" ? p.photo : p.movie;
    if (!QDir::isAbsolutePath(path) || QFileInfo(path).isSymLink() ||
        QFileInfo(path).absoluteFilePath() != info.absolutePath())
        return false;
    const auto cutoff = QDate::currentDate().addDays(-p.days);
    const auto date = QDate::fromString(m.captured(1), "yyyyMMdd");
    return date.isValid() && date < cutoff && info.lastModified().isValid() &&
           info.lastModified().date() < cutoff;
}
List expired(const Plan &p) {
    List result;
    if (p.days < 1)
        return result;
    for (const auto &root : QSet<QString>{p.photo, p.movie}) {
        if (!QDir::isAbsolutePath(root) || QFileInfo(root).isSymLink())
            continue;
        QDirIterator files(root, {"ALARM-CH*.jpg", "ALARM-CH*.mp4"}, QDir::Files | QDir::NoSymLinks);
        while (files.hasNext()) {
            files.next();
            const auto f = files.fileInfo();
            if (eligible(f, p))
                result.append({f.absoluteFilePath(), f.lastModified(), f.size()});
        }
    }
    return result;
}
QString summary(const List &list) {
    qint64 size = 0;
    for (const auto &r : list)
        size += r.bytes;
    return QString("%1 个过期文件，共 %2").arg(list.size()).arg(QLocale().formattedDataSize(size));
}
} // namespace

namespace desk {
void loginPreference(QFormLayout *form, bool testing, const QString &testRoot) {
    auto *login = new QCheckBox("登录系统后自动运行");
    login->setObjectName("loginStartup");
    form->addRow(login);
    const QString path = loginFile(testing, testRoot);
    login->setChecked(QFileInfo::exists(path));
    login->setToolTip("仅当前系统用户。不会启用自动登录或更改设备连接设置。");
    QObject::connect(login, &QCheckBox::clicked, login, [=](bool on) {
        if (!setLogin(path, on, testing)) {
            login->setChecked(QFileInfo::exists(path));
            QMessageBox::warning(login, "自动运行", "未能修改系统登录启动项，请检查目录权限。");
        }
    });
}

void retentionPreference(QFormLayout *form, Store &store, bool testing) {
    auto *days = new QSpinBox;
    days->setObjectName("retentionDays");
    days->setRange(1, 3650);
    days->setSuffix(" 天");
    days->setValue(QSettings().value("retention/days", 7).toInt());
    auto *autoClean = new QCheckBox("自动清理");
    autoClean->setObjectName("retentionAuto");
    autoClean->setChecked(QSettings().value("retention/auto", false).toBool());
    form->addRow("告警文件保留", days);
    auto *actions = new QHBoxLayout;
    auto *check = new QPushButton("检查过期文件"), *apply = new QPushButton("立即清理");
    check->setObjectName("retentionPreview");
    apply->setObjectName("retentionApply");
    actions->addWidget(autoClean);
    actions->addWidget(check);
    actions->addWidget(apply);
    form->addRow(actions);
    auto *result = new QLabel("只处理本程序过期的告警图片和录像，普通媒体保留。");
    result->setObjectName("retentionSummary");
    result->setWordWrap(true);
    result->setTextFormat(Qt::PlainText);
    form->addRow(result);
    auto *timer = new QTimer(result);
    timer->setInterval(43200000);
    enum Mode { Preview, Manual, Automatic };
    auto scan = [=, &store](Mode mode) {
        if (!check->isEnabled() || (mode == Automatic && !autoClean->isChecked()))
            return;
        const auto current = plan(days->value());
        if (mode == Automatic) {
            QSettings cfg;
            if (cfg.value("retention/dirPhoto").toString() != current.photo ||
                cfg.value("retention/dirMovie").toString() != current.movie ||
                cfg.value("retention/period").toInt() != current.days) {
                autoClean->setChecked(false);
                cfg.setValue("retention/auto", false);
                result->setText("保存路径或天数已变更，请重新确认自动清理。");
                return;
            }
        }
        check->setEnabled(false);
        apply->setEnabled(false);
        result->setText("正在检查告警目录…");
        auto *task = new QFutureWatcher<List>(result);
        QObject::connect(task, &QFutureWatcher<List>::finished, result, [=, &store] {
            const auto files = task->result();
            task->deleteLater();
            check->setEnabled(true);
            apply->setEnabled(true);
            if (!(current == plan(days->value())) || (mode == Automatic && !autoClean->isChecked())) {
                result->setText("设置已更改，未执行清理。");
                return;
            }
            result->setText(summary(files));
            QStringList sample;
            for (int i = 0; i < qMin(15, int(files.size())); i++)
                sample << files.at(i).path;
            result->setToolTip(sample.join('\n').toHtmlEscaped());
            if (mode == Preview || files.isEmpty())
                return;
            if (mode == Manual) {
                QMessageBox msg(QMessageBox::Warning, "清理告警文件",
                                summary(files) + "。永久删除这些告警文件？",
                                QMessageBox::Yes | QMessageBox::No, result);
                msg.setDefaultButton(QMessageBox::No);
                msg.setDetailedText(sample.join('\n'));
                if (msg.exec() != QMessageBox::Yes || !(current == plan(days->value())))
                    return;
            }
            int removed = 0;
            for (const auto &f : files) {
                QFileInfo now(f.path);
                if (now.lastModified() == f.mtime && now.size() == f.bytes && eligible(now, current) &&
                    QFile::remove(f.path))
                    ++removed;
            }
            result->setText(
                QString("已清理 %1 个，跳过或无法删除 %2 个。").arg(removed).arg(files.size() - removed));
            store.log("系统", result->text());
        });
        task->setFuture(QtConcurrent::run([current] { return expired(current); }));
    };
    QObject::connect(days, &QSpinBox::valueChanged, result, [=](int n) {
        QSettings().setValue("retention/days", n);
        if (autoClean->isChecked()) {
            autoClean->setChecked(false);
            QSettings().setValue("retention/auto", false);
            result->setText("保留时间已更改，请重新确认自动清理。");
        }
    });
    QObject::connect(check, &QPushButton::clicked, result, [=] { scan(Preview); });
    QObject::connect(apply, &QPushButton::clicked, result, [=] { scan(Manual); });
    QObject::connect(autoClean, &QCheckBox::clicked, result, [=](bool on) {
        if (on) {
            const auto p = plan(days->value());
            QMessageBox box(
                QMessageBox::Warning, "自动清理告警文件",
                QString("启动和每隔 12 小时永久删除超过 %1 天的本程序告警图片、录像。仅限下列目录。\n%2\n%3")
                    .arg(p.days)
                    .arg(p.photo, p.movie),
                QMessageBox::Yes | QMessageBox::No, result);
            box.setTextFormat(Qt::PlainText);
            box.setDefaultButton(QMessageBox::No);
            if (box.exec() != QMessageBox::Yes) {
                autoClean->setChecked(false);
                return;
            }
            QSettings cfg;
            cfg.setValue("retention/dirPhoto", p.photo);
            cfg.setValue("retention/dirMovie", p.movie);
            cfg.setValue("retention/period", p.days);
        }
        QSettings().setValue("retention/auto", on);
        result->setText(on ? "自动清理已启用，下一次在启动或定时检查时执行。" : "已关闭自动清理。");
    });
    QObject::connect(timer, &QTimer::timeout, result, [=] { scan(Automatic); });
    if (!testing && store.permissions == 127) {
        timer->start();
        QTimer::singleShot(4000, result, [=] { scan(Automatic); });
    }
}

QString classLabel(int id) {
    if (id < 161 || id > 164)
        return QString::number(id);
    auto text = QSettings().value("stats/label" + QString::number(id)).toString().trimmed();
    return text.isEmpty() ? QString::number(id) : QString::number(id) + " " + text;
}
QComboBox *idleChoices(const QString &key, int maximum) {
    auto *field = new QComboBox;
    field->setObjectName(key);
    const int saved = QSettings().value(key, 0).toInt();
    QList<int> levels{0, 10, 20, 30, 60, 120, 300};
    if (saved > 0 && saved <= maximum && !levels.contains(saved))
        levels.append(saved);
    for (int n : levels)
        field->addItem(n > 0 && n % 60 == 0 ? ui::text("%1 分钟").arg(n / 60) : ui::text("%1 秒钟").arg(n),
                       n);
    field->setCurrentIndex(qMax(0, field->findData(saved)));
    QObject::connect(field, &QComboBox::currentIndexChanged, field, [field, key] {
        if (field->currentIndex() >= 0)
            QSettings().setValue(key, field->currentData());
    });
    return field;
}
IdleMonitor::IdleMonitor(QWidget *window, QComboBox *seconds, std::function<void()> enter)
    : QObject(seconds), root(window), limit(seconds) {
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, [this, enter] {
        if (root->isActiveWindow() && !root->isMinimized() && !QApplication::activeModalWidget() &&
            !QApplication::activePopupWidget() && QApplication::mouseButtons() == Qt::NoButton)
            enter();
        reset();
    });
    connect(limit, &QComboBox::currentIndexChanged, this, [this] { reset(); });
    qApp->installEventFilter(this);
    reset();
}
void IdleMonitor::reset() {
    if (limit->currentData().toInt() > 0)
        deadline.start(limit->currentData().toInt() * 1000);
    else
        deadline.stop();
}
bool IdleMonitor::eventFilter(QObject *o, QEvent *e) {
    if (e->type() == QEvent::MouseMove || e->type() == QEvent::MouseButtonPress ||
        e->type() == QEvent::Wheel || e->type() == QEvent::KeyPress || e->type() == QEvent::TouchBegin ||
        e->type() == QEvent::WindowActivate)
        reset();
    return QObject::eventFilter(o, e);
}
} // namespace desk
