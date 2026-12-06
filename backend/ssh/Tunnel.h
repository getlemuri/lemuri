#pragma once

#include "base/core/Runtime.h"

#include <QJsonObject>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

class SshConnection;
typedef struct ssh_channel_struct *ssh_channel;

/**
 * A forward of a host, as hosts.json keeps it in the host's "tunnels" list:
 * {"name", "kind": "local" | "remote" | "socks", "bind", "port", "toHost", "toPort", "auto"}.
 *  - local (ssh -L): a port of this computer (on `bind`, 127.0.0.1 unless said) leads to toHost:toPort as the server
 *    sees it: a web page, a database on the server's network;
 *  - remote (ssh -R): a port of the server (on `bind` there, its loopback unless said) leads to toHost:toPort as this
 *    computer sees it;
 *  - socks (ssh -D): a SOCKS5 proxy on a port of this computer, each connection going out from the server.
 * `auto`: started as soon as a terminal of the host connects.
 */
struct TunnelSpec {
    enum class Kind { Local, Remote, Socks };
    Kind kind = Kind::Local;
    QString name, bind, toHost;
    int port = 0, toPort = 0;
    bool autoStart = false;

    static TunnelSpec from(const QJsonObject &o);
    QJsonObject json() const;
    /** It listens on loopback (this computer's, or the server's for remote): no one else can use it. */
    bool loopback() const;
    /**
     * Who else can reach it: "here" (loopback only), "network" (a local or SOCKS port on another address: anyone on
     * this computer's network), "internet" (a remote port on another address: anyone who reaches the server, often
     * the whole Internet, if the server allows it). The one rule; the tunnels window asks it (tunnel.check).
     */
    QString exposure() const;
    /** What is wrong with it, for the user; empty if nothing. */
    QString problem() const;
    /** The same forward, whatever its name: what the frontend names it by to start and stop it. */
    QString key() const;
    /** As ssh would be given it: "-L 8006:localhost:8006", "-D 1080". */
    QString command() const;
    /** The address it listens on: here for local and socks, on the server for remote. */
    QString listenAddress() const;
};

/**
 * A forward running on a session's connection: a thread that listens (on this computer, or asks the server to) and,
 * for each connection, a thread that carries its bytes over an SSH channel, through the connection's lock (see
 * SshConnection::withSession). It ends with stop(), or by itself when the connection goes.
 */
class Tunnel {
public:
    /** `changed`: from its threads, when the connections are counted again or it stops by itself. */
    Tunnel(std::shared_ptr<SshConnection> conn, TunnelSpec spec, std::function<void()> changed);
    ~Tunnel();
    Tunnel(const Tunnel &) = delete;
    Tunnel &operator=(const Tunnel &) = delete;

    /** The connections one tunnel carries at most at once: past them a new one is refused. */
    static constexpr int MAX_CONNECTIONS = 64;

    /** Listens and serves; throws SshError if it cannot (the port taken, refused by the server). */
    void start();
    /** Stops listening and closes its connections; waits for its threads. */
    void stop();

    const TunnelSpec spec;
    /** The connections it carries right now. */
    int connections() const { return open; }
    /** Ended by itself (the connection to the server gone): why. Empty while it runs. */
    QString ended() const;
    /** The port it listens on, once started (the one the system chose, if spec.port was 0). */
    int port() const { return bound; }

private:
    void acceptLoop();
    void remoteLoop();
    /** A connection to the local or SOCKS port: its channel opened, then carried. */
    void serve(int fd);
    /** The SOCKS5 greeting and request of a client: where it wants to go. False if it is not one we serve. */
    bool socks(int fd, QString *host, int *port);
    /** Bytes both ways between the channel and the socket, until both ends are done, either fails, or stop(). */
    void carry(ssh_channel channel, int fd);
    void finish(const QString &why);
    /** A connection the server forwarded to this remote tunnel's port: carried, unless stopping or full. */
    bool arrived(ssh_channel channel);
    /** `work` on a thread of its own, unless MAX_CONNECTIONS are being served already. */
    bool client(std::function<void()> work);
    std::atomic<int> serving{0};

    std::shared_ptr<SshConnection> conn;
    std::function<void()> changed;
    std::atomic<bool> stopping{false};
    std::atomic<int> open{0};
    int listener = -1;
    int bound = 0;
    bool remoteListening = false;
    std::thread main;
    ThreadGroup clients;
    mutable std::mutex m;
    QString why;
};
