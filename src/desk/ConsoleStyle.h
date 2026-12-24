#pragma once
#include <QtWidgets>
namespace console {
enum Symbol {
    Live,
    Replay,
    Map,
    Log,
    Settings,
    Rig,
    Camera,
    Scan,
    Target,
    Event,
    Network,
    Add,
    Stop,
    Edit,
    Bolt,
    Tree,
    Search,
    Printer,
    PdfFile,
    Workbook,
    Remove,
    Trash
};
QIcon symbol(Symbol id);
QPixmap brand(int size = 48);
QStringList themeNames();
int themeIndex();
void theme();
void information(QWidget *parent, const QString &title, const QString &body);
void showTip(QWidget *parent, const QString &body);
void dismissTips(QWidget *parent);
QWidget *clockPanel();
} // namespace console
