#pragma once

#include "monitoring/live/Alerts.h"
#include "monitoring/live/Metrics.h"
#include "monitoring/live/Probe.h"
#include "monitoring/live/UpdateAlerts.h"

#include <QHash>
#include <QJsonObject>
#include <QString>

class Events;
class Loop;
class Hosts;
class Vault;
class Router;

/**
 * The monitoring of the hosts: the reachability probe and the readings (resources, updates, SSH security). Starts
 * once the frontend has the list (op "monitor.start"); readings go out as "metrics" events. Main thread.
 */
class Monitor {
public:
    Monitor(Events &events, Loop &loop, Hosts &hosts, Vault &vault);
    /** Registers its requests. */
    void ops(Router &router);

private:
    void launch();
    /** The hosts whose reading is due: every few minutes, rarer after an error, at once when the vault opens. */
    void readDue();
    void refresh(const QString &id, bool force);
    /** A round of the probe ended: the states for the list, and the alerts that come of them. */
    void probed(const QHash<QString, Host::Reach> &states);
    /** A good reading: a disk that has become nearly full is told, once. */
    void checkDisks(const QString &id, const QJsonObject &reading);
    /** The updates of a host whose connection just worked, a few times a day, for the notifications (UpdateAlerts). */
    void readUpdates(const Host &h);
    /** Updates read, here or because a page asked: what is news is told soon, with that of the other hosts. */
    void checkUpdates(const QString &id, const QJsonObject &updates);
    void saveUpdateAlerts();
    /** The "updateAlerts" setting. */
    static bool updateAlertsOn();
    QList<Probe::Target> targets() const;
    static int probeMinutes();
    /** The minutes as they can be: 0 (never) or at least Probe::MIN_MINUTES. */
    static int minutes(int n);

    Events &events;
    Loop &loop;
    Hosts &hosts;
    Vault &vault;
    Probe probe;
    Metrics metrics;
    Alerts alerts;
    UpdateAlerts updateAlerts;
    /** What was last written of updateAlerts. */
    QJsonObject updateAlertsSaved;
    /** The round that settles a missed answer is on its way. */
    bool secondLook = false;
    /** The notification of the updates is on its way. */
    bool gathering = false;
    /** host id -> when its updates are to be read again. */
    QHash<QString, qint64> updatesDue;
    /** host id -> the last reading sent. */
    QHash<QString, QJsonObject> resources;
    bool launched = false;
    bool vaultWasOpen = false;
};
