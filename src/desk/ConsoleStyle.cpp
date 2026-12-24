#include "ConsoleStyle.h"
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
    clock->setAlignment(Qt::AlignCenter);
    details->setAlignment(Qt::AlignCenter);
    clock->setStyleSheet("font:23px 'Menlo','Consolas',monospace; color:#ffffff");
    details->setStyleSheet("font-size:11px;color:#d7dce4");
    v->addWidget(clock);
    v->addWidget(details);
    auto update = [clock, details] {
        const auto now = QDateTime::currentDateTime();
        clock->setText(now.toString("HH:mm:ss"));
        details->setText(now.toString("yyyy-MM-dd"));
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
                details->setToolTip(now.date().toString("yyyy-MM-dd") + "  ·  内存为活跃、有线和压缩页占比");
            }
            oldTotal = total;
            oldIdle = idle;
        }
#endif
    };
    auto *timer = new QTimer(widget);
    QObject::connect(timer, &QTimer::timeout, widget, update);
    timer->start(1000);
    update();
    widget->setFixedWidth(144);
    return widget;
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
    const int style = QSettings().value("desktop/style", 0).toInt();
    if (style == 1 || style == 2) {
        auto tone = [style](QColor color) {
            const int value = color.value();
            if (value > 198 || color.saturation() > 100)
                return color;
            if (style == 1)
                return QColor::fromHsv(212, qMin(145, 38 + color.saturation() * 2), qMax(24, value - 8));
            const int grey = qMax(19, value - 16);
            return QColor(grey, grey + 1, grey + 3);
        };
        for (auto role : {QPalette::Window, QPalette::Base, QPalette::AlternateBase, QPalette::Button,
                          QPalette::Dark, QPalette::Light, QPalette::Mid, QPalette::ToolTipBase})
            p.setColor(role, tone(p.color(role)));
        const QRegularExpression hues(QStringLiteral("#[0-9a-fA-F]{6}"));
        auto matches = hues.globalMatch(sheet);
        while (matches.hasNext()) {
            const auto match = matches.next();
            sheet.replace(match.capturedStart(), 7, tone(QColor(match.captured())).name());
        }
    }
    qApp->setPalette(p);
    qApp->setStyleSheet(sheet);
}
} // namespace console
