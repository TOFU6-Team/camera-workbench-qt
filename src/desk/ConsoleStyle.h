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
    Tree
};
QIcon symbol(Symbol id);
QPixmap brand(int size = 48);
void theme();
QWidget *clockPanel();
} // namespace console
