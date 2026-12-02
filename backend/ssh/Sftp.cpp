#include "ssh/Sftp.h"

#include "base/system/Handles.h"
#include "base/config/I18n.h"
#include "ssh/Ssh.h"

#include <QFile>
#include <deque>
#include <fcntl.h>
#include <libssh/libssh.h>
#include <libssh/sftp.h>

// libssh 0.11 sends reads and writes ahead (sftp_aio); 0.10, the oldest the package is built with (Ubuntu 24.04),
// only reads (sftp_async_read, deprecated in 0.11).
// LEMURI_SFTP_NO_AIO: the 0.10 way with a 0.11 libssh, to try it.
#if LIBSSH_VERSION_INT >= SSH_VERSION_INT(0, 11, 0) && !defined(LEMURI_SFTP_NO_AIO)
#define LEMURI_SFTP_AIO
#endif

namespace {
constexpr int CHUNK = 32 * 1024;
/**
 * One read or write waits a whole round trip for its answer: 32 KB at a time, 40 ms away, is under 1 MB/s whatever
 * the line. So a transfer keeps this much asked for ahead of what has come back, as OpenSSH's sftp does.
 */
constexpr qint64 AHEAD = 4 * 1024 * 1024;
/** What a read asks for: libssh 0.11 lowers it to what the server takes (its "limits", 32 KB if it does not say). */
#ifdef LEMURI_SFTP_AIO
constexpr size_t READ = 256 * 1024;
#else
// Without the server's limits: 64 KB, what every OpenSSH answers whole. A shorter answer is still read right.
constexpr size_t READ = 64 * 1024;
#endif
constexpr qint64 WRITE = 256 * 1024;

using Attributes = Owned<sftp_attributes_struct, sftp_attributes_free>;
using Text = Owned<char, ssh_string_free_char>;


Sftp::Attrs attrs(sftp_attributes a) {
    Sftp::Attrs r;
    if (!a) return r;
    r.exists = true;
    r.dir = a->type == SSH_FILEXFER_TYPE_DIRECTORY;
    r.link = a->type == SSH_FILEXFER_TYPE_SYMLINK;
    r.regular = a->type == SSH_FILEXFER_TYPE_REGULAR;
    r.size = qint64(a->size);
    if (a->flags & SSH_FILEXFER_ATTR_ACMODTIME) r.mtime = qint64(a->mtime);
    return r;
}

QString sftpError(int code) {
    switch (code) {
    case SSH_FX_NO_SUCH_FILE: return "No such file";
    case SSH_FX_PERMISSION_DENIED: return "Permission denied";
    case SSH_FX_FAILURE: return "Failure";
    case SSH_FX_NO_SUCH_PATH: return "No such path";
    case SSH_FX_FILE_ALREADY_EXISTS: return "File already exists";
    case SSH_FX_WRITE_PROTECT: return "Write protected";
    case SSH_FX_NO_MEDIA: return "No media";
    case SSH_FX_CONNECTION_LOST: return "Connection lost";
    default: return QString("SFTP error %1").arg(code);
    }
}

}  // namespace

/**
 * An open remote file, closed on every way out: a request to the server, so under the connection's lock, and only
 * while the session is there (a disconnect frees it with everything it had open).
 */
class RemoteFile {
public:
    RemoteFile(sftp_file f, SshConnection &conn) : f(f), conn(conn) {}
    ~RemoteFile() {
        conn.ifConnected([this](ssh_session) { sftp_close(f); });
    }
    RemoteFile(const RemoteFile &) = delete;
    RemoteFile &operator=(const RemoteFile &) = delete;
    sftp_file get() const { return f; }

private:
    sftp_file f;
    SshConnection &conn;
};

Sftp::Sftp(std::shared_ptr<SshConnection> c) : conn(std::move(c)) {
    conn->users++;
    try {
        conn->withSession([this](ssh_session session) {
            sftp = sftp_new(session);
            if (!sftp || sftp_init(sftp) != SSH_OK) {
                QString why = QString::fromUtf8(ssh_get_error(session));
                if (sftp) sftp_free(sftp);
                sftp = nullptr;
                throw SshError{Ssh::explain(why), why};
            }
        });
    } catch (...) {
        conn->users--;
        throw;
    }
}

Sftp::~Sftp() {
    // A disconnect has freed it with its session already.
    if (sftp) conn->ifConnected([this](ssh_session) { sftp_free(sftp); });
    conn->users--;
}

void Sftp::fail(const QString &what) {
    QString why = sftpError(sftp_get_error(sftp));
    QString detail = what.isEmpty() ? why : what + ": " + why;
    throw SshError{Ssh::explain(detail), detail};
}

QString Sftp::join(const QString &folder, const QString &name) {
    return folder.endsWith('/') ? folder + name : folder + "/" + name;
}

QString Sftp::lastName(const QString &path) {
    QString p = path.endsWith('/') && path.size() > 1 ? path.chopped(1) : path;
    return p.mid(p.lastIndexOf('/') + 1);
}

bool Sftp::safeLocalName(const QString &n) {
    if (n.isEmpty() || n == "." || n == ".." || n.contains('/') || n.contains('\\')) return false;
    for (QChar c : n)
        if (c.category() == QChar::Other_Control) return false;
    return true;
}

QString Sftp::home() {
    return conn->withSession([&](ssh_session) {
        Text p(sftp_canonicalize_path(sftp, "."));
        if (!p) fail(".");
        return QString::fromUtf8(p.get());
    });
}

QString Sftp::canonical(const QString &path) {
    return conn->withSession([&](ssh_session) {
        Text p(sftp_canonicalize_path(sftp, path.toUtf8().constData()));
        if (!p) fail(path);
        return QString::fromUtf8(p.get());
    });
}

Sftp::Attrs Sftp::stat(const QString &path) {
    return conn->withSession([&](ssh_session) {
        Attributes a(sftp_stat(sftp, path.toUtf8().constData()));
        return attrs(a.get());
    });
}

Sftp::Attrs Sftp::lstat(const QString &path) {
    return conn->withSession([&](ssh_session) {
        Attributes a(sftp_lstat(sftp, path.toUtf8().constData()));
        return attrs(a.get());
    });
}

QList<Sftp::Entry> Sftp::list(const QString &path) {
    return conn->withSession([&](ssh_session) {
        Owned<sftp_dir_struct, sftp_closedir> d(sftp_opendir(sftp, path.toUtf8().constData()));
        if (!d) fail(path);
        QList<Entry> r;
        while (Attributes a{sftp_readdir(sftp, d.get())}) {
            QString name = QString::fromUtf8(a->name);
            if (name != "." && name != "..") r << Entry{name, attrs(a.get())};
        }
        return r;
    });
}

void Sftp::mkdir(const QString &path) {
    conn->withSession([&](ssh_session) {
        if (sftp_mkdir(sftp, path.toUtf8().constData(), 0755) != SSH_OK) fail(path);
    });
}

void Sftp::rename(const QString &from, const QString &to) {
    conn->withSession([&](ssh_session) {
        if (sftp_rename(sftp, from.toUtf8().constData(), to.toUtf8().constData()) != SSH_OK) fail(to);
    });
}

void Sftp::remove(const QString &path) {
    conn->withSession([&](ssh_session) {
        if (sftp_unlink(sftp, path.toUtf8().constData()) != SSH_OK) fail(path);
    });
}

void Sftp::rmdir(const QString &path) {
    conn->withSession([&](ssh_session) {
        if (sftp_rmdir(sftp, path.toUtf8().constData()) != SSH_OK) fail(path);
    });
}

std::unique_ptr<RemoteFile> Sftp::openFile(const QString &path, int flags, int mode) {
    return conn->withSession([&](ssh_session) {
        sftp_file opened = sftp_open(sftp, path.toUtf8().constData(), flags, mode_t(mode));
        if (!opened) fail(path);
        return std::make_unique<RemoteFile>(opened, *conn);
    });
}

QByteArray Sftp::head(const QString &path, int n) {
    std::unique_ptr<RemoteFile> f = openFile(path, O_RDONLY, 0);
    return conn->withSession([&](ssh_session) {
        QByteArray out(n, '\0');
        ssize_t got = sftp_read(f->get(), out.data(), size_t(n));
        if (got < 0) fail(path);
        out.truncate(got);
        return out;
    });
}

void Sftp::upload(const QString &local, const QString &remote, const Progress &progress) {
    QFile in(local);
    if (!in.open(QIODevice::ReadOnly)) throw SshError{in.errorString(), local + ": " + in.errorString()};
    std::unique_ptr<RemoteFile> f = openFile(remote, O_WRONLY | O_CREAT | O_TRUNC, 0644);
#ifdef LEMURI_SFTP_AIO
    // Writes sent ahead (libssh copies the bytes as it sends them): each one counted when the server confirms it.
    struct Write {
        sftp_aio aio;
        qint64 length;
    };
    std::deque<Write> flight;
    qint64 ahead = 0;
    // An error leaves writes unanswered: their handles go with it.
    struct Abandon {
        std::deque<Write> &w;
        ~Abandon() {
            for (Write &x : w) sftp_aio_free(x.aio);
        }
    } abandon{flight};
    bool stopped = false;
    auto confirm = [&] {
        Write w = flight.front();
        flight.pop_front();
        ahead -= w.length;
        ssize_t done = conn->withSession([&](ssh_session) { return sftp_aio_wait_write(&w.aio); });
        if (done < 0) fail(remote);
        if (!stopped && !progress(w.length)) stopped = true;
    };
    QByteArray buffer(WRITE, '\0');
    while (!stopped) {
        qint64 n = in.read(buffer.data(), WRITE);
        if (n < 0) throw SshError{in.errorString(), local + ": " + in.errorString()};
        if (n == 0) break;
        for (qint64 sent = 0; sent < n;) {
            Write w{nullptr, 0};
            w.length = conn->withSession([&](ssh_session) {
                ssize_t m = sftp_aio_begin_write(f->get(), buffer.constData() + sent, size_t(n - sent), &w.aio);
                if (m < 0) fail(remote);
                return qint64(m);
            });
            flight.push_back(w);
            ahead += w.length;
            sent += w.length;
        }
        while (ahead > AHEAD && !stopped) confirm();
    }
    // Cancelled too: what was sent is waited for, so the file is closed with nothing left on the way.
    while (!flight.empty()) confirm();
#else
    QByteArray buffer(CHUNK, '\0');
    for (;;) {
        qint64 n = in.read(buffer.data(), CHUNK);
        if (n < 0) throw SshError{in.errorString(), local + ": " + in.errorString()};
        if (n == 0) break;
        conn->withSession([&](ssh_session) {
            if (sftp_write(f->get(), buffer.constData(), size_t(n)) != n) fail(remote);
        });
        if (!progress(n)) break;
    }
#endif
}

void Sftp::download(const QString &remote, const QString &local, const Progress &progress) {
    QFile out(local);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) throw SshError{out.errorString(), local + ": " + out.errorString()};
    std::unique_ptr<RemoteFile> f = openFile(remote, O_RDONLY, 0);
    sftp_file file = f->get();
    QByteArray buffer(qsizetype(READ), '\0');
    // A read sent ahead: the bytes from `offset`, at most `length`.
    struct Read {
        quint64 offset = 0;
        qint64 length = 0;
#ifdef LEMURI_SFTP_AIO
        sftp_aio aio = nullptr;
#else
        uint32_t id = 0;
#endif
    };
    // Both under the connection's lock. libssh keeps an offset of its own, which it moves on at each read sent and
    // back after a short answer: each read is placed here, at `offset`, never where libssh left it.
    auto begin = [&](Read &r, quint64 offset, size_t length) {
        if (sftp_seek64(file, offset) < 0) fail(remote);
        r.offset = offset;
#ifdef LEMURI_SFTP_AIO
        ssize_t n = sftp_aio_begin_read(file, length, &r.aio);
        if (n < 0) fail(remote);
        r.length = n;
#else
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        int id = sftp_async_read_begin(file, uint32_t(length));
        QT_WARNING_POP
        if (id < 0) fail(remote);
        r.id = uint32_t(id);
        r.length = qint64(length);
#endif
    };
    // The bytes that came (in `buffer`), 0 at the end of the file.
    auto wait = [&](Read &r) {
#ifdef LEMURI_SFTP_AIO
        ssize_t got = sftp_aio_wait_read(&r.aio, buffer.data(), size_t(buffer.size()));
#else
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        ssize_t got = sftp_async_read(file, buffer.data(), uint32_t(r.length), r.id);
        QT_WARNING_POP
#endif
        // Past the end, libssh may give "end of file" as an error: it is the end all the same.
        if (got < 0 && sftp_get_error(sftp) == SSH_FX_EOF) got = 0;
        if (got < 0) fail(remote);
        return got;
    };

    std::deque<Read> flight;
#ifdef LEMURI_SFTP_AIO
    // At the end of the file, when stopped or on an error, the reads still on the way are not waited for (libssh
    // would wait for answers it no longer hands out): their handles are freed, the answers go with the SFTP channel.
    struct Abandon {
        std::deque<Read> &r;
        ~Abandon() {
            for (Read &x : r) sftp_aio_free(x.aio);
        }
    } abandon{flight};
#endif
    qint64 ahead = 0;
    quint64 next = 0;
    bool end = false;
    auto ask = [&] {
        conn->withSession([&](ssh_session) {
            while (ahead < AHEAD) {
                Read r;
                begin(r, next, READ);
                flight.push_back(r);
                ahead += r.length;
                next += quint64(r.length);
            }
        });
    };
    auto keep = [&](qint64 n) {
        if (out.write(buffer.constData(), n) != n) throw SshError{out.errorString(), local + ": " + out.errorString()};
        if (!progress(n)) end = true;
    };
    ask();
    while (!end && !flight.empty()) {
        Read r = flight.front();
        flight.pop_front();
        ahead -= r.length;
        ssize_t got = conn->withSession([&](ssh_session) { return wait(r); });
        if (got == 0) break;
        keep(got);
        // A shorter answer than asked (the end of the file, or a server that sends less at a time): the rest of that
        // piece is asked again from where it stopped, before the pieces after it are written.
        for (qint64 done = got; done < r.length && !end;) {
            ssize_t n = conn->withSession([&](ssh_session) {
                Read rest;
                begin(rest, r.offset + quint64(done), size_t(r.length - done));
                return wait(rest);
            });
            if (n == 0) {
                end = true;
                break;
            }
            keep(n);
            done += n;
        }
        if (!end) ask();
    }
}
