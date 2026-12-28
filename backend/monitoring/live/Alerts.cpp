#include "monitoring/live/Alerts.h"

#include <QJsonArray>
#include <algorithm>

QJsonObject Alerts::Alert::json() const {
    static const QHash<Kind, QString> names{{Kind::Down, "down"}, {Kind::Up, "up"}, {Kind::Network, "network"},
                                            {Kind::NetworkBack, "networkBack"}, {Kind::Disk, "disk"}};
    QJsonObject o{{"kind", names.value(kind)}, {"hosts", QJsonArray::fromStringList(hosts)}};
    if (kind == Kind::Disk) {
        o["mount"] = mount;
        o["used"] = used;
    }
    return o;
}

bool Alerts::answering() const {
    return std::any_of(seen.begin(), seen.end(), [](const Seen &s) { return s.answered && !s.down && s.failures == 0; });
}

bool Alerts::inDoubt() const {
    return !out && std::any_of(seen.begin(), seen.end(), [](const Seen &s) { return s.answered && !s.down && s.failures > 0; });
}

QList<Alerts::Alert> Alerts::probed(const QList<Outcome> &outcomes) {
    QList<Alert> alerts;
    QStringList back;
    for (const Outcome &o : outcomes) {
        Seen &s = seen[o.id];
        if (s.where != o.where) s = Seen{o.where};
        if (o.up) {
            if (s.down) back << o.id;
            s = Seen{o.where, true};
        } else if (s.answered && !s.down) {
            s.failures++;
        }
    }
    if (out) {
        if (!answering()) return alerts;
        // The network is back: those still silent are counted from now, and told if they stay so.
        out = false;
        for (Seen &s : seen) s.failures = std::min(s.failures, 1);
        alerts << Alert{Kind::NetworkBack, {}, {}};
    }
    if (!back.isEmpty()) alerts << Alert{Kind::Up, back, {}};
    QStringList down;
    QSet<QString> places;
    for (auto it = seen.begin(); it != seen.end(); ++it)
        if (it->answered && !it->down && it->failures >= FAILURES) {
            down << it.key();
            places << it->where;
        }
    if (down.isEmpty()) return alerts;
    down.sort();
    // Many servers behind one jump host are one place: that one is down, not the network.
    if (places.size() > 1 && !answering()) {
        out = true;
        alerts << Alert{Kind::Network, down, {}};
        return alerts;
    }
    for (const QString &id : down) seen[id].down = true;
    alerts << Alert{Kind::Down, down, {}};
    return alerts;
}

std::optional<Alerts::Alert> Alerts::disks(const QString &id, const QJsonObject &resources) {
    std::optional<Alert> alert;
    const QSet<QString> before = full.value(id);
    QSet<QString> now;
    for (const QJsonValue &v : resources["disks"].toArray()) {
        const double used = v["usedKb"].toDouble(), free = v["freeKb"].toDouble();
        if (used <= 0) continue;
        const QString mount = v["dot"].toString();
        const double quota = used / (used + free);
        if (quota < (before.contains(mount) ? DISK_AGAIN : DISK_FULL)) continue;
        now << mount;
        if (!before.contains(mount) && (!alert || quota > alert->used)) alert = Alert{Kind::Disk, {id}, mount, quota};
    }
    if (now.isEmpty()) full.remove(id);
    else full.insert(id, now);
    return alert;
}

void Alerts::forget(const QString &id) {
    seen.remove(id);
    full.remove(id);
}

QJsonObject Alerts::told() const {
    QJsonObject o;
    for (auto it = full.begin(); it != full.end(); ++it) {
        QStringList mounts(it->begin(), it->end());
        mounts.sort();
        o[it.key()] = QJsonArray::fromStringList(mounts);
    }
    return o;
}

void Alerts::setTold(const QJsonObject &disks) {
    full.clear();
    for (auto it = disks.begin(); it != disks.end(); ++it)
        for (const QJsonValue &m : it.value().toArray()) full[it.key()] << m.toString();
}
