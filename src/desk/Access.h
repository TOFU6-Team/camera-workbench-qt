#pragma once
#include "Store.h"
#include <QWidget>

struct Access {
    Profile device;
    QString user, secret;
    bool control = true, data = true, video = true, sub = false, retry = true, shared = true;
    bool saved = false, startup = false;
    QString url() const;
    QString identity() const;
    bool needsLogin() const;
    static Access from(const Profile &p);
    static bool edit(QWidget *parent, Store &store, Access &plan, bool test);
    static bool restore(Store &store, Access &plan);
    static void forgetStartup();
    static void forgetProfile(const Profile &p);
};
namespace discovery {
QUrl address(const QByteArray &packet, const QString &sender, const QString &id);
QUrl choose(QWidget *parent);
QList<QUrl> chooseSeveral(QWidget *parent);
QList<QUrl> simulate(QWidget *parent, bool multiple, quint16 loopbackPort);
} // namespace discovery
