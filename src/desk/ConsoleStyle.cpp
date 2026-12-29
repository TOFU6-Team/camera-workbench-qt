#include "desk/Language.h"
#include "ConsoleStyle.h"
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#ifdef Q_OS_MACOS
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

namespace console {
QPixmap brand(int size) {
    QPixmap pix(size, size);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 64., size / 64.);
    QPainterPath shape;
    shape.addRoundedRect(0, 0, 64, 64, 12, 12);
    p.setClipPath(shape);
    p.fillRect(0, 0, 64, 64, QColor("#12a8de"));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#fa8479"));
    p.drawPolygon(QPolygonF{{0, 0}, {16, 0}, {29, 21}, {12, 64}, {0, 64}});
    p.setBrush(QColor("#13ba88"));
    p.drawPolygon(QPolygonF{{41, 17}, {64, 35}, {64, 64}, {9, 64}});
    p.translate(31, 33);
    p.rotate(23);
    p.setBrush(Qt::white);
    p.drawRoundedRect(QRectF(-29, -21, 62, 14), 1.6, 1.6);
    p.drawRect(QRectF(-8, -12, 15, 52));
    return pix;
}

QIcon symbol(Symbol id) {
    QPixmap pm(96, 96);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHints(QPainter::Antialiasing);
    p.scale(3, 3);
    p.setPen(QPen(QColor("#f0f4f9"), 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    auto line = [&](int x, int y, int a, int b) { p.drawLine(x, y, a, b); };
    auto box = [&](int x, int y, int w, int h) { p.drawRoundedRect(QRectF(x, y, w, h), 1.6, 1.6); };
    auto circle = [&](int x, int y, int r) { p.drawEllipse(QPoint(x, y), r, r); };
    switch (id) {
    case Live:
        circle(16, 12, 10);
        circle(16, 13, 5);
        line(16, 5, 16, 5);
        line(13, 22, 10, 28);
        line(19, 22, 22, 28);
        line(8, 29, 24, 29);
        break;
    case Replay:
        box(2, 5, 28, 22);
        line(7, 5, 7, 27);
        line(25, 5, 25, 27);
        for (int x : {2, 25})
            for (int y : {11, 16, 21})
                line(x, y, x + 5, y);
        p.drawPolygon(QPolygonF{{13, 11}, {20, 16}, {13, 21}});
        break;
    case Map: {
        QPainterPath pt;
        pt.moveTo(16, 22);
        pt.cubicTo(13, 18, 8, 13, 8, 10);
        pt.arcTo(8, 2, 16, 16, 180, -180);
        pt.cubicTo(24, 13, 19, 18, 16, 22);
        p.drawPath(pt);
        circle(16, 10, 3);
        p.drawPolyline(
            QPolygonF{{7, 16}, {5, 16}, {1, 29}, {11, 26}, {21, 29}, {31, 26}, {27, 16}, {25, 16}});
        line(11, 22, 11, 26);
        line(21, 22, 21, 29);
        break;
    }
    case Log:
        box(11, 3, 18, 13);
        p.setBrush(QColor("#3e4853"));
        box(7, 7, 18, 13);
        box(3, 11, 18, 15);
        p.setBrush(Qt::NoBrush);
        line(7, 15, 13, 15);
        line(7, 19, 11, 19);
        circle(20, 22, 6);
        line(24, 26, 29, 31);
        break;
    case Settings: {
        p.translate(16, 16);
        p.rotate(45);
        p.setBrush(QColor("#f0f4f9"));
        p.drawRoundedRect(-1, -16, 2, 30, 1, 1);
        p.drawPolygon(QPolygonF{{-1, -11}, {-2, -15}, {0, -18}, {2, -15}, {1, -11}});
        p.drawRoundedRect(-2, 4, 4, 13, 1, 1);
        p.rotate(90);
        p.drawRoundedRect(-1, -12, 2, 23, 1, 1);
        p.setBrush(Qt::NoBrush);
        circle(0, 13, 3);
        p.drawArc(QRectF(-5, -17, 10, 10), 160 * 16, 220 * 16);
        break;
    }
    case Rig:
        box(3, 6, 26, 20);
        line(9, 10, 9, 22);
        line(23, 10, 23, 22);
        circle(16, 16, 4);
        break;
    case Camera:
        box(2, 8, 20, 16);
        p.drawPolygon(QPolygonF{{22, 13}, {30, 8}, {30, 24}, {22, 19}});
        break;
    case Search:
        p.setPen(QPen(QColor("#f0f4f9"), 4, Qt::SolidLine, Qt::RoundCap));
        circle(13, 13, 9);
        line(20, 20, 28, 28);
        break;
    case Printer:
        box(8, 3, 16, 9);
        box(3, 11, 26, 12);
        line(23, 15, 25, 15);
        box(8, 19, 16, 10);
        break;
    case PdfFile:
    case Workbook: {
        p.drawPolygon(QPolygonF{{5, 2}, {19, 2}, {27, 10}, {27, 30}, {5, 30}});
        p.drawPolyline(QPolygonF{{19, 2}, {19, 10}, {27, 10}});
        if (id == Workbook) {
            line(11, 13, 21, 25);
            line(21, 13, 11, 25);
        } else {
            QPainterPath path(QPointF(14, 15));
            path.cubicTo(9, 2, 23, 8, 11, 23);
            path.cubicTo(6, 28, 10, 17, 22, 20);
            path.cubicTo(27, 23, 18, 23, 14, 15);
            p.drawPath(path);
        }
        break;
    }
    case Remove:
        p.setPen(QPen(QColor("#f0f4f9"), 6, Qt::SolidLine, Qt::RoundCap));
        line(8, 8, 24, 24);
        line(24, 8, 8, 24);
        break;
    case Trash:
        line(3, 7, 29, 7);
        box(12, 3, 8, 4);
        box(7, 7, 18, 22);
        for (int i : {12, 16, 20})
            line(i, 12, i, 24);
        break;
    case Scan:
        circle(13, 13, 9);
        line(20, 20, 29, 29);
        line(9, 13, 17, 13);
        line(13, 9, 13, 17);
        break;
    case Target:
        circle(16, 16, 10);
        circle(16, 16, 4);
        line(16, 2, 16, 8);
        line(16, 24, 16, 30);
        line(2, 16, 8, 16);
        line(24, 16, 30, 16);
        break;
    case Event:
        p.drawPolygon(QPolygonF{{16, 3}, {30, 27}, {2, 27}});
        line(16, 11, 16, 18);
        line(16, 22, 16, 22);
        break;
    case Network:
        box(10, 3, 12, 9);
        line(16, 12, 16, 18);
        line(7, 18, 25, 18);
        line(7, 18, 7, 21);
        line(25, 18, 25, 21);
        box(2, 21, 10, 8);
        box(20, 21, 10, 8);
        break;
    case Add:
        line(16, 5, 16, 27);
        line(5, 16, 27, 16);
        break;
    case Stop:
        box(6, 6, 20, 20);
        break;
    case Edit:
        p.drawPolygon(QPolygonF{{5, 21}, {22, 4}, {28, 10}, {11, 27}, {4, 28}});
        line(18, 8, 24, 14);
        break;
    case Bolt:
        p.drawPolygon(QPolygonF{{19, 2}, {5, 18}, {14, 18}, {12, 30}, {27, 13}, {18, 13}});
        break;
    case Tree:
        box(3, 3, 26, 8);
        box(3, 14, 26, 7);
        box(3, 24, 26, 5);
        break;
    }
    QIcon ico;
    for (auto mode : {QIcon::Normal, QIcon::Active, QIcon::Selected})
        ico.addPixmap(pm, mode);
    return ico;
}

QWidget *clockPanel() {
    auto *widget = new QWidget;
    auto *v = new QVBoxLayout(widget);
    v->setContentsMargins(12, 2, 12, 2);
    v->setSpacing(0);
    auto *clock = new QLabel;
    auto *details = new QLabel;
    details->setObjectName("clockDetails");
    clock->setAlignment(Qt::AlignCenter);
    details->setAlignment(Qt::AlignCenter);
#ifdef Q_OS_WIN
    v->setContentsMargins(6, 0, 6, 0);
    clock->setStyleSheet("font:18px 'Consolas',monospace; color:#ffffff");
#else
    clock->setStyleSheet("font:23px 'Menlo','Consolas',monospace; color:#ffffff");
#endif
    details->setStyleSheet("font-size:11px;color:#d7dce4");
    v->addWidget(clock);
    v->addWidget(details);
    auto update = [clock, details
#ifdef Q_OS_WIN
                   , previousTotal = quint64(0), previousIdle = quint64(0)
#endif
    ]() mutable {
        const auto now = QDateTime::currentDateTime();
        clock->setText(now.toString("HH:mm:ss"));
        details->setText(now.toString("yyyy-MM-dd"));
#ifdef Q_OS_WIN
        FILETIME idleTime{}, kernelTime{}, userTime{};
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (GetSystemTimes(&idleTime, &kernelTime, &userTime) && GlobalMemoryStatusEx(&memory)) {
            const auto ticks = [](FILETIME time) {
                return (quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime;
            };
            // Windows includes idle ticks in kernel time. Compare consecutive samples per panel.
            const quint64 total = ticks(kernelTime) + ticks(userTime);
            const quint64 idle = ticks(idleTime);
            if (previousTotal && total > previousTotal && idle >= previousIdle) {
                const double busy = 1. - double(idle - previousIdle) / double(total - previousTotal);
                details->setText(QString("CPU %1%   MEM %2%")
                                     .arg(qBound(0, qRound(100. * busy), 100))
                                     .arg(memory.dwMemoryLoad));
                details->setToolTip(now.date().toString("yyyy-MM-dd"));
            }
            previousTotal = total;
            previousIdle = idle;
        }
#endif
#ifdef Q_OS_MACOS
        static quint64 oldTotal = 0, oldIdle = 0;
        host_cpu_load_info_data_t cpu{};
        vm_statistics64_data_t vm{};
        mach_msg_type_number_t n = HOST_CPU_LOAD_INFO_COUNT, m = HOST_VM_INFO64_COUNT;
        quint64 bytes = 0;
        size_t len = sizeof(bytes);
        const auto host = mach_host_self();
        bool ok = host_statistics(host, HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&cpu), &n) ==
                      KERN_SUCCESS &&
                  host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &m) ==
                      KERN_SUCCESS &&
                  sysctlbyname("hw.memsize", &bytes, &len, nullptr, 0) == 0 && bytes;
        mach_port_deallocate(mach_task_self(), host);
        if (ok) {
            quint64 total = 0;
            for (auto ticks : cpu.cpu_ticks)
                total += ticks;
            quint64 idle = cpu.cpu_ticks[CPU_STATE_IDLE];
            if (oldTotal && total > oldTotal && idle >= oldIdle) {
                auto used = quint64(vm.active_count) + vm.wire_count + vm.compressor_page_count;
                auto percent = qBound(0, qRound(100. * used * vm_page_size / bytes), 100);
                details->setText(
                    QString("CPU %1%   MEM %2%")
                        .arg(qBound(0, qRound(100. - 100. * (idle - oldIdle) / (total - oldTotal)), 100))
                        .arg(percent));
                details->setToolTip(now.date().toString("yyyy-MM-dd") +
                                    ui::text("  ·  内存为活跃、有线和压缩页占比"));
            }
            oldTotal = total;
            oldIdle = idle;
        }
#endif
    };
    auto *timer = new QTimer(widget);
    update();
    QObject::connect(timer, &QTimer::timeout, widget, update);
    timer->start(1000);
    widget->setFixedWidth(144);
    return widget;
}

namespace {
// Four visual roles sampled on the original settings page in each of its 18 styles.
// Keep stable preference IDs separate from translated menu names.
struct Theme {
    const char *name;
    QRgb surface, field, selected, border;
};
constexpr Theme themes[] = {
    {"黑蓝色", 0x1b3149, 0x243d5b, 0x265687, 0x0f1f2f}, {"软件黑", 0x444444, 0x525252, 0x525252, 0x242424},
    {"视频黑", 0x44494f, 0x343841, 0x478cb6, 0x32363f}, {"深黑色", 0x1f2026, 0x141518, 0x0074bf, 0x111214},
    {"深蓝色", 0x0e1a32, 0x133050, 0x033967, 0x132743}, {"深灰色", 0xebecf0, 0xdde0e7, 0xdde0e7, 0xa9acb5},
    {"扁平黑", 0x2e2f30, 0x404244, 0x262829, 0x67696b}, {"扁平蓝", 0xeaf7ff, 0xdef0fe, 0xc0def5, 0xc0dcf2},
    {"扁平灰", 0xffffff, 0xf6f6f6, 0xf6f6f6, 0xb6b6b6}, {"浅黑色", 0x616f76, 0x708090, 0x708090, 0x738393},
    {"浅蓝色", 0xeaf7ff, 0xdaefff, 0xdaefff, 0xc0dcf2}, {"浅灰色", 0xf0f0f0, 0xf7f7f7, 0xf7f7f7, 0xd4d0c8},
    {"普通黑", 0x464646, 0x575757, 0x575757, 0x353535}, {"普通蓝", 0xcfddee, 0xcaddf3, 0xcaddf3, 0x7f9ab8},
    {"普通灰", 0xf0f0f0, 0xc1c1c1, 0xc1c1c1, 0xa9a9a9}, {"大蓝色", 0x041f56, 0x042e6a, 0x123c78, 0x021a4a},
    {"大紫色", 0x23253e, 0x2d2e4d, 0x413e6a, 0x1a1e30}, {"大银色", 0xf5f5f5, 0xe7e9eb, 0xe7e9eb, 0xb2b6b9},
};
QColor blend(QColor a, QColor b, int percent) {
    auto merge = [percent](int x, int y) { return (x * (100 - percent) + y * percent + 50) / 100; };
    return QColor(merge(a.red(), b.red()), merge(a.green(), b.green()), merge(a.blue(), b.blue()));
}
} // namespace
QStringList themeNames() {
    QStringList result;
    for (auto &entry : themes)
        result.append(QString::fromUtf8(entry.name));
    return result;
}
int themeIndex() {
    const QSettings settings;
    const int selected = settings.value("desktop/themeIndex", -1).toInt();
    if (selected >= 0 && selected < int(std::size(themes)))
        return selected;
    switch (settings.value("desktop/style", 0).toInt()) {
    case 1:
        return 4;
    case 2:
        return 6;
    default:
        return 2;
    }
}
void theme() {
    QPalette p;
    p.setColor(QPalette::Window, QColor("#41464e"));
    p.setColor(QPalette::Base, QColor("#42474f"));
    p.setColor(QPalette::AlternateBase, QColor("#3c4149"));
    p.setColor(QPalette::Button, QColor("#393e47"));
    p.setColor(QPalette::Highlight, QColor("#4286ac"));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::PlaceholderText, QColor("#adb5c1"));
    p.setColor(QPalette::Light, QColor("#59616c"));
    p.setColor(QPalette::Dark, QColor("#242930"));
    p.setColor(QPalette::Mid, QColor("#343943"));
    p.setColor(QPalette::ToolTipBase, QColor("#282e35"));
    p.setColor(QPalette::ToolTipText, Qt::white);
    for (auto r : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText}) {
        p.setColor(r, QColor("#f2f4f8"));
        p.setColor(QPalette::Disabled, r, QColor("#919aa8"));
    }
    QString sheet = QStringLiteral(R"(
        QWidget {font-size:13px}
        QWidget#mast {background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #40454e,stop:1 #333740);border-bottom:1px solid #242931}
        QWidget#bay, QFrame#side {background:#42474f;border:1px solid #2f343d}
        QWidget#shell {background:#2c3139}
        QToolButton[menuTop="true"],QToolButton[menuSide="true"] {border:1px solid transparent;border-radius:5px;color:#e8ebf1;font-size:14px;padding:3px 6px}
        QToolButton[menuTop="true"]:hover,QToolButton[menuSide="true"]:hover {background:#525964}
        QToolButton[menuTop="true"]:checked,QToolButton[menuSide="true"]:checked {background:#478eb8;border-color:#2c3e51;color:#fff}
        QLabel[section="true"] {background:#3b4049;border-bottom:1px solid #2c323b;color:#f0f2f5;font-size:14px;padding:5px 4px}
        QPushButton,QToolButton {border:1px solid #2d333d;border-radius:4px;
            background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #444a54,stop:1 #343943);padding:4px 8px;color:#f0f3f8}
        QToolButton {padding:4px}
        QPushButton:hover,QToolButton:hover {background:#505e70;border-color:#679bc0}
        QPushButton[primary="true"], QPushButton:checked,QToolButton:checked {background:#438db8;border-color:#326e93;color:#fff}
        QPushButton[primary="true"]:hover {background:#55a0ca}
        QPushButton:pressed,QToolButton:pressed {background:#326d94}
        QPushButton:disabled,QToolButton:disabled {color:#929ba9;background:#383e47;border-color:#353943}
        QLineEdit,QComboBox,QSpinBox,QDoubleSpinBox,QDateTimeEdit,QTimeEdit,QPlainTextEdit,QTextEdit {
            background:#3c4149;color:#f4f6fa;selection-background-color:#3c89b9;border:1px solid #2f353f;border-radius:3px;padding:3px 5px}
        QLineEdit:focus,QComboBox:focus,QSpinBox:focus,QDoubleSpinBox:focus {border-color:#59a8d6}
        QLineEdit:disabled,QComboBox:disabled,QSpinBox:disabled {color:#969fac}
        QHeaderView::section {background:#448bb5;border:0;border-right:1px solid #357090;border-bottom:1px solid #323a43;padding:4px 6px;color:#fff}
        QTreeView,QTableView,QListView {border:1px solid #313640;gridline-color:#333842;alternate-background-color:#3d424a;outline:0}
        QTreeView::item,QListView::item {padding:3px 0}
        QTreeView::item:selected,QListView::item:selected,QTableView::item:selected {color:white;background:#39759b}
        QGroupBox {border:1px solid #303640;border-radius:4px;margin-top:7px;padding-top:6px}
        QGroupBox::title {subcontrol-origin:margin;subcontrol-position:top left;left:8px;padding:0 4px;color:#e8edf5}
        QTabWidget::pane {border:1px solid #2c343c}
        QTabBar::tab {background:#363d47;border:1px solid #2c343c;color:#dce2ea;padding:6px 12px}
        QTabBar::tab:selected {background:#448bb5;color:#fff}
        QSplitter::handle {background:#2b3139}
        QStatusBar {background:#343943;border-top:1px solid #272b33;color:#d1deea}
        QStatusBar::item {border:none}
        QToolTip {background:#282f38;color:#f6f9ff;border:1px solid #676f7e;padding:4px}
        QScrollBar:vertical{width:10px;background:#363b43;margin:0}
        QScrollBar::handle:vertical{background:#626c77;border-radius:4px;min-height:28px}
        QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0}
        QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:none}
        QMenu {background:#363e49;border:1px solid #242a34;padding:4px}
        QMenu::item {padding:6px 26px 6px 14px}
        QMenu::item:selected {background:#4387b0;color:#fff}
        QMenu::item:disabled {color:#858c99}
    )");
    const auto &t = themes[themeIndex()];
    const QColor bg = QColor::fromRgb(t.surface), field = QColor::fromRgb(t.field),
                 selected = QColor::fromRgb(t.selected), edge = QColor::fromRgb(t.border);
    const bool light = bg.lightness() > 160;
    const QColor ink(light ? "#17212a" : "#f2f4f8");
    const QColor subdued = blend(bg, ink, 60);
    const QColor outline = blend(edge, ink, light ? 22 : 10);
    const QColor checked = light ? blend(selected, QColor("#38688d"), 20) : selected;
    const QColor activeText = light ? QColor("#101c26") : QColor(Qt::white);
    const QColor other = blend(bg, ink, 5);
    const QColor hover = blend(field, ink, 12);
    const QColor marker = light ? QColor("#336991") : QColor("#78bee8");
    for (auto r : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text, QPalette::ToolTipText}) {
        p.setColor(r, ink);
        p.setColor(QPalette::Disabled, r, subdued);
    }
    p.setColor(QPalette::Window, bg);
    p.setColor(QPalette::Base, bg);
    p.setColor(QPalette::Button, field);
    p.setColor(QPalette::AlternateBase, other);
    p.setColor(QPalette::Mid, outline);
    p.setColor(QPalette::Light, blend(bg, Qt::white, 17));
    p.setColor(QPalette::Dark, edge);
    p.setColor(QPalette::Highlight, checked);
    p.setColor(QPalette::HighlightedText, activeText);
    p.setColor(QPalette::PlaceholderText, subdued);
    p.setColor(QPalette::ToolTipBase, field);
    auto tone = [&](QColor old) -> QColor {
        switch (old.rgb() & 0xffffff) {
        case 0x438db8:
        case 0x448bb5:
        case 0x478eb8:
        case 0x3c89b9:
        case 0x4387b0:
        case 0x39759b:
        case 0x326d94:
            return checked;
        case 0x55a0ca:
        case 0x505e70:
        case 0x525964:
            return hover;
        case 0x59a8d6:
        case 0x679bc0:
            return marker;
        case 0x42474f:
            return bg;
        case 0x3d424a:
            return other;
        case 0x444a54:
            return blend(field, Qt::white, 6);
        case 0x969fac:
        case 0x929ba9:
        case 0x858c99:
            return subdued;
        case 0x626c77:
            return blend(field, ink, 33);
        case 0xffffff:
            return activeText;
        default:
            if (old.value() > 190)
                return ink;
            return old.value() < 66 || old.saturation() > 100 ? outline : field;
        }
    };
    const QRegularExpression hues(QStringLiteral("#(?:[0-9a-fA-F]{6}|fff)\\b"));
    const auto base = sheet;
    auto matches = hues.globalMatch(base);
    sheet.clear();
    qsizetype pos = 0;
    while (matches.hasNext()) {
        auto hit = matches.next();
        sheet += base.mid(pos, hit.capturedStart() - pos) + tone(QColor(hit.captured())).name();
        pos = hit.capturedEnd();
    }
    sheet += base.mid(pos);
    // The icons and the fixed video/telemetry overlays are light foregrounds.
    if (light)
        sheet += QStringLiteral(R"(
        QWidget#mast,QStatusBar {background:#384554;color:white}
        QStatusBar QCheckBox,QWidget#mast QLabel {color:white}
        QToolButton[menuTop="true"],QToolButton[menuSide="true"] {background:#455567;color:white}
        QToolButton[menuTop="true"]:checked,QToolButton[menuSide="true"]:checked {background:#2876a0;color:white}
        QToolButton[menuTop="true"]:hover,QToolButton[menuSide="true"]:hover {background:#537590;color:white}
        QPushButton:checked,QToolButton:checked,QPushButton[primary="true"] {border-color:#326d94}
    )");
    qApp->setPalette(p);
    qApp->setStyleSheet(sheet);
}
} // namespace console
