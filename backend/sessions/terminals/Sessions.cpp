#include "sessions/terminals/Sessions.h"

#include "base/core/Error.h"
#include "base/config/I18n.h"
#include "base/core/Params.h"
#include "base/core/Runtime.h"
#include "hosts/list/Hosts.h"
#include "hosts/routes/Jumps.h"
#include "sessions/terminals/LocalShell.h"
#include "ssh/Ssh.h"
#include "ssh/Tunnel.h"
#include "vault/Vault.h"
#include "vault/VaultAccess.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <algorithm>
#include <mutex>

namespace {
QString text(const QJsonValue &a) {
    return a.isObject() && a.toObject().contains("text") ? a["text"].toString() : QString();
}
}  // namespace

SshPrompts Sessions::prompts(const QString &sid, const Host &host) {
    struct State {
        std::mutex m;
        bool triedSaved = false, wasSaved = false;
        QString toRemember;
    };
    auto st = std::make_shared<State>();
    QString id = host.id(), name = host.name(), destination = host.destination();
    SshPrompts p;
    Prompter &prompter = this->prompter;
    VaultAccess &vaultAccess = this->vaultAccess;
    Activity &activity = this->activity;
    Loop &loop = this->loop;
    p.confirm = [=, &prompter](const QString &message) {
        QJsonValue a = prompter.ask("confirm", {{"session", sid}, {"title", I18n::t("ssh.unknownHost", name)},
                                               {"message", message}, {"action", I18n::t("ssh.acceptConnect")}});
        return a.toBool();
    };
    p.password = [=, &prompter, &vaultAccess](const QString &message) {
        QString saved;
        bool first;
        {
            std::lock_guard<std::mutex> l(st->m);
            first = !st->triedSaved;
            st->triedSaved = true;
        }
        if (first && !id.isEmpty() && vaultAccess.vault().exists() && vaultAccess.unlock(I18n::t("ssh.passwordFor", destination)))
            saved = vaultAccess.vault().password(id);
        if (!saved.isNull()) {
            std::lock_guard<std::mutex> l(st->m);
            st->wasSaved = true;
            return saved;
        }
        bool rejected;
        {
            std::lock_guard<std::mutex> l(st->m);
            rejected = st->wasSaved;
        }
        QString question = rejected ? I18n::t("ssh.savedRejected") + "\n" + message : message;
        QJsonValue a = prompter.ask("password", {{"session", sid}, {"title", I18n::t("ssh.passwordFor", destination)}, {"message", question},
                                                {"note", I18n::t("ssh.passwordNote")}, {"remember", I18n::t("ssh.remember")}});
        QString typed = text(a);
        std::lock_guard<std::mutex> l(st->m);
        st->toRemember = !typed.isNull() && a["remember"].toBool() ? typed : QString();
        return typed;
    };
    p.passphrase = [=, &prompter](const QString &message) {
        return text(prompter.ask("secret", {{"session", sid}, {"title", I18n::t("ssh.keyFor", destination)}, {"message", message},
                                           {"note", I18n::t("ssh.passphraseNotSaved")}}));
    };
    p.reply = [=, &prompter](const QString &question) {
        return text(prompter.ask("secret", {{"session", sid}, {"title", I18n::t("ssh.signIn", destination)}, {"message", question},
                                           {"note", I18n::t("ssh.answerNotSaved")}}));
    };
    p.authenticated = [=, &vaultAccess, &activity, &loop] {
        QString secret;
        {
            std::lock_guard<std::mutex> l(st->m);
            secret = st->toRemember;
            st->toRemember.clear();
        }
        if (secret.isEmpty() || id.isEmpty()) return;
        // On a thread of its own: the connection must not wait for the master password.
        loop.work([&vaultAccess, &activity, id, name, secret] {
            if (!vaultAccess.unlock(I18n::t("ssh.remember"))) return;
            try {
                vaultAccess.vault().remember(id, secret);
            } catch (const Fail &f) {
                activity.done(name, I18n::t("vault.cannotSave", f.why), Activity::Outcome::Error, f.why);
            }
        });
    };
    return p;
}

Sessions::Sessions(Events &events, Loop &loop, Activity &activity, Prompter &prompter, VaultAccess &vaultAccess, Hosts &hosts)
    : events(events), loop(loop), activity(activity), prompter(prompter), vaultAccess(vaultAccess), hosts(hosts) {
    loop.onStop([this] {
        for (const QString &sid : live.keys()) close(sid);
        threads.join();
    });
}

void Sessions::ops(Router &router) {
    router.op("session.open", [this](const QJsonObject &m) { return open(m); });
    router.op("session.input", [this](const QJsonObject &m) {
        transport(Params::need(m, "session"))->send(Params::need(m, "data").toUtf8());
        return QJsonValue();
    });
    router.op("session.resize", [this](const QJsonObject &m) {
        transport(Params::need(m, "session"))->resize(Params::integer(m, "cols", 80), Params::integer(m, "rows", 24));
        return QJsonValue();
    });
    router.op("session.close", [this](const QJsonObject &m) {
        close(Params::need(m, "session"));
        return QJsonValue();
    });
    // The tunnels window's rows, before they are saved: what is wrong with each, and who else could reach it. The
    // rules are TunnelSpec's only, so the window and the backend cannot say different things.
    router.op("tunnel.check", [](const QJsonObject &m) {
        QJsonArray out;
        for (const QJsonValue &v : m["tunnels"].toArray()) {
            TunnelSpec t = TunnelSpec::from(v.toObject());
            QString problem = t.problem();
            out.append(QJsonObject{{"problem", problem.isEmpty() ? QJsonValue() : QJsonValue(problem)}, {"exposure", t.exposure()}});
        }
        return QJsonValue(out);
    });
    router.op("tunnel.list", [this](const QJsonObject &m) {
        QString sid = Params::need(m, "session");
        transport(sid);
        dropRemoved(sid);
        return QJsonValue(tunnelList(sid));
    });
    router.op("tunnel.start", [this](const QJsonObject &m) {
        QString sid = Params::need(m, "session");
        startTunnel(sid, Params::need(m, "tunnel"));
        return QJsonValue(tunnelList(sid));
    });
    router.op("tunnel.stop", [this](const QJsonObject &m) {
        QString sid = Params::need(m, "session");
        stopTunnel(sid, Params::need(m, "tunnel"));
        return QJsonValue(tunnelList(sid));
    });
    router.op("session.disconnectHost", [this](const QJsonObject &m) {
        QString h = Params::need(m, "host");
        for (const QString &sid : hostOf.keys())
            if (hostOf.value(sid) == h) close(sid);
        return QJsonValue();
    });
}

std::shared_ptr<Transport> Sessions::transport(const QString &sid) const {
    auto t = live.value(sid);
    if (!t) throw Fail{"No session " + sid};
    return t;
}

std::shared_ptr<SshConnection> Sessions::ssh(const QString &sid) const {
    auto shell = std::dynamic_pointer_cast<SshShell>(transport(sid));
    if (!shell) throw Fail{I18n::t("transfer.upload.onlySsh")};
    auto c = shell->connection();
    if (!c) throw Fail{I18n::t("ssh.notReady")};
    return c;
}

QString Sessions::host(const QString &sid) const {
    return hostOf.value(sid, "local");
}

void Sessions::close(const QString &sid) {
    stopTunnels(sid);
    auto t = live.take(sid);
    hostOf.remove(sid);
    if (t) t->close();
}

// ── Tunnels ──

QList<TunnelSpec> Sessions::specs(const QString &sid) const {
    QList<TunnelSpec> out;
    QString id = hostOf.value(sid);
    if (id.isEmpty() || id == "local") return out;
    for (const Host &h : hosts.all())
        if (h.id() == id)
            for (const QJsonValue &v : h.json["tunnels"].toArray()) out << TunnelSpec::from(v.toObject());
    return out;
}

void Sessions::startTunnel(const QString &sid, const QString &key) {
    if (running.value(sid).contains(key)) return;
    const QList<TunnelSpec> all = specs(sid);
    auto spec = std::find_if(all.begin(), all.end(), [&](const TunnelSpec &t) { return t.key() == key; });
    if (spec == all.end()) throw Fail{I18n::t("tunnel.unknown")};
    auto fail = [&](const QString &why) {
        tunnelErrors[sid][key] = why;
        tunnelsChanged(sid);
        throw Fail{why};
    };
    if (QString p = spec->problem(); !p.isEmpty()) fail(p);
    // The same forward in another terminal of the host: its port is taken there.
    for (auto it = running.begin(); it != running.end(); ++it)
        if (it.key() != sid && hostOf.value(it.key()) == hostOf.value(sid) && it.value().contains(key)) fail(I18n::t("tunnel.elsewhere"));
    std::shared_ptr<SshConnection> c;
    try {
        c = ssh(sid);
    } catch (const Fail &f) {
        fail(f.why);
    }
    auto t = std::make_shared<Tunnel>(c, *spec, [this, sid] { loop.post([this, sid] { tunnelsChanged(sid); }); });
    try {
        t->start();
    } catch (const SshError &e) {
        fail(e.message);
    }
    tunnelErrors[sid].remove(key);
    running[sid].insert(key, t);
    tunnelsChanged(sid);
}

void Sessions::stopTunnel(const QString &sid, const QString &key) {
    std::shared_ptr<Tunnel> t = running[sid].take(key);
    tunnelErrors[sid].remove(key);
    if (running[sid].isEmpty()) running.remove(sid);
    if (t) loop.work([t] { t->stop(); });
    tunnelsChanged(sid);
}

void Sessions::dropRemoved(const QString &sid) {
    // Taken out of the host, or changed (another port, another destination): what runs of it stops, and an old
    // error goes with it.
    QStringList kept;
    for (const TunnelSpec &t : specs(sid)) kept << t.key();
    for (const QString &key : running.value(sid).keys())
        if (!kept.contains(key)) {
            std::shared_ptr<Tunnel> t = running[sid].take(key);
            loop.work([t] { t->stop(); });
        }
    if (running.contains(sid) && running[sid].isEmpty()) running.remove(sid);
    if (tunnelErrors.contains(sid))
        for (const QString &key : tunnelErrors[sid].keys())
            if (!kept.contains(key)) tunnelErrors[sid].remove(key);
}

void Sessions::stopTunnels(const QString &sid) {
    for (const std::shared_ptr<Tunnel> &t : running.take(sid)) loop.work([t] { t->stop(); });
    tunnelErrors.remove(sid);
}

void Sessions::autoTunnels(const QString &sid) {
    if (!live.contains(sid)) return;
    for (const TunnelSpec &t : specs(sid)) {
        if (!t.autoStart) continue;
        bool elsewhere = false;
        for (auto it = running.begin(); it != running.end(); ++it)
            if (it.key() != sid && hostOf.value(it.key()) == hostOf.value(sid) && it.value().contains(t.key())) elsewhere = true;
        if (elsewhere) continue;
        try {
            startTunnel(sid, t.key());
        } catch (const Fail &) {
            // Kept with the forward, and said in the event: the terminal goes on.
        }
    }
}

QJsonArray Sessions::tunnelList(const QString &sid) {
    QJsonArray out;
    const QHash<QString, std::shared_ptr<Tunnel>> on = running.value(sid);
    const QHash<QString, QString> errors = tunnelErrors.value(sid);
    QStringList listed;
    auto item = [&](const TunnelSpec &spec) {
        QJsonObject o = spec.json();
        QString key = spec.key();
        o["key"] = key;
        o["command"] = spec.command();
        auto t = on.value(key);
        if (t) {
            o["state"] = "on";
            o["connections"] = t->connections();
            o["listening"] = t->port();
        } else {
            o["state"] = errors.contains(key) ? "error" : "off";
            if (errors.contains(key)) o["error"] = errors.value(key);
        }
        out.append(o);
        listed << key;
    };
    for (const TunnelSpec &spec : specs(sid)) item(spec);
    // Still running though taken out of the host meanwhile (until the frontend asks the list again, see
    // dropRemoved): listed, so it can be stopped.
    for (auto it = on.begin(); it != on.end(); ++it)
        if (!listed.contains(it.key())) item(it.value()->spec);
    return out;
}

void Sessions::tunnelsChanged(const QString &sid) {
    // A forward that ended by itself (the connection gone): its error kept, its threads waited for elsewhere.
    if (running.contains(sid)) {
        QHash<QString, std::shared_ptr<Tunnel>> &on = running[sid];
        for (auto it = on.begin(); it != on.end();) {
            QString why = it.value()->ended();
            if (why.isEmpty()) {
                ++it;
                continue;
            }
            tunnelErrors[sid][it.key()] = why;
            std::shared_ptr<Tunnel> t = it.value();
            loop.work([t] { t->stop(); });
            it = on.erase(it);
        }
        if (on.isEmpty()) running.remove(sid);
    }
    if (!live.contains(sid)) return;
    events.event("tunnels", {{"session", sid}, {"tunnels", tunnelList(sid)}});
}

QJsonObject Sessions::open(const QJsonObject &m) {
    QString sid = "s" + QString::number(++next);
    std::shared_ptr<Transport> t;
    QString title, hostId;
    int task = 0;
    if (Params::flag(m, "local")) {
        t = std::make_shared<LocalShell>();
        QString shell = qEnvironmentVariable("SHELL");
        title = shell.trimmed().isEmpty() ? "bash" : QFileInfo(shell).fileName();
        hostId = "local";
    } else {
        Host h = hosts.host(Params::need(m, "host"));
        Jumps::Route route = Jumps::resolve(h, hosts.all());
        auto shell = std::make_shared<SshShell>(h, route.hops, route.error, [this, sid](const Host &x) { return prompts(sid, x); });
        QString id = h.id();
        shell->onOs = [this, id](const QString &os) { loop.post([this, id, os] { hosts.refreshOs(id, os); }); };
        t = shell;
        title = h.name();
        hostId = h.id();
        task = activity.task(h.name(), I18n::t("task.sshSession", h.destination()));
    }
    live.insert(sid, t);
    hostOf.insert(sid, hostId);
    t->onData = [this, sid](const QString &d) { events.event("data", {{"session", sid}, {"data", d}}); };
    t->onStall = [this, sid](bool stalled, int ms) { events.event("stall", {{"session", sid}, {"stalled", stalled}, {"ms", ms}}); };
    auto log = std::make_shared<std::atomic<int>>(task);
    std::weak_ptr<Transport> weak = t;
    using State = Transport::State;
    t->onState = [this, sid, hostId, log, weak](State state, const QString &message) {
        events.event("state", {{"session", sid}, {"state", Transport::name(state)}, {"message", message.isNull() ? QJsonValue() : QJsonValue(message)}});
        if (state == State::Connected && hostId != "local")
            loop.post([this, hostId, sid] {
                hosts.refreshStatuses({{hostId, Host::Reach::Online}});
                autoTunnels(sid);
                tunnelsChanged(sid);
            });
        // Only the first outcome goes in the log: connected, or why it never was.
        if (state != State::Connecting) {
            int line = log->exchange(0);
            if (line) {
                if (state == State::Connected) activity.finish(line, Activity::Outcome::Ok);
                else activity.finish(line, Activity::Outcome::Error, message.isEmpty() ? I18n::t("task.connectionClosed") : message);
            }
        }
        if (state == State::Closed || state == State::Error)
            loop.post([this, sid, weak] {
                // Only if it is still this one (an id is never reused, but be sure).
                if (live.value(sid) == weak.lock()) {
                    stopTunnels(sid);
                    live.remove(sid);
                    hostOf.remove(sid);
                }
            });
    };
    // Launched once the reply has gone: a local shell is connected and prints its prompt at once, and an event of a
    // session the frontend does not know yet (its id comes in the reply) would be dropped, the terminal left on
    // "connecting" and without its prompt.
    int cols = Params::integer(m, "cols", 80), rows = Params::integer(m, "rows", 24);
    loop.post([this, sid, t, cols, rows] {
        if (live.value(sid) == t) t->launch(threads, cols, rows);
    });
    return {{"session", sid}, {"title", title}, {"host", hostId}};
}
