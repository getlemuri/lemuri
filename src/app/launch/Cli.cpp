#include "app/launch/Cli.h"

#include "app/core/Backend.h"
#include "app/tools/Texts.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSocketNotifier>
#include <QStringDecoder>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace {
/** SIGWINCH writes here, the event loop reads: the terminal was resized. */
int winch[2] = {-1, -1};
void onWinch(int) {
    int saved = errno;
    char c = 0;
    (void)!::write(winch[1], &c, 1);
    errno = saved;
}

void out(int fd, const QByteArray &b) {
    qsizetype done = 0;
    while (done < b.size()) {
        ssize_t n = ::write(fd, b.constData() + done, size_t(b.size() - done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        done += n;
    }
}

/** A line for the user, on standard error: standard output is the server's. In raw mode a line ends with \r\n. */
void say(const QString &s) {
    out(STDERR_FILENO, (s + "\r\n").toUtf8());
}

QString destination(const QJsonObject &h) {
    QString d = h["user"].toString().isEmpty() ? h["address"].toString() : h["user"].toString() + "@" + h["address"].toString();
    int port = h["port"].toInt(22);
    return port == 22 ? d : d + ":" + QString::number(port);
}

/** The terminal: as the shell found it while asking, raw (every key to the server) during the session. */
class Tty {
public:
    Tty() { tty = ::isatty(STDIN_FILENO) && ::tcgetattr(STDIN_FILENO, &cooked) == 0; }
    ~Tty() { restore(); }
    void raw() {
        if (!tty || isRaw) return;
        termios t = cooked;
        ::cfmakeraw(&t);
        ::tcsetattr(STDIN_FILENO, TCSADRAIN, &t);
        isRaw = true;
    }
    void restore() {
        if (!tty || !isRaw) return;
        ::tcsetattr(STDIN_FILENO, TCSADRAIN, &cooked);
        isRaw = false;
    }
    bool isRawMode() const { return isRaw; }

    /** A line typed at the terminal, null at the end of input. `hidden`: not echoed (passwords). */
    QString line(const QString &prompt, bool hidden) {
        out(STDERR_FILENO, prompt.toUtf8());
        termios t = cooked;
        if (hidden) t.c_lflag &= ~tcflag_t(ECHO);
        if (tty) ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &t);
        QByteArray typed;
        bool end = false;
        for (;;) {
            char c;
            ssize_t n = ::read(STDIN_FILENO, &c, 1);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                end = true;
                break;
            }
            if (c == '\n') break;
            if (c != '\r') typed += c;
        }
        if (tty) ::tcsetattr(STDIN_FILENO, TCSADRAIN, &cooked);
        if (hidden || end) out(STDERR_FILENO, "\n");
        if (end && typed.isEmpty()) return QString();
        return typed.isEmpty() ? QString("") : QString::fromUtf8(typed);
    }

    /** A question answered y or n (s for sì); Enter gives `byDefault`. */
    bool yes(const QString &question, bool byDefault) {
        QString a = line(question + " [" + T(byDefault ? "cli.yesNo.yes" : "cli.yesNo.no") + "] ", false).trimmed().toLower();
        if (a.isNull()) return false;
        if (a.isEmpty()) return byDefault;
        return a == "y" || a == "yes" || a == "s" || a == "si" || a == "sì";
    }

private:
    bool tty = false, isRaw = false;
    termios cooked{};
};

class Client {
public:
    Client(QString wanted) : wanted(std::move(wanted)) {
        QObject::connect(&backend, &Backend::failed, [this](const QString &why) { end(1, "lemuri-core: " + why); });
        QObject::connect(&backend, &Backend::data, [](const QString &, const QString &text) { out(STDOUT_FILENO, text.toUtf8()); });
        QObject::connect(&backend, &Backend::state, [this](const QString &, const QString &state, const QString &) {
            if (state == "CONNECTED") {
                connected = true;
                startTyping();
            } else if (state == "CLOSED" || state == "ERROR") {
                // Why it ended is already on the terminal, in the shell's output (red for an error, grey for the end).
                end(state == "ERROR" || !connected ? 1 : 0, {});
            }
        });
        QObject::connect(&backend, &Backend::ask, [this](int ask, const QString &kind, const QJsonObject &m) { answer(ask, kind, m); });
    }

    void start() {
        // Its logs go to ~/.lemuri/logs: on the terminal they would cover the shell.
        backend.quiet();
        backend.start();
        backend.request("hello", {}, [this](const QJsonValue &hello, const QString &error) {
            if (!error.isEmpty()) return end(1, "lemuri-core: " + error);
            QString language = hello["language"].toString();
            backend.request("texts", {}, [this, language](const QJsonValue &all, const QString &) {
                Texts::load(all.toObject(), language);
                backend.request("hosts", {}, [this](const QJsonValue &ok, const QString &e) {
                    if (!e.isEmpty()) return end(1, e);
                    choose(ok["hosts"].toArray());
                });
            });
        });
    }

private:
    void choose(const QJsonArray &all) {
        QList<QJsonObject> hosts;
        for (const QJsonValue &v : all) hosts << v.toObject();
        std::sort(hosts.begin(), hosts.end(), [](const QJsonObject &a, const QJsonObject &b) {
            return a["name"].toString().compare(b["name"].toString(), Qt::CaseInsensitive) < 0;
        });
        if (wanted.isEmpty()) {
            list(hosts);
            return end(0, {});
        }
        // The name as written, then the address, then the names that contain it.
        QList<QJsonObject> found;
        for (const QJsonObject &h : hosts)
            if (h["name"].toString().compare(wanted, Qt::CaseInsensitive) == 0) found << h;
        if (found.isEmpty())
            for (const QJsonObject &h : hosts)
                if (h["address"].toString().compare(wanted, Qt::CaseInsensitive) == 0) found << h;
        if (found.isEmpty())
            for (const QJsonObject &h : hosts)
                if (h["name"].toString().contains(wanted, Qt::CaseInsensitive)) found << h;
        if (found.isEmpty()) {
            say(T("cli.notFound", wanted));
            list(hosts);
            return end(2, {});
        }
        if (found.size() > 1) {
            say(T("cli.several", wanted));
            list(found);
            return end(2, {});
        }
        open(found.first());
    }

    void list(const QList<QJsonObject> &hosts) {
        if (hosts.isEmpty()) return say(T("cli.noHosts"));
        qsizetype width = 0, to = 0;
        for (const QJsonObject &h : hosts) {
            width = std::max(width, h["name"].toString().size());
            to = std::max(to, destination(h).size());
        }
        for (const QJsonObject &h : hosts) {
            QString group = h["group"].toString();
            say(("  " + h["name"].toString().leftJustified(width + 2) + destination(h).leftJustified(to + 2) + group).trimmed().prepend("  "));
        }
    }

    void open(const QJsonObject &h) {
        say(T("cli.connecting", h["name"].toString(), destination(h)));
        auto [cols, rows] = size();
        backend.request("session.open", {{"host", h["id"].toString()}, {"cols", cols}, {"rows", rows}}, [this](const QJsonValue &ok, const QString &e) {
            if (!e.isEmpty()) return end(1, e);
            session = ok["session"].toString();
            startTyping();
        });
    }

    static std::pair<int, int> size() {
        winsize w{};
        if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0 && w.ws_col > 0 && w.ws_row > 0) return {w.ws_col, w.ws_row};
        return {80, 24};
    }

    /** Once connected and the session known: what is typed goes to the server, the terminal's size too. */
    void startTyping() {
        if (!connected || session.isEmpty() || input) return;
        tty.raw();
        input = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, qApp);
        QObject::connect(input, &QSocketNotifier::activated, [this] { typed(); });
        if (::pipe(winch) == 0) {
            ::fcntl(winch[0], F_SETFD, FD_CLOEXEC);
            ::fcntl(winch[1], F_SETFD, FD_CLOEXEC);
            ::fcntl(winch[1], F_SETFL, O_NONBLOCK);
            resized = new QSocketNotifier(winch[0], QSocketNotifier::Read, qApp);
            QObject::connect(resized, &QSocketNotifier::activated, [this] {
                char drain[64];
                while (::read(winch[0], drain, sizeof drain) == sizeof drain) {}
                resize();
            });
            struct sigaction sa{};
            sa.sa_handler = onWinch;
            sa.sa_flags = SA_RESTART;
            ::sigaction(SIGWINCH, &sa, nullptr);
        }
        resize();
    }

    void resize() {
        auto [cols, rows] = size();
        backend.request("session.resize", {{"session", session}, {"cols", cols}, {"rows", rows}});
    }

    void typed() {
        char buffer[4096];
        ssize_t n = ::read(STDIN_FILENO, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR) return;
        if (n <= 0) {
            // The end of the input (it was a pipe, or the terminal went): the session goes with it.
            input->setEnabled(false);
            backend.request("session.close", {{"session", session}});
            return;
        }
        // Stateful: a character cut in two by the read comes whole with the next one.
        QString text = decoder.decode(QByteArrayView(buffer, n));
        if (!text.isEmpty()) backend.request("session.input", {{"session", session}, {"data", text}});
    }

    /** A question of the sign-in, asked on the terminal as the window would ask it in a dialog. */
    void answer(int ask, const QString &kind, const QJsonObject &m) {
        // One may come during the session (the master password, to remember the one just typed).
        bool wasRaw = tty.isRawMode();
        tty.restore();
        if (input) input->setEnabled(false);
        backend.answer(ask, reply(kind, m));
        if (input) input->setEnabled(true);
        if (wasRaw) tty.raw();
    }

    QJsonValue reply(const QString &kind, const QJsonObject &m) {
        QString title = m["title"].toString(), message = m["message"].toString(), error = m["error"].toString();
        if (kind == "confirm") {
            say(title);
            if (!message.isEmpty()) say(message);
            return tty.yes(m["action"].toString("OK") + "?", false);
        }
        if (kind == "vault") {
            say(T("vault.unlock.title") + (message.isEmpty() ? "" : ": " + message));
            if (!error.isEmpty()) say(error);
            QString text = tty.line(T("vault.master") + ": ", true);
            return text.isNull() ? QJsonValue() : QJsonValue(QJsonObject{{"text", text}});
        }
        if (kind == "password" || kind == "secret") {
            // The password's title already names the server ("Password for root@host:22"): the question is libssh's.
            say(title);
            if (kind == "secret" && !message.isEmpty()) say(message);
            if (!m["note"].toString().isEmpty()) say(m["note"].toString());
            QString text = tty.line(T(kind == "password" ? "cli.password" : "cli.answer") + ": ", true);
            if (text.isNull()) return QJsonValue();
            QJsonObject a{{"text", text}};
            if (kind == "password") a["remember"] = tty.yes(m["remember"].toString() + "?", true);
            return a;
        }
        // A new vault, a pairing from the local network: in the window, not from here.
        return QJsonValue();
    }

    void end(int code, const QString &message) {
        if (ended) return;
        ended = true;
        if (input) input->setEnabled(false);
        tty.restore();
        // The ended shell hides the cursor (in the window nothing typed goes anywhere): here the terminal goes on.
        if (connected && ::isatty(STDOUT_FILENO)) out(STDOUT_FILENO, "\x1b[?25h\x1b[0m");
        if (!message.isEmpty()) say(message);
        QCoreApplication::exit(code);
    }

    QString wanted, session;
    Backend backend;
    Tty tty;
    QStringDecoder decoder{QStringDecoder::Utf8};
    QSocketNotifier *input = nullptr, *resized = nullptr;
    bool connected = false, ended = false;
};
}  // namespace

bool Cli::wanted(int argc, char *argv[]) {
    for (int i = 1; i < argc; i++)
        if (std::strcmp(argv[i], "--ssh") == 0 || std::strncmp(argv[i], "--ssh=", 6) == 0) return true;
    return false;
}

int Cli::ssh(int argc, char *argv[]) {
    QString name;
    for (int i = 1; i < argc; i++) {
        if (std::strcmp(argv[i], "--ssh") == 0 && i + 1 < argc && argv[i + 1][0] != '-') name = QString::fromLocal8Bit(argv[i + 1]);
        else if (std::strncmp(argv[i], "--ssh=", 6) == 0) name = QString::fromLocal8Bit(argv[i] + 6);
    }
    QCoreApplication app(argc, argv);
    app.setApplicationName("lemuri");
    int code;
    {
        Client client(name);
        QMetaObject::invokeMethod(&app, [&client] { client.start(); }, Qt::QueuedConnection);
        code = app.exec();
    }
    return code;
}
