#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <optional>

/**
 * What of the monitoring is worth a notification: a server that answered and stopped, one that is back, a disk nearly
 * full. Only the rules, without timers or network: Monitor gives it the outcomes and sends what it returns.
 *
 * A server is down after not answering twice in a row: one missed answer is a restart or a moment of bad network.
 * Only servers that have answered since the start: one that was already off is in the list, not news. When every
 * server stops together it is this computer's network, and that is one alert, not one per server.
 */
class Alerts {
public:
    enum class Kind { Down, Up, Network, NetworkBack, Disk };
    struct Alert {
        Kind kind;
        QStringList hosts;
        /** Disk: the fullest one and how full, 0 to 1. */
        QString mount;
        double used = 0;
        QJsonObject json() const;
    };
    struct Outcome {
        QString id;
        /** What was knocked on, "address:port": another one, and the host starts afresh. */
        QString where;
        bool up;
    };
    static constexpr int FAILURES = 2;
    /** A disk this full is told; again only after it went under DISK_AGAIN, not at every step around the limit. */
    static constexpr double DISK_FULL = 0.9, DISK_AGAIN = 0.87;

    QList<Alert> probed(const QList<Outcome> &outcomes);
    /** Whether a server that answered has just missed one: worth trying again before the next round. */
    bool inDoubt() const;
    std::optional<Alert> disks(const QString &id, const QJsonObject &resources);
    void forget(const QString &id);

    /** The disks already told, host id -> mounts: kept between two starts, so that a full one is not told at each. */
    QJsonObject told() const;
    void setTold(const QJsonObject &disks);

private:
    struct Seen {
        QString where;
        bool answered = false, down = false;
        int failures = 0;
    };
    /** Some server answers, as far as the last outcome of each says. */
    bool answering() const;

    QHash<QString, Seen> seen;
    QHash<QString, QSet<QString>> full;
    bool out = false;
};
