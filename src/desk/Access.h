#pragma once
#include "Store.h"
#include <QWidget>
#include <functional>

struct Access {
    Profile device;
    QString user, secret;
    bool control = true, data = true, video = true, sub = false, retry = true, shared = true;
    bool saved = false, startup = false;
    QString url() const;
    QString identity() const;
    bool needsLogin() const;
    static Access from(const Store &store, const Profile &p);
    static bool edit(QWidget *parent, Store &store, Access &plan, bool test);
    static bool restore(Store &store, Access &plan);
    static bool hasStartup(const Store &store, int id = 0);
    static bool forgetStartup(const Store &store);
    static void forgetProfile(const Store &store, const Profile &p);

  private:
    QString workspace;
};
namespace discovery {
QString templateStream(const QString &ip, bool sub = false);
QUrl address(const QByteArray &packet, const QString &sender, const QString &id);
QUrl choose(QWidget *parent);
struct Equipment {
    QString vendor, model, reportedMain;
    QString kind() const {
        return model.isEmpty() ? QString() : model.startsWith("48M-Tofu") ? "GSS" : "IPC";
    }
};
Equipment reported(QWidget *pane, const QUrl &endpoint);
using Import = std::function<bool(const QList<QUrl> &)>;
QWidget *embedded(Import add, quint16 loopbackPort = 0);
QList<QUrl> chooseSeveral(QWidget *parent);
QList<QUrl> simulate(QWidget *parent, bool multiple, quint16 loopbackPort);
} // namespace discovery
