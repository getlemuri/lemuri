#pragma once

#include <QJsonObject>
#include <QString>

class Model;
class QWidget;

/**
 * The forwards of a host (ssh -L, -R, -D), as hosts.json keeps them in its "tunnels": a row each, checked as they are
 * typed, saved with the host. Started and stopped from the terminal's tunnels button.
 */
namespace TunnelsDialog {
void open(Model *model, QWidget *parent, const QString &hostId);
/** Where a running local forward opens in a browser: https for the ports that serve it (Proxmox, Cockpit...). */
QString browserAddress(const QJsonObject &tunnel);
}  // namespace TunnelsDialog
