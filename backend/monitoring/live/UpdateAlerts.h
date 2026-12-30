#pragma once

#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <optional>

/**
 * When pending updates are worth a notification, without ever becoming noise: only security updates and a restart
 * needed, every server in one notification, one a day at most, and nothing told twice. Only the rules, without timers
 * or network: Monitor gives it the readings (Metrics::updates) and sends what it returns.
 *
 * A server that installs its updates by itself is told only if they are still there after PATIENCE_MS: then its
 * automatic updates do not work. Where the package manager cannot tell which updates are for security, nothing is said.
 */
class UpdateAlerts {
public:
    static constexpr qint64 HOUR_MS = 60 * 60'000;
    /** The least time between two notifications: what comes meanwhile waits for the next one. */
    static constexpr qint64 GAP_MS = 24 * HOUR_MS;
    static constexpr qint64 PATIENCE_MS = 48 * HOUR_MS;
    /** Without a reading for this long, nobody knows whether the updates were there all along: counted afresh. */
    static constexpr qint64 UNSEEN_MS = 24 * HOUR_MS;
    /** A reading older than this is not told: the server may have been updated since. */
    static constexpr qint64 FRESH_MS = 12 * HOUR_MS;

    struct Alert {
        /** Host id -> its security updates. */
        QMap<QString, int> security;
        /** The servers to restart. */
        QStringList reboot;
        QJsonObject json() const;
    };

    void read(const QString &id, const QJsonObject &updates, qint64 now);
    /** There is something to tell, and enough time has passed since the last notification. */
    bool due(qint64 now) const;
    /** What to tell, all together; from here on it counts as told. */
    std::optional<Alert> take(qint64 now);
    void forget(const QString &id);

    /** What was told and when, kept between two starts. */
    QJsonObject saved() const;
    void restore(const QJsonObject &o);

private:
    struct Seen {
        /** Now, as last read. */
        int security = 0;
        bool reboot = false, automatic = false;
        /** Already told. */
        int told = 0;
        bool rebootTold = false;
        /** Security updates have been pending since; 0 when there are none. */
        qint64 since = 0;
        qint64 when = 0;
    };
    static bool newSecurity(const Seen &s, qint64 now);
    static bool newReboot(const Seen &s, qint64 now);

    QHash<QString, Seen> seen;
    qint64 last = 0;
};
