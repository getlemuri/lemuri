#include "monitoring/live/Monitor.h"

#include "base/core/Error.h"
#include "base/core/Params.h"
#include "base/config/Prefs.h"
#include "base/core/Runtime.h"
#include "base/core/TestHooks.h"
#include "hosts/list/Hosts.h"
#include "hosts/routes/Jumps.h"
#include "vault/Vault.h"
#include "vault/VaultAccess.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

namespace {
/** A good reading is taken again after this. */
constexpr qint64 READ_EVERY_MS = 5 * 60'000;
/** After an error, much later: many failed logins trigger fail2ban. */
constexpr qint64 RETRY_AFTER_ERROR_MS = 30 * 60'000;
/** A server that missed an answer is tried again after this, not at the next round. */
constexpr int SECOND_LOOK_MS = 60'000;
/** The updates are read again after this, and sooner after an error: the package lists change once or twice a day. */
constexpr qint64 UPDATES_EVERY_MS = 6 * 60 * 60'000, UPDATES_RETRY_MS = 60 * 60'000;
/** After the first news, the time for the other hosts to be read: one notification for all of them. */
constexpr int GATHER_MS = 2 * 60'000;

QString compact(const QJsonObject &o) {
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}
}  // namespace

Monitor::Monitor(Events &events, Loop &loop, Hosts &hosts, Vault &vault) : events(events), loop(loop), hosts(hosts), vault(vault), metrics(&vault) {
    hosts.listChanged = [this] {
        if (!launched) return;
        probe.list(targets());
        readDue();
    };
    hosts.removed = [this](const QString &id) {
        metrics.forget(id);
        resources.remove(id);
        alerts.forget(id);
        updatesDue.remove(id);
        updateAlerts.forget(id);
        saveUpdateAlerts();
    };
    alerts.setTold(QJsonDocument::fromJson(Prefs("lemuri/alerts").get("disks").toUtf8()).object());
    updateAlertsSaved = QJsonDocument::fromJson(Prefs("lemuri/alerts").get("updates").toUtf8()).object();
    updateAlerts.restore(updateAlertsSaved);
    loop.onStop([this] {
        probe.stop();
        metrics.stop();
    });
}

int Monitor::probeMinutes() {
    return minutes(Prefs("lemuri/ui").getInt("probeMinutes", Probe::DEFAULT_MINUTES));
}

int Monitor::minutes(int n) {
    // Every minute was a choice once: it becomes the shortest there is now.
    return n <= 0 ? 0 : std::max(Probe::MIN_MINUTES, n);
}

QList<Probe::Target> Monitor::targets() const {
    QList<Probe::Target> l;
    for (const Host &h : hosts.all()) {
        // Behind a jump host only the first hop can be reached from here: if it answers, the way in is open.
        Jumps::Route r = Jumps::resolve(h, hosts.all());
        const Host &first = r.hops.isEmpty() ? h : r.hops.first();
        l.append({h.id(), first.address(), first.port()});
    }
    return l;
}

void Monitor::ops(Router &router) {
    router.op("monitor.start", [this](const QJsonObject &) {
        launch();
        return QJsonValue();
    });
    router.op("monitor.probeMinutes", [this](const QJsonObject &m) {
        if (m.contains("minutes")) {
            int n = minutes(Params::integer(m, "minutes", Probe::DEFAULT_MINUTES));
            Prefs("lemuri/ui").put("probeMinutes", QString::number(n));
            probe.every(n);
        }
        return QJsonValue(probeMinutes());
    });
    router.op("monitor.tryAll", [this](const QJsonObject &) {
        probe.all();
        return QJsonValue();
    });
    router.op("metrics.refresh", [this](const QJsonObject &m) {
        refresh(Params::need(m, "host"), Params::flag(m, "force"));
        return QJsonValue();
    });
    router.op("metrics.last", [this](const QJsonObject &) {
        QJsonObject r;
        for (auto it = resources.begin(); it != resources.end(); ++it) r[it.key()] = it.value();
        return r;
    });
    router.op("metrics.history", [this](const QJsonObject &m) {
        QString id = Params::need(m, "host");
        return QJsonObject{{"cpu", metrics.cpuHistory(id)}, {"running", metrics.running(id)}};
    });
    router.later("host.updates", [this](const QJsonObject &m, const Reply &r) {
        const Host &h = hosts.host(Params::need(m, "host"));
        metrics.updates(h, Jumps::resolve(h, hosts.all()), Params::flag(m, "force"), [this, r, id = h.id()](const QJsonObject &u) {
            r.ok(u);
            loop.post([this, id, u] { checkUpdates(id, u); });
        });
    });
    router.later("host.security", [this](const QJsonObject &m, const Reply &r) {
        const Host &h = hosts.host(Params::need(m, "host"));
        metrics.security(h, Jumps::resolve(h, hosts.all()), Params::flag(m, "force"), [r](const QJsonObject &s) { r.ok(s); });
    });
}

void Monitor::launch() {
    if (launched) return;
    launched = true;
    probe.every(probeMinutes());
    probe.launch([this](const QHash<QString, Host::Reach> &states) { loop.post([this, states] { probed(states); }); },
                 [this](const QString &id) { return metrics.connected(id); });
    probe.list(targets());
    // The check is cheap and often, so that unlocking the vault shows up soon; the readings keep their own pace.
    auto *timer = new QTimer(&loop);
    QObject::connect(timer, &QTimer::timeout, &loop, [this] { readDue(); });
    timer->start(30'000);
    readDue();
}

void Monitor::readDue() {
    if (probeMinutes() == 0) return;
    bool open = vault.isOpen();
    bool unlocked = open && !vaultWasOpen;
    vaultWasOpen = open;
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const Host &h : hosts.all()) {
        if (h.received()) continue;
        auto it = resources.constFind(h.id());
        if (it == resources.constEnd()) {
            refresh(h.id(), false);
            continue;
        }
        qint64 age = now - (*it)["when"].toInteger();
        if (age >= ((*it)["error"].isString() ? (unlocked ? 0 : RETRY_AFTER_ERROR_MS) : READ_EVERY_MS)) refresh(h.id(), false);
    }
}

void Monitor::refresh(const QString &id, bool force) {
    const Host &h = hosts.host(id);
    metrics.refresh(h, Jumps::resolve(h, hosts.all()), force, [this, id](const QJsonObject &e) {
        loop.post([this, id, e] {
            if (!hosts.find(id)) return;
            resources.insert(id, e);
            events.event("metrics", {{"host", id}, {"result", e}});
            checkDisks(id, e);
            if (!e["error"].isString() && e["resources"].isObject()) readUpdates(hosts.host(id));
        });
    });
}

void Monitor::probed(const QHash<QString, Host::Reach> &states) {
    hosts.refreshStatuses(states);
    QList<Alerts::Outcome> outcomes;
    for (const Probe::Target &t : targets())
        if (auto it = states.constFind(t.id); it != states.constEnd())
            outcomes << Alerts::Outcome{t.id, t.address + ":" + QString::number(t.port), *it == Host::Reach::Online};
    for (const Alerts::Alert &a : alerts.probed(outcomes)) events.event("alert", a.json());
    // Never on its own means this too.
    if (secondLook || !alerts.inDoubt() || probeMinutes() == 0) return;
    secondLook = true;
    // Every host is knocked on, those with a connection open too: whether the others answer says if it is the network.
    QTimer::singleShot(SECOND_LOOK_MS, &loop, [this] {
        secondLook = false;
        if (alerts.inDoubt() && probeMinutes() != 0) probe.all(true);
    });
}

void Monitor::checkDisks(const QString &id, const QJsonObject &reading) {
    // With an error the resources are the ones of the last good reading: nothing new.
    if (reading["error"].isString() || !reading["resources"].isObject()) return;
    const QJsonObject before = alerts.told();
    if (auto a = alerts.disks(id, reading["resources"].toObject())) events.event("alert", a->json());
    if (const QJsonObject now = alerts.told(); now != before) Prefs("lemuri/alerts").put("disks", compact(now));
}

bool Monitor::updateAlertsOn() {
    return Prefs("lemuri/ui").getBool("updateAlerts", true);
}

void Monitor::readUpdates(const Host &h) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (h.received() || probeMinutes() == 0 || now < updatesDue.value(h.id()) || !updateAlertsOn()) return;
    // Until it answers, as if it had failed.
    updatesDue.insert(h.id(), now + UPDATES_RETRY_MS);
    metrics.updates(h, Jumps::resolve(h, hosts.all()), false, [this, id = h.id()](const QJsonObject &u) {
        loop.post([this, id, u] { checkUpdates(id, u); });
    });
}

void Monitor::checkUpdates(const QString &id, const QJsonObject &updates) {
    const Host *h = hosts.find(id);
    if (!h || h->received() || updates["error"].isString()) return;
    // The outcome may be one kept from a while ago.
    const qint64 when = updates["when"].toInteger();
    updatesDue.insert(id, when + UPDATES_EVERY_MS);
    updateAlerts.read(id, updates, when);
    saveUpdateAlerts();
    if (gathering || !updateAlertsOn() || probeMinutes() == 0 || !updateAlerts.due(QDateTime::currentMSecsSinceEpoch())) return;
    gathering = true;
    QTimer::singleShot(int(TestHooks::number("LEMURI_ALERTS_GATHER_MS", GATHER_MS)), &loop, [this] {
        gathering = false;
        // Turned off meanwhile: not told, so not counted as told either.
        if (!updateAlertsOn() || probeMinutes() == 0) return;
        if (auto a = updateAlerts.take(QDateTime::currentMSecsSinceEpoch())) {
            saveUpdateAlerts();
            events.event("alert", a->json());
        }
    });
}

void Monitor::saveUpdateAlerts() {
    const QJsonObject now = updateAlerts.saved();
    if (now == updateAlertsSaved) return;
    updateAlertsSaved = now;
    Prefs("lemuri/alerts").put("updates", compact(now));
}
