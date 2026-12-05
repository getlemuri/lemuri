#pragma once

#include "base/core/Runtime.h"
#include "sessions/terminals/Transport.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <memory>

class Events;
struct Host;
class Loop;
struct SshPrompts;
class Activity;
class Prompter;
class VaultAccess;
class Hosts;
class Router;
class SshConnection;
class Tunnel;
struct TunnelSpec;

/**
 * The terminals: SSH shells and the local one. Each runs on its own thread and talks to the frontend with "data" and
 * "state" events; the sign-in questions go to the frontend as asks, the vault's saved password first (see prompts).
 */
class Sessions {
public:
    Sessions(Events &events, Loop &loop, Activity &activity, Prompter &prompter, VaultAccess &vaultAccess, Hosts &hosts);
    /** Registers its requests. */
    void ops(Router &router);
    /** Throws Fail if there is no such session. */
    std::shared_ptr<Transport> transport(const QString &sid) const;
    /** The connection of an SSH session (SFTP goes over it); throws Fail for a local one or one not connected yet. */
    std::shared_ptr<SshConnection> ssh(const QString &sid) const;
    /** The id of the host of a session, or "local". */
    QString host(const QString &sid) const;

private:
    QJsonObject open(const QJsonObject &m);
    /**
     * The questions of an SSH sign-in for one server, asked to the frontend: the password saved in the vault is tried
     * first, once (unlocking the vault if it is locked); a password typed and accepted is saved if the user asked so.
     */
    SshPrompts prompts(const QString &sid, const Host &host);
    void close(const QString &sid);

    // ── Tunnels (see ssh/Tunnel.h): the forwards of a session's host, run on its connection ──
    /** The host's forwards, as saved. */
    QList<TunnelSpec> specs(const QString &sid) const;
    /** Starts the forward `key` of the session's host; throws Fail (its error also kept, and said in the event). */
    void startTunnel(const QString &sid, const QString &key);
    void stopTunnel(const QString &sid, const QString &key);
    /** All of a session's forwards, when it ends: stopped on a worker, since their threads are waited for. */
    void stopTunnels(const QString &sid);
    /** The forwards of the session no longer in its host (removed, or changed): stopped. */
    void dropRemoved(const QString &sid);
    /** The forwards marked "auto", once the session is connected, unless another session of the host runs them. */
    void autoTunnels(const QString &sid);
    /** The forwards of the session's host and how each one is doing, in a "tunnels" event. */
    QJsonArray tunnelList(const QString &sid);
    void tunnelsChanged(const QString &sid);
    QHash<QString, QHash<QString, std::shared_ptr<Tunnel>>> running;
    QHash<QString, QHash<QString, QString>> tunnelErrors;

    Events &events;
    Loop &loop;
    Activity &activity;
    Prompter &prompter;
    VaultAccess &vaultAccess;
    Hosts &hosts;
    QHash<QString, std::shared_ptr<Transport>> live;
    QHash<QString, QString> hostOf;
    int next = 0;
    /** The shells' threads, joined once they are all closed. */
    ThreadGroup threads;
};
