#include "ssh/Tunnel.h"

#include "base/config/I18n.h"
#include "base/system/Net.h"
#include "base/system/Posix.h"
#include "ssh/Ssh.h"

#include <QByteArray>
#include <QStringList>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <libssh/libssh.h>
#include <map>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

// ── The forward, as saved ──

namespace {
QString kindName(TunnelSpec::Kind k) {
    return k == TunnelSpec::Kind::Remote ? "remote" : k == TunnelSpec::Kind::Socks ? "socks" : "local";
}

bool validPort(int p) {
    return p > 0 && p < 65536;
}
}  // namespace

TunnelSpec TunnelSpec::from(const QJsonObject &o) {
    TunnelSpec s;
    QString k = o["kind"].toString();
    s.kind = k == "remote" ? Kind::Remote : k == "socks" ? Kind::Socks : Kind::Local;
    s.name = o["name"].toString().trimmed();
    s.bind = o["bind"].toString().trimmed();
    s.port = o["port"].toInt();
    s.toHost = o["toHost"].toString().trimmed();
    s.toPort = o["toPort"].toInt();
    s.autoStart = o["auto"].toBool();
    return s;
}

QJsonObject TunnelSpec::json() const {
    QJsonObject o{{"kind", kindName(kind)}, {"port", port}, {"auto", autoStart}};
    if (!name.isEmpty()) o["name"] = name;
    if (!bind.isEmpty()) o["bind"] = bind;
    if (kind != Kind::Socks) {
        o["toHost"] = toHost;
        o["toPort"] = toPort;
    }
    return o;
}

bool TunnelSpec::loopback() const {
    QString b = bind.trimmed().toLower();
    if (b.startsWith('[') && b.endsWith(']')) b = b.mid(1, b.size() - 2);
    return b.isEmpty() || b == "localhost" || b == "::1" || b.startsWith("127.");
}

QString TunnelSpec::exposure() const {
    if (loopback()) return "here";
    return kind == Kind::Remote ? "internet" : "network";
}

QString TunnelSpec::problem() const {
    if (!validPort(port)) return I18n::t("tunnel.badPort", QString::number(port));
    // A SOCKS proxy without authentication open to the network is an open proxy into the server's network, in
    // this computer's name: never, whatever hosts.json says.
    if (kind == Kind::Socks) return loopback() ? QString() : I18n::t("tunnel.socksOpen");
    if (toHost.isEmpty()) return I18n::t("tunnel.noDestination");
    if (!validPort(toPort)) return I18n::t("tunnel.badPort", QString::number(toPort));
    return {};
}

QString TunnelSpec::key() const {
    QString k = kindName(kind) + ":" + bind + ":" + QString::number(port);
    if (kind != Kind::Socks) k += ":" + toHost + ":" + QString::number(toPort);
    return k;
}

QString TunnelSpec::command() const {
    QString at = (bind.isEmpty() ? QString() : bind + ":") + QString::number(port);
    if (kind == Kind::Socks) return "-D " + at;
    return QString(kind == Kind::Remote ? "-R " : "-L ") + at + ":" + toHost + ":" + QString::number(toPort);
}

QString TunnelSpec::listenAddress() const {
    if (!bind.isEmpty()) return bind;
    return kind == Kind::Remote ? "localhost" : "127.0.0.1";
}

// ── Running ──

namespace {
/** Waits for `fd` to be readable (or writable) for at most `ms`; false on timeout or error. */
bool ready(int fd, short events, int ms) {
    pollfd p{fd, events, 0};
    int n;
    do n = ::poll(&p, 1, ms);
    while (n < 0 && errno == EINTR);
    return n > 0 && !(p.revents & (POLLERR | POLLNVAL));
}

/** Reads exactly `n` bytes within `ms` in all, unless `stop` comes first: the short handshakes of SOCKS. */
bool readExactly(int fd, char *to, int n, int ms, const std::atomic<bool> &stop) {
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (n > 0) {
        int left = int(std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count());
        if (left <= 0 || stop) return false;
        if (!ready(fd, POLLIN, std::min(left, 200))) continue;
        ssize_t r = ::read(fd, to, size_t(n));
        if (r < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (r <= 0) return false;
        to += r;
        n -= int(r);
    }
    return true;
}

bool sendAll(int fd, const char *p, ssize_t n) {
    while (n > 0) {
        ssize_t w = ::send(fd, p, size_t(n), MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && errno == EAGAIN) {
            if (!ready(fd, POLLOUT, 1000)) return false;
            continue;
        }
        if (w <= 0) return false;
        p += w;
        n -= w;
    }
    return true;
}

/** A listening TCP socket on address:port (a name, IPv4 or IPv6), non-blocking; -1 with errno set. */
int listenOn(const QString &address, int port, int *chosen) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo *found = nullptr;
    QByteArray a = address.toUtf8(), p = QByteArray::number(port);
    if (::getaddrinfo(a.constData(), p.constData(), &hints, &found) != 0 || !found) {
        errno = EADDRNOTAVAIL;
        return -1;
    }
    int fd = -1, error = 0;
    for (addrinfo *i = found; i; i = i->ai_next) {
        fd = Posix::socket(i->ai_family, i->ai_socktype, i->ai_protocol, true);
        if (fd < 0) {
            error = errno;
            continue;
        }
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (::bind(fd, i->ai_addr, i->ai_addrlen) == 0 && ::listen(fd, 64) == 0) break;
        error = errno;
        ::close(fd);
        fd = -1;
    }
    ::freeaddrinfo(found);
    if (fd < 0) {
        errno = error;
        return -1;
    }
    sockaddr_storage where{};
    socklen_t size = sizeof where;
    *chosen = port;
    if (::getsockname(fd, reinterpret_cast<sockaddr *>(&where), &size) == 0)
        *chosen = where.ss_family == AF_INET6 ? ntohs(reinterpret_cast<sockaddr_in6 *>(&where)->sin6_port)
                                              : ntohs(reinterpret_cast<sockaddr_in *>(&where)->sin_port);
    return fd;
}

QString lastError(ssh_session s) {
    return QString::fromUtf8(ssh_get_error(s));
}

/**
 * The remote forwards of each connection, by the port the server listens on. libssh gives the next forwarded
 * connection of a session whatever its port: whichever remote tunnel takes it hands it to the one of that port.
 */
std::mutex remoteLock;
std::map<std::pair<const SshConnection *, int>, Tunnel *> remotes;
}  // namespace

Tunnel::Tunnel(std::shared_ptr<SshConnection> conn, TunnelSpec spec, std::function<void()> changed)
    : spec(std::move(spec)), conn(std::move(conn)), changed(std::move(changed)) {}

Tunnel::~Tunnel() {
    stop();
}

QString Tunnel::ended() const {
    std::lock_guard<std::mutex> l(m);
    return why;
}

void Tunnel::start() {
    if (spec.kind == TunnelSpec::Kind::Remote) {
        // The server listens; the connections it gets come to this connection as channels, taken by remoteLoop.
        QString failed;
        int port = 0;
        QByteArray bind = spec.listenAddress().toUtf8();
        conn->withSession([&](ssh_session s) {
            if (ssh_channel_listen_forward(s, bind.constData(), spec.port, &port) != SSH_OK) failed = lastError(s);
        });
        if (!failed.isEmpty()) throw SshError{I18n::t("tunnel.refused", spec.listenAddress() + ":" + QString::number(spec.port)), failed};
        remoteListening = true;
        bound = port ? port : spec.port;
        {
            std::lock_guard<std::mutex> l(remoteLock);
            remotes[{conn.get(), bound}] = this;
        }
        conn->users++;
        main = std::thread([this] { remoteLoop(); });
        return;
    }
    listener = listenOn(spec.listenAddress(), spec.port, &bound);
    if (listener < 0) {
        QString detail = QString::fromLocal8Bit(std::strerror(errno));
        QString message = errno == EADDRINUSE ? I18n::t("tunnel.portTaken", QString::number(spec.port))
                                              : I18n::t("tunnel.cannotListen", spec.listenAddress() + ":" + QString::number(spec.port), detail);
        throw SshError{message, detail};
    }
    conn->users++;
    main = std::thread([this] { acceptLoop(); });
}

void Tunnel::stop() {
    stopping = true;
    if (remoteListening) {
        // No connection handed to it from now on: its threads can be waited for.
        std::lock_guard<std::mutex> l(remoteLock);
        auto it = remotes.find({conn.get(), bound});
        if (it != remotes.end() && it->second == this) remotes.erase(it);
    }
    if (main.joinable()) main.join();
    clients.join();
    if (listener >= 0) {
        ::close(listener);
        listener = -1;
        conn->users--;
    }
    if (remoteListening) {
        remoteListening = false;
        QByteArray bind = spec.listenAddress().toUtf8();
        int port = bound;
        conn->ifConnected([&](ssh_session s) { ssh_channel_cancel_forward(s, bind.constData(), port); });
        conn->users--;
    }
}

void Tunnel::finish(const QString &reason) {
    {
        std::lock_guard<std::mutex> l(m);
        if (why.isEmpty()) why = reason;
    }
    changed();
}

void Tunnel::acceptLoop() {
    while (!stopping) {
        if (conn->socket() < 0) {
            finish(I18n::t("tunnel.connectionGone"));
            return;
        }
        if (!ready(listener, POLLIN, 200)) continue;
        int fd = Posix::accept(listener, nullptr, nullptr);
        if (fd < 0) continue;
        int one = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        // Past MAX_CONNECTIONS (a browser on the SOCKS port opening a hundred): refused, the shell on the same
        // connection stays quick.
        if (!client([this, fd] { serve(fd); })) ::close(fd);
    }
}

void Tunnel::remoteLoop() {
    while (!stopping) {
        ssh_channel channel = nullptr;
        int port = 0;
        bool connected = conn->ifConnected([&](ssh_session s) {
            // libssh 0.10 and later (the least CMakeLists.txt takes); ssh_channel_accept_forward is deprecated there.
            char *origin = nullptr;
            channel = ssh_channel_open_forward_port(s, 0, &port, &origin, nullptr);
            if (origin) ssh_string_free_char(origin);
        });
        if (!connected) {
            finish(I18n::t("tunnel.connectionGone"));
            return;
        }
        if (!channel) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        // The tunnel of the port it came to, maybe another remote tunnel of this connection.
        bool taken = false;
        {
            std::lock_guard<std::mutex> l(remoteLock);
            auto it = remotes.find({conn.get(), port});
            if (it != remotes.end()) taken = it->second->arrived(channel);
        }
        if (!taken)
            conn->ifConnected([&](ssh_session) {
                ssh_channel_close(channel);
                ssh_channel_free(channel);
            });
    }
}

bool Tunnel::arrived(ssh_channel channel) {
    if (stopping) return false;
    return client([this, channel] {
        // To where this computer reaches: the server's side waits meanwhile.
        int fd = Net::connect(spec.toHost, spec.toPort, 5000);
        if (fd < 0) {
            conn->ifConnected([&](ssh_session) {
                ssh_channel_close(channel);
                ssh_channel_free(channel);
            });
            return;
        }
        int one = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        carry(channel, fd);
    });
}

bool Tunnel::client(std::function<void()> work) {
    if (++serving > MAX_CONNECTIONS) {
        serving--;
        return false;
    }
    clients.start([this, work = std::move(work)] {
        work();
        serving--;
    });
    return true;
}

bool Tunnel::socks(int fd, QString *host, int *port) {
    // RFC 1928: version 5, the methods offered; only "no authentication" is served (the port is this computer's).
    char head[2];
    if (!readExactly(fd, head, 2, 10000, stopping) || head[0] != 5) return false;
    QByteArray methods(quint8(head[1]), 0);
    if (!methods.isEmpty() && !readExactly(fd, methods.data(), int(methods.size()), 10000, stopping)) return false;
    if (!methods.contains(char(0))) {
        sendAll(fd, "\x05\xff", 2);
        return false;
    }
    if (!sendAll(fd, "\x05\x00", 2)) return false;
    char request[4];
    if (!readExactly(fd, request, 4, 10000, stopping) || request[0] != 5) return false;
    // CONNECT only: no BIND, no UDP.
    if (request[1] != 1) {
        sendAll(fd, "\x05\x07\x00\x01\x00\x00\x00\x00\x00\x00", 10);
        return false;
    }
    char type = request[3];
    if (type == 1) {
        unsigned char a[4];
        if (!readExactly(fd, reinterpret_cast<char *>(a), 4, 10000, stopping)) return false;
        *host = QString("%1.%2.%3.%4").arg(a[0]).arg(a[1]).arg(a[2]).arg(a[3]);
    } else if (type == 3) {
        char n;
        if (!readExactly(fd, &n, 1, 10000, stopping)) return false;
        QByteArray name(quint8(n), 0);
        if (!name.isEmpty() && !readExactly(fd, name.data(), int(name.size()), 10000, stopping)) return false;
        *host = QString::fromUtf8(name);
    } else if (type == 4) {
        unsigned char a[16];
        if (!readExactly(fd, reinterpret_cast<char *>(a), 16, 10000, stopping)) return false;
        QStringList groups;
        for (int i = 0; i < 16; i += 2) groups << QString::number((a[i] << 8) | a[i + 1], 16);
        *host = groups.join(':');
    } else {
        sendAll(fd, "\x05\x08\x00\x01\x00\x00\x00\x00\x00\x00", 10);
        return false;
    }
    unsigned char p[2];
    if (!readExactly(fd, reinterpret_cast<char *>(p), 2, 10000, stopping)) return false;
    *port = (p[0] << 8) | p[1];
    return !host->isEmpty() && *port > 0;
}

void Tunnel::serve(int fd) {
    QString host = spec.toHost;
    int port = spec.toPort;
    bool isSocks = spec.kind == TunnelSpec::Kind::Socks;
    if (isSocks && !socks(fd, &host, &port)) {
        ::close(fd);
        return;
    }
    ssh_channel channel = nullptr;
    QByteArray to = host.toUtf8();
    bool opened = conn->ifConnected([&](ssh_session s) {
        channel = ssh_channel_new(s);
        if (channel && ssh_channel_open_forward(channel, to.constData(), port, "127.0.0.1", bound) != SSH_OK) {
            ssh_channel_free(channel);
            channel = nullptr;
        }
    });
    if (!opened || !channel) {
        // SOCKS: "connection refused", so the browser says it instead of waiting.
        if (isSocks) sendAll(fd, "\x05\x05\x00\x01\x00\x00\x00\x00\x00\x00", 10);
        ::close(fd);
        return;
    }
    if (isSocks && !sendAll(fd, "\x05\x00\x00\x01\x00\x00\x00\x00\x00\x00", 10)) {
        conn->ifConnected([&](ssh_session) {
            ssh_channel_close(channel);
            ssh_channel_free(channel);
        });
        ::close(fd);
        return;
    }
    carry(channel, fd);
}

void Tunnel::carry(ssh_channel channel, int fd) {
    Posix::closeOnExec(fd, true);
    open++;
    changed();
    char buffer[32768];
    bool localDone = false, remoteDone = false, failed = false, toldLocal = false;
    while (!stopping && !failed && !(localDone && remoteDone)) {
        int wire = conn->socket();
        if (wire < 0) break;
        pollfd p[2] = {{fd, short(localDone ? 0 : POLLIN), 0}, {wire, POLLIN, 0}};
        ::poll(p, 2, 50);
        // From the server: read under the connection's lock, written to the socket without it (a slow reader here
        // must not hold up the shell and the transfers on the same connection).
        QByteArray got;
        bool connected = conn->ifConnected([&](ssh_session) {
            int n;
            while ((n = ssh_channel_read_nonblocking(channel, buffer, sizeof buffer, 0)) > 0) got.append(buffer, n);
            if (n == SSH_ERROR) failed = true;
            else if (!remoteDone && (ssh_channel_is_eof(channel) || ssh_channel_is_closed(channel))) remoteDone = true;
        });
        if (!connected) break;
        if (!got.isEmpty() && !sendAll(fd, got.constData(), got.size())) failed = true;
        if (remoteDone && got.isEmpty() && !toldLocal) {
            // The server's side has no more to send: the local side reads the end, and may still write.
            ::shutdown(fd, SHUT_WR);
            toldLocal = true;
        }
        if (!localDone && (p[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = ::read(fd, buffer, sizeof buffer);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n <= 0) {
                // The local side has no more to send: the server's side is told, and may still answer.
                localDone = true;
                conn->ifConnected([&](ssh_session) { ssh_channel_send_eof(channel); });
            } else if (!conn->ifConnected([&](ssh_session) {
                           if (ssh_channel_write(channel, buffer, uint32_t(n)) == SSH_ERROR) failed = true;
                       })) {
                break;
            }
        }
        // A closed channel with nothing left from it ends the connection even if the local side is still open.
        if (remoteDone && localDone) break;
        if (remoteDone && !(p[0].revents & POLLIN) && got.isEmpty()) {
            bool closed = false;
            conn->ifConnected([&](ssh_session) { closed = ssh_channel_is_closed(channel); });
            if (closed) break;
        }
    }
    conn->ifConnected([&](ssh_session) {
        ssh_channel_close(channel);
        ssh_channel_free(channel);
    });
    ::shutdown(fd, SHUT_RDWR);
    ::close(fd);
    open--;
    changed();
}
