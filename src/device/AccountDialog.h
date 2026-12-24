#pragma once
#include <QByteArray>
#include <QString>
#include <functional>
class QWidget;

// Returns an empty payload on cancellation or if the authenticated session changed.
QByteArray confirmDevicePassword(QWidget *parent, const QString &ip, int port, const QString &account,
                                 const std::function<bool()> &valid,
                                 const std::function<bool(const QString &)> &verifyCurrent);
