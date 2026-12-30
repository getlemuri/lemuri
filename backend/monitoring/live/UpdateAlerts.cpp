#include "monitoring/live/UpdateAlerts.h"

#include <QJsonArray>
#include <algorithm>

namespace {
/** `then` is less than `span` ago. A time in the future (the clock was moved) is not. */
bool within(qint64 then, qint64 span, qint64 now) {
    return then <= now && now - then < span;
}
}  // namespace

QJsonObject UpdateAlerts::Alert::json() const {
    QStringList hosts = security.keys();
    for (const QString &id : reboot)
        if (!security.contains(id)) hosts << id;
    QJsonObject counts;
    for (auto it = security.begin(); it != security.end(); ++it) counts[it.key()] = it.value();
    return {{"kind", "updates"}, {"hosts", QJsonArray::fromStringList(hosts)}, {"security", counts}, {"reboot", QJsonArray::fromStringList(reboot)}};
}

void UpdateAlerts::read(const QString &id, const QJsonObject &updates, qint64 now) {
    // A failed reading says nothing, and neither does a system that cannot tell.
    if (updates["error"].isString()) return;
    const QJsonValue security = updates["security"], reboot = updates["reboot"];
    if (!security.isDouble() && !reboot.isBool()) return;
    Seen &s = seen[id];
    if (security.isDouble()) {
        s.security = std::max(0, security.toInt());
        if (s.security == 0) s.since = 0;
        else if (s.since == 0 || !within(s.when, UNSEEN_MS, now)) s.since = now;
        // Some were installed: the next ones are news again.
        s.told = std::min(s.told, s.security);
    }
    if (reboot.isBool()) {
        s.reboot = reboot.toBool();
        if (!s.reboot) s.rebootTold = false;
    }
    s.automatic = updates["automatic"].toBool();
    s.when = now;
}

bool UpdateAlerts::newSecurity(const Seen &s, qint64 now) {
    return s.security > s.told && within(s.when, FRESH_MS, now) && (!s.automatic || !within(s.since, PATIENCE_MS, now));
}

bool UpdateAlerts::newReboot(const Seen &s, qint64 now) {
    return s.reboot && !s.rebootTold && within(s.when, FRESH_MS, now);
}

bool UpdateAlerts::due(qint64 now) const {
    if (last > 0 && within(last, GAP_MS, now)) return false;
    return std::any_of(seen.begin(), seen.end(), [now](const Seen &s) { return newSecurity(s, now) || newReboot(s, now); });
}

std::optional<UpdateAlerts::Alert> UpdateAlerts::take(qint64 now) {
    if (!due(now)) return std::nullopt;
    Alert a;
    for (auto it = seen.begin(); it != seen.end(); ++it) {
        if (newSecurity(*it, now)) {
            a.security.insert(it.key(), it->security);
            it->told = it->security;
        }
        if (newReboot(*it, now)) {
            a.reboot << it.key();
            it->rebootTold = true;
        }
    }
    a.reboot.sort();
    last = now;
    return a;
}

void UpdateAlerts::forget(const QString &id) {
    seen.remove(id);
}

QJsonObject UpdateAlerts::saved() const {
    QJsonObject hosts;
    for (auto it = seen.begin(); it != seen.end(); ++it)
        // Nothing pending and nothing told: as a server never read.
        if (it->told > 0 || it->rebootTold || it->since > 0)
            hosts[it.key()] = QJsonObject{{"told", it->told}, {"reboot", it->rebootTold}, {"since", it->since}, {"when", it->when}};
    return {{"last", last}, {"hosts", hosts}};
}

void UpdateAlerts::restore(const QJsonObject &o) {
    seen.clear();
    last = o["last"].toInteger();
    const QJsonObject hosts = o["hosts"].toObject();
    for (auto it = hosts.begin(); it != hosts.end(); ++it) {
        const QJsonObject h = it.value().toObject();
        Seen s;
        s.told = h["told"].toInt();
        s.rebootTold = h["reboot"].toBool();
        s.since = h["since"].toInteger();
        s.when = h["when"].toInteger();
        seen.insert(it.key(), s);
    }
}
