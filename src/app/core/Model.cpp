#include "app/core/Model.h"

#include "app/core/Backend.h"
#include "app/tools/Texts.h"
#include "terminal/TerminalView.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>

#include <algorithm>

// ── Host ──

Host Host::from(const QJsonObject &o) {
    Host h;
    h.json = o;
    h.id = o["id"].toString();
    h.name = o["name"].toString();
    h.group = o["group"].toString();
    h.address = o["address"].toString();
    // The backend's defaults, for a field it would never leave out anyway.
    h.user = o["user"].toString("root");
    QString auth = o["authMethod"].toString("KEY");
    h.auth = auth == "PASSWORD" ? Auth::Password : auth == "AGENT" ? Auth::Agent : Auth::Key;
    h.key = o["key"].toString();
    h.note = o["note"].toString();
    h.os = o["os"].toString();
    QString state = o["state"].toString();
    h.reach = state == "ONLINE" ? Reach::Online : state == "OFFLINE" ? Reach::Offline : Reach::Unknown;
    h.fromContact = o["fromContact"].toString();
    h.jump = o["jump"].toString();
    h.port = o["port"].toInt(22);
    h.received = o["received"].toBool();
    h.production = o["production"].toBool();
    return h;
}

QString Host::authName(Auth a) {
    return a == Auth::Password ? "PASSWORD" : a == Auth::Agent ? "AGENT" : "KEY";
}

Session::State Session::parse(const QString &state) {
    if (state == "CONNECTED") return State::Connected;
    if (state == "CLOSED") return State::Closed;
    if (state == "ERROR") return State::Error;
    return State::Connecting;
}

namespace {
Transfer::Outcome transferOutcome(const QString &o) {
    if (o == "DONE") return Transfer::Outcome::Done;
    if (o == "CANCELLED") return Transfer::Outcome::Cancelled;
    return Transfer::Outcome::Failed;
}

Model::TeamState teamState(const QString &s) {
    return s == "READY" ? Model::TeamState::Ready : Model::TeamState::VaultLocked;
}

Model::LanState lanState(const QString &s) {
    if (s == "ACTIVE") return Model::LanState::Active;
    if (s == "VAULT_LOCKED") return Model::LanState::VaultLocked;
    if (s == "ERROR") return Model::LanState::Error;
    return Model::LanState::Off;
}
}  // namespace

// ── Pane ──

QList<Session *> Pane::sessions() const {
    QList<Session *> all;
    collect(all);
    return all;
}

void Pane::collect(QList<Session *> &all) const {
    if (!divided()) all.append(leaf);
    else {
        a->collect(all);
        b->collect(all);
    }
}

bool Pane::split(Session *target, Session *added, bool sideBySide) {
    if (!divided()) {
        if (leaf != target) return false;
        a = std::make_unique<Pane>(target);
        b = std::make_unique<Pane>(added);
        across = sideBySide;
        divider = 0.5;
        leaf = nullptr;
        return true;
    }
    return a->split(target, added, sideBySide) || b->split(target, added, sideBySide);
}

Pane *Pane::holding(const QList<Session *> &cells) {
    QList<Session *> mine = sessions();
    if (mine == cells) return this;
    if (divided())
        for (Pane *p : {a.get(), b.get()})
            if (Pane *found = p->holding(cells)) return found;
    return nullptr;
}

void Pane::fill(const QList<Session *> &cells, bool rows) {
    a.reset();
    b.reset();
    leaf = nullptr;
    divider = 0.5;
    if (cells.size() == 1) {
        leaf = cells[0];
        return;
    }
    // One line: its two cells. More: the first line, then the others in the rest, each line as tall as the others.
    qsizetype lines = (cells.size() + 1) / 2;
    QList<Session *> head = lines == 1 ? cells.mid(0, 1) : cells.mid(0, 2);
    QList<Session *> rest = lines == 1 ? cells.mid(1) : cells.mid(2);
    across = lines == 1 ? rows : !rows;
    divider = lines == 1 ? 0.5 : 1.0 / double(lines);
    a = std::make_unique<Pane>(nullptr);
    b = std::make_unique<Pane>(nullptr);
    a->fill(head, rows);
    b->fill(rest, rows);
}

bool Pane::arrange(const QList<Session *> &cells, bool rows) {
    if (cells.isEmpty()) return false;
    Pane *p = holding(cells.mid(0, cells.size() - 1));
    if (!p) return false;
    p->fill(cells, rows);
    return true;
}

bool Pane::replace(Session *old, Session *fresh) {
    if (!divided()) {
        if (leaf != old) return false;
        leaf = fresh;
        return true;
    }
    return a->replace(old, fresh) || b->replace(old, fresh);
}

bool Pane::remove(Session *s) {
    if (!divided()) return false;
    for (int i = 0; i < 2; i++) {
        Pane *gone = i == 0 ? a.get() : b.get();
        if (gone->divided() || gone->leaf != s) continue;
        std::unique_ptr<Pane> kept = std::move(i == 0 ? b : a);
        leaf = kept->leaf;
        across = kept->across;
        divider = kept->divider;
        a = std::move(kept->a);
        b = std::move(kept->b);
        return true;
    }
    return a->remove(s) || b->remove(s);
}

// ── Model ──

Model::Model(Backend *backend, QObject *parent) : QObject(parent) {
    d.backend = backend;
    QString shell = qEnvironmentVariable("SHELL");
    local.id = Host::LOCAL;
    local.name = shell.isEmpty() ? "bash" : QFileInfo(shell).fileName();
    local.user = qEnvironmentVariable("USER", qEnvironmentVariable("LOGNAME"));
    local.address = "localhost";

    connect(d.backend, &Backend::data, this, [this](const QString &id, const QString &text) {
        if (Session *s = byBackend(id)) s->view->write(text);
    });
    connect(d.backend, &Backend::state, this, [this](const QString &id, const QString &state, const QString &message) {
        if (Session *s = byBackend(id)) onState(s, Session::parse(state), message);
    });
    connect(d.backend, &Backend::event, this, &Model::onEvent);
}

void Model::request(const QString &op, const QJsonObject &params, std::function<void(const QJsonValue &)> ok,
                    std::function<void(const QString &)> failed) {
    // LEMURI_SHOT: the pictures without a screen read nothing from the servers, unless the backend is a demo that
    // makes the readings up (LEMURI_SHOT_DEMO, the website's pictures).
    static const bool offline = qEnvironmentVariableIsSet("LEMURI_SHOT") && !qEnvironmentVariableIsSet("LEMURI_SHOT_DEMO");
    if (offline && (op == "metrics.refresh" || op == "host.updates" || op == "host.security")) return;
    d.backend->request(op, params, [this, op, ok, failed](const QJsonValue &v, const QString &error) {
        if (!error.isEmpty()) {
            if (failed) failed(error);
            else emit warning("Lemuri", error);
            return;
        }
        if (ok) ok(v);
    });
}

void Model::request(const QObject *owner, const QString &op, const QJsonObject &params, std::function<void(const QJsonValue &)> ok,
                    std::function<void(const QString &)> failed) {
    QPointer<const QObject> alive(owner);
    request(op, params, ok ? std::function<void(const QJsonValue &)>([alive, ok](const QJsonValue &v) { if (alive) ok(v); }) : nullptr,
            failed ? std::function<void(const QString &)>([alive, failed](const QString &e) { if (alive) failed(e); }) : nullptr);
}

void Model::onEvent(const QString &name, const QJsonObject &m) {
    if (name == "tunnels") {
        if (Session *s = byBackend(m["session"].toString())) {
            s->tunnels = m["tunnels"].toArray();
            emit tunnelsChanged(s);
        }
    } else if (name == "stall") {
        Session *s = byBackend(m["session"].toString());
        if (s && s->view) s->view->setStalled(m["stalled"].toBool(), m["ms"].toInt());
    } else if (name == "hosts") {
        showHosts(m);
    } else if (name == "alert") {
        if (alerts || m["kind"].toString() == "updates") showAlert(m);
    } else if (name == "metrics") {
        d.metrics.insert(m["host"].toString(), m["result"].toObject());
        emit metricsChanged(m["host"].toString());
    } else if (name == "vault") {
        d.vaultExists = m["exists"].toBool();
        d.vaultOpen = m["open"].toBool();
        emit vaultChanged();
    } else if (name == "sharing") {
        d.teamState = ::teamState(m["state"].toString());
        d.teamMessage = m["message"].toString();
        emit teamChanged();
        // The keys come and go with the vault: the fingerprint and the card with them.
        refreshTeam();
    } else if (name == "deliveries") {
        d.deliveryList = m["deliveries"].toArray();
        d.deliveries = int(d.deliveryList.size());
        emit teamChanged();
    } else if (name == "arrival") {
        emit arrival(m["delivery"].toObject());
    } else if (name == "contacts") {
        d.contacts = m["contacts"].toArray();
        emit teamChanged();
    } else if (name == "peers") {
        d.peers = m["peers"].toArray();
        emit teamChanged();
    } else if (name == "lan") {
        d.lanState = ::lanState(m["state"].toString());
        d.lanMessage = m["message"].toString();
        d.lanOn = m["on"].toBool();
        emit teamChanged();
    } else if (name == "firewall") {
        d.firewall = m["warning"].toString();
        emit teamChanged();
    } else if (name == "update") {
        d.updateOffered = m["offered"].toObject();
        d.updateAvailable = m["available"].toObject();
        emit updateChanged();
    } else if (name == "transfer") {
        int id = m["transfer"].toInt();
        auto it = std::find_if(d.transfers.begin(), d.transfers.end(), [id](const Transfer &t) { return t.id == id; });
        // A new one after a summary that ended well: the summary goes.
        if (it == d.transfers.end()) {
            bool running = std::any_of(d.transfers.begin(), d.transfers.end(), [](const Transfer &t) { return !t.finished; });
            bool failed = std::any_of(d.transfers.begin(), d.transfers.end(), [](const Transfer &t) { return t.outcome == Transfer::Outcome::Failed; });
            if (!running && !failed) d.transfers.clear();
            d.transfers.append(Transfer{});
            it = d.transfers.end() - 1;
            it->id = id;
        }
        it->up = m["direction"].toString() != "down";
        it->what = m["what"].toString();
        if (m.contains("file")) it->file = m["file"].toString();
        it->started = m["started"].toBool(it->started);
        it->done = qint64(m["done"].toDouble());
        it->total = std::max<qint64>(1, qint64(m["total"].toDouble(1)));
        it->finished = m["finished"].toBool();
        if (it->finished) {
            it->started = true;
            it->outcome = transferOutcome(m["outcome"].toString());
            it->message = m["message"].toString();
        }
        emit transfersChanged();
    }
}

void Model::showAlert(const QJsonObject &m) {
    constexpr int NAMED = 5;
    QStringList names;
    QString id;
    for (const QJsonValue &v : m["hosts"].toArray())
        if (const Host *h = host(v.toString())) {
            names << h->name;
            id = h->id;
        }
    const QString kind = m["kind"].toString(), count = QString::number(names.size());
    if (names.isEmpty() && kind != "networkBack") return;
    if (names.size() != 1) id.clear();
    QString list = names.mid(0, NAMED).join(", ");
    if (names.size() > NAMED) list += "…";
    QStringList ids;
    for (const QJsonValue &v : m["hosts"].toArray()) ids << v.toString();
    const QString reach = "reach:" + ids.join(',');
    if (kind == "updates") {
        const QJsonObject security = m["security"].toObject();
        const QJsonArray reboot = m["reboot"].toArray();
        if (!id.isEmpty()) {
            const int n = security[id].toInt();
            if (n == 0) emit alerted(id, T("alert.reboot", list), T("alert.reboot.text"), kind);
            else emit alerted(id, T("alert.updates", list), T(reboot.isEmpty() ? "alert.updates.text" : "alert.updates.reboot", QString::number(n)), kind);
            return;
        }
        // On one line, since GNOME joins them anyway: each server with how many, those with more to install first.
        struct Item {
            QString name;
            int updates;
            bool restart;
        };
        QList<Item> items;
        for (const QJsonValue &v : m["hosts"].toArray())
            if (const Host *h = host(v.toString())) items << Item{h->name, security[h->id].toInt(), reboot.contains(h->id)};
        std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.updates > b.updates; });
        const auto updated = std::count_if(items.begin(), items.end(), [](const Item &i) { return i.updates > 0; });
        QStringList said;
        for (const Item &i : items.mid(0, NAMED)) {
            const QString n = QString::number(i.updates);
            // With nothing to install anywhere, the title says it all.
            if (updated == 0) said << i.name;
            else said << i.name + " (" + (i.updates == 0 ? T("alert.item.restart") : i.restart ? T("alert.item.both", n) : n) + ")";
        }
        QString text = said.join(", ");
        if (said.size() < items.size()) text += " " + T("alert.item.others", QString::number(items.size() - said.size()));
        const char *title = updated == items.size() ? "alert.updates.many" : updated == 0 ? "alert.reboot.many" : "alert.updates.mixed";
        emit alerted({}, T(title, count), text, kind);
    } else if (kind == "down") {
        emit alerted(id, id.isEmpty() ? T("alert.down.many", count) : T("alert.down", list), id.isEmpty() ? list : T("alert.down.text"), reach);
    } else if (kind == "up") {
        emit alerted(id, id.isEmpty() ? T("alert.up.many", count) : T("alert.up", list), id.isEmpty() ? list : QString(), reach);
    } else if (kind == "network") {
        emit alerted({}, T("alert.network"), T("alert.network.text"), "network");
    } else if (kind == "networkBack") {
        emit alerted({}, T("alert.networkBack"), {}, "network");
    } else if (kind == "disk") {
        emit alerted(id, T("alert.disk", list), T("alert.disk.text", m["mount"].toString(), QString::number(int(m["used"].toDouble() * 100))), "disk:" + id);
    }
}

void Model::showHosts(const QJsonObject &m) {
    auto marked = [this] {
        QSet<QString> ids;
        for (const Host &h : d.hosts)
            if (h.production) ids << h.id;
        return ids;
    };
    const QSet<QString> before = marked();
    d.hosts.clear();
    for (const QJsonValue &v : m["hosts"].toArray()) d.hosts.append(Host::from(v.toObject()));
    d.folders.clear();
    for (const QJsonValue &v : m["folders"].toArray()) d.folders.append(v.toString());
    d.created.clear();
    for (const QJsonValue &v : m["created"].toArray()) d.created.append(v.toString());
    // The node in view may have gone: a removed host, a folder emptied and deleted.
    if ((d.position.kind == Position::HostItem && !host(d.position.key)) || (d.position.kind == Position::Folder && !folderExists(d.position.key))
        || (d.position.kind == Position::Received && std::none_of(d.hosts.begin(), d.hosts.end(), [](const Host &h) { return h.received; })))
        d.position = Position{};
    emit hostsChanged();
    emit positionChanged();
    // The open terminals are drawn again with their new colour.
    if (marked() != before && !d.sessions.isEmpty()) emit sessionsChanged();
}

void Model::refreshTeam() {
    request("team.state", {}, [this](const QJsonValue &v) {
        QJsonObject r = v.toObject();
        d.teamState = ::teamState(r["state"].toString());
        d.teamMessage = r["message"].toString();
        d.lanState = ::lanState(r["lanState"].toString());
        d.lanMessage = r["lanMessage"].toString();
        d.lanOn = r["lanOn"].toBool();
        d.lanCarrierGrade = r["lanCarrierGrade"].toBool();
        d.firewall = r["firewall"].toString();
        d.fingerprint = r["fingerprint"].toString();
        d.keyCard = r["keyCard"].toString();
        d.contacts = r["contacts"].toArray();
        d.peers = r["peers"].toArray();
        d.deliveryList = r["deliveries"].toArray();
        d.deliveries = int(d.deliveryList.size());
        emit teamChanged();
    });
}

void Model::keepUpdates(const QString &id, const QJsonObject &updates) {
    // A reading that failed does not erase the last good one: its time says how old it is.
    if (updates.isEmpty() || updates["error"].isString()) return;
    d.updates.insert(id, updates);
    emit updatesChanged(id);
}

void Model::readUpdates(const QString &id) {
    const QJsonObject m = d.metrics.value(id);
    if (m.isEmpty() || m["error"].isString() || !m["resources"].isObject() || d.updatesAsked.contains(id)) return;
    const bool force = d.updatesAgain.remove(id);
    const qint64 when = qint64(d.updates.value(id)["when"].toDouble());
    if (!force && QDateTime::currentMSecsSinceEpoch() - when < UPDATES_EVERY_MS) return;
    d.updatesAsked.insert(id);
    request("host.updates", {{"host", id}, {"force", force}}, [this, id](const QJsonValue &v) {
        d.updatesAsked.remove(id);
        keepUpdates(id, v.toObject());
    }, [this, id](const QString &) { d.updatesAsked.remove(id); });
}

Todo Model::todo(const QString &id) const {
    Todo t;
    const Host *h = host(id);
    if (!h) return t;
    t.offline = h->reach == Host::Reach::Offline;
    for (const QJsonValue &v : d.metrics.value(id)["resources"].toObject()["disks"].toArray()) {
        const double used = v["usedKb"].toDouble(), free = v["freeKb"].toDouble();
        t.disk = t.disk || (used > 0 && used / (used + free) >= Todo::DISK_FULL);
    }
    const QJsonObject u = d.updates.value(id);
    if (u.isEmpty()) return t;
    t.packages = u["packages"].toInt(-1);
    t.security = u["security"].toInt(-1);
    t.reboot = u["reboot"].toBool();
    t.when = qint64(u["when"].toDouble());
    return t;
}

const Host *Model::host(const QString &id) const {
    if (id == Host::LOCAL) return &local;
    for (const Host &h : d.hosts)
        if (h.id == id) return &h;
    return nullptr;
}

bool Model::folderExists(const QString &path) const {
    for (const QString &f : d.folders)
        if (f.compare(path, Qt::CaseInsensitive) == 0) return true;
    return false;
}

int Model::connected(const QString &hostId) const {
    int n = 0;
    for (Session *s : d.sessions)
        if ((hostId.isEmpty() || s->hostId == hostId) && s->state == Session::State::Connected) n++;
    return n;
}

void Model::select(Position::Kind kind, const QString &key, const QString &item) {
    Position p{kind, key, item};
    if (p == d.position) return;
    d.position = p;
    emit positionChanged();
}

QList<Session *> Model::tabs() const {
    QList<Session *> l;
    for (Session *s : d.sessions)
        if (!s->owner()) l.append(s);
    return l;
}

Session *Model::byBackend(const QString &id) const {
    for (Session *s : d.sessions)
        if (s->backend == id) return s;
    return nullptr;
}

// ── Sessions ──

Session *Model::create(const QString &hostId, Session *owner, std::function<void(Session *)> place, int at) {
    const Host *h = host(hostId);
    if (!h) return nullptr;
    int n = 1;
    for (Session *x : d.sessions)
        if (x->hostId == hostId) n++;
    auto *s = new Session;
    s->id = QString::number(++counter);
    s->hostId = hostId;
    s->title = h->name + " #" + QString::number(n);
    s->started = QDateTime::currentMSecsSinceEpoch();
    s->view = new TerminalView;
    s->view->setTypesCommands(typing);
    // A synced paste reaches every part: one in production is enough to ask.
    s->view->mayPaste = [this, s](const QString &text) {
        const Host *own = host(s->hostId);
        const bool guarded = s->tab()->synced ? production(s->tab()) : own && own->production;
        return !guarded || !mayPaste || mayPaste(s, text);
    };
    // What is typed goes to the shell, or to every part of the tab when it is synced.
    connect(s->view, &TerminalView::input, this, [this, s](const QByteArray &bytes) {
        QList<Session *> to = s->tab()->synced ? s->tab()->panes() : QList<Session *>{s};
        for (Session *p : to)
            if (!p->backend.isEmpty()) d.backend->request("session.input", {{"session", p->backend}, {"data", QString::fromUtf8(bytes)}});
    });
    connect(s->view, &TerminalView::command, this, [this, s](const QByteArray &bytes) {
        if (!s->backend.isEmpty()) d.backend->request("session.input", {{"session", s->backend}, {"data", QString::fromUtf8(bytes)}});
    });
    connect(s->view, &TerminalView::reconnectRequested, this, [this, s] { reconnect(s); });
    // The bell and the notifications of a terminal out of sight (another tab, another window in front): its tab is
    // marked, and the window and the system say so. One in sight rings for nothing (bash at every failed Tab).
    auto inSight = [s] {
        QWidget *w = s->view ? s->view->window() : nullptr;
        return s->view && s->view->isVisible() && w && w->isActiveWindow();
    };
    connect(s->view, &TerminalView::bell, this, [this, s, inSight] {
        if (inSight()) return;
        bool was = s->attention;
        s->attention = true;
        if (!was) {
            emit sessionChanged(s);
            emit attention(s, {}, {});
        }
    });
    connect(s->view, &TerminalView::notified, this, [this, s, inSight](const QString &title, const QString &message) {
        if (inSight()) return;
        s->attention = true;
        emit sessionChanged(s);
        // A program that asks in a loop gets one notification every few seconds, not one per turn.
        qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (s->lastNotice && now - s->lastNotice < NOTICE_GAP_MS) return;
        s->lastNotice = now;
        emit attention(s, title, message);
    });
    connect(s->view, &TerminalView::focused, this, [this, s] {
        if (s->tab()) seen(s->tab());
    });
    connect(s->view, &TerminalView::resized, this, [this, s](int cols, int rows) {
        if (!s->backend.isEmpty()) d.backend->request("session.resize", {{"session", s->backend}, {"cols", cols}, {"rows", rows}});
    });
    s->own = owner;
    // A server started anew goes first among the recent ones (the local shell is not a server).
    if (hostId != Host::LOCAL) {
        d.recent.removeAll(hostId);
        d.recent.prepend(hostId);
        d.recent = d.recent.mid(0, RECENT_HOSTS);
        request("prefs.put", {{"node", "ui"}, {"values", QJsonObject{{"recentHosts", d.recent.join(',')}}}});
    }
    if (!owner) {
        d.sessions.insert(at < 0 ? d.sessions.size() : std::min<qsizetype>(at, d.sessions.size()), s);
        d.active.insert(hostId, s);
    } else {
        place(s);
        // Right after the other parts of its tab: if the tab closes, one of them is already in its place in the row.
        int after = -1;
        for (Session *p : owner->panes())
            if (p != s) after = std::max(after, int(d.sessions.indexOf(p)));
        d.sessions.insert(after < 0 ? d.sessions.size() : after + 1, s);
    }
    start(s);
    return s;
}

void Model::start(Session *s) {
    // The real size of the terminal is known once the console has laid it out.
    QTimer::singleShot(0, this, [this, s] {
        if (!d.sessions.contains(s)) return;
        QJsonObject p{{"cols", s->view->columns()}, {"rows", s->view->lines()}};
        if (s->hostId == Host::LOCAL) p["local"] = true;
        else p["host"] = s->hostId;
        d.backend->request("session.open", p, [this, s](const QJsonValue &ok, const QString &error) {
            if (!d.sessions.contains(s)) {
                // Closed before it opened: the backend's session goes too.
                if (error.isEmpty()) d.backend->request("session.close", {{"session", ok.toObject()["session"].toString()}});
                return;
            }
            if (!error.isEmpty()) {
                s->view->write("\r\n\x1b[31m" + error + "\x1b[0m\r\n");
                onState(s, Session::State::Error, error);
                return;
            }
            s->backend = ok.toObject()["session"].toString();
            d.backend->request("session.resize", {{"session", s->backend}, {"cols", s->view->columns()}, {"rows", s->view->lines()}});
        });
    });
}

void Model::onState(Session *s, Session::State state, const QString &message) {
    using State = Session::State;
    State before = s->state;
    if (state == State::Error) s->error = message;
    s->state = state;
    if (state == State::Connected) s->everConnected = true;
    // Ended: the note about a server not answering goes with it, without a "connected again".
    if ((state == State::Closed || state == State::Error) && s->view) s->view->setStalled(false, 0, true);
    // A connection lost after it worked (the network, a VPN, the server restarted): the terminal keeps what it showed
    // and says so at its foot; Enter connects again in the same place.
    if (s->view) {
        bool lost = state == State::Error && s->everConnected && s->hostId != Host::LOCAL && !s->stopped;
        const Host *h = host(s->hostId);
        if (lost) s->view->setEnded(T("terminal.lost.title", h ? h->name : s->title), T("terminal.lost.note"));
        else if (state == State::Connecting || state == State::Connected) s->view->setEnded({});
    }
    emit sessionChanged(s);
    // Only the first report of the end.
    if (state != State::Closed || before == State::Closed) return;
    if (s->stopped || !d.sessions.contains(s) || !s->tab()->panes().contains(s)) return;
    bool isLocal = s->hostId == Host::LOCAL;
    // "exit" in an SSH shell that was running: a local shell takes its place, as when ssh ends in a terminal.
    if (!isLocal && before == State::Connected) replaceWithLocal(s);
    // A part of a split tab goes away when its shell ends; so does a local tab. An SSH tab that never connected stays.
    else if (s->tab()->panes().size() > 1) closePane(s);
    else if (isLocal) closeSession(s);
}

bool Model::consoleShows(Session *tab) const {
    if (d.position.kind != Position::HostItem || d.position.item != "console") return false;
    Session *a = d.active.value(d.position.key);
    return a && tab->panes().contains(a);
}

Session *Model::openLocal() {
    return openSession(Host::LOCAL);
}

Session *Model::openSession(const QString &hostId) {
    Session *s = create(hostId, nullptr, nullptr, -1);
    emit sessionsChanged();
    if (s) select(Position::HostItem, hostId, "console");
    return s;
}

Session *Model::showOrOpen(const QString &hostId) {
    Session *s = d.active.value(hostId);
    if (!s || !d.sessions.contains(s) || !s->alive()) {
        s = nullptr;
        for (Session *x : d.sessions)
            if (!x->owner() && x->hostId == hostId && x->alive()) s = x;
    }
    if (!s) return openSession(hostId);
    showSession(s);
    return s;
}

void Model::openSplit(const QStringList &hostIds) {
    QStringList ids;
    for (const QString &id : hostIds)
        if (host(id)) ids << id;
    Session *first = nullptr;
    for (int at = 0; at < ids.size(); at += PER_TAB) {
        QStringList part = ids.mid(at, PER_TAB);
        Session *a = openSession(part[0]);
        if (!a) continue;
        if (!first) first = a;
        grid(a, part.mid(1), true);
    }
    if (first) showSession(first);
}

void Model::grid(Session *target, const QStringList &hostIds, bool rows) {
    if (hostIds.isEmpty()) return;
    Session *tab = target->tab();
    if (!tab->pane) tab->pane = std::make_unique<Pane>(tab);
    // Made one after the other, so their numbers follow the order of the grid; each one lays the grid out again.
    auto cells = std::make_shared<QList<Session *>>(QList<Session *>{target});
    for (const QString &id : hostIds)
        create(id, tab, [tab, cells, rows](Session *x) {
            *cells << x;
            tab->pane->arrange(*cells, rows);
        }, -1);
    emit sessionsChanged();
}

void Model::splitGrid(Session *target, bool sideBySide, const QString &hostId, int count) {
    count = std::clamp(count, 1, MAX_SPLIT);
    if (count == 1) {
        split(target, sideBySide, hostId);
        return;
    }
    grid(target, QStringList(count, hostId.isEmpty() ? target->hostId : hostId), sideBySide);
}

void Model::seen(Session *tab) {
    bool any = false;
    for (Session *p : tab->panes()) {
        any = any || p->attention;
        p->attention = false;
    }
    if (any) emit sessionChanged(tab);
}

void Model::showSession(Session *part) {
    Session *s = part->tab();
    seen(s);
    d.active.insert(s->hostId, s);
    // The same position again still has to redraw: the tab in view changed.
    Position p{Position::HostItem, s->hostId, "console"};
    d.position = p;
    emit positionChanged();
}

Session *Model::split(Session *target, bool sideBySide, const QString &hostId) {
    Session *tab = target->tab();
    if (!tab->pane) tab->pane = std::make_unique<Pane>(tab);
    Session *s = create(hostId.isEmpty() ? target->hostId : hostId, tab, [tab, target, sideBySide](Session *x) {
        tab->pane->split(target, x, sideBySide);
    }, -1);
    emit sessionsChanged();
    return s;
}

void Model::replaceWithLocal(Session *ended) {
    Session *tab = ended->tab();
    bool inView = consoleShows(tab);
    Session *fresh;
    if (tab->panes().size() > 1) {
        fresh = split(ended, true, Host::LOCAL);
        closePane(ended);
    } else {
        fresh = create(Host::LOCAL, nullptr, nullptr, int(d.sessions.indexOf(ended)) + 1);
        closeSession(ended);
    }
    if (inView && fresh) showSession(fresh);
    emit sessionsChanged();
}

void Model::setTunnel(Session *s, const QString &key, bool on, std::function<void(const QString &)> failed) {
    if (!d.sessions.contains(s) || s->backend.isEmpty()) return;
    QPointer<Model> self(this);
    d.backend->request(on ? "tunnel.start" : "tunnel.stop", {{"session", s->backend}, {"tunnel", key}},
                       [self, s, failed](const QJsonValue &v, const QString &error) {
                           if (!self || !self->d.sessions.contains(s)) return;
                           // On an error the list comes as an event: here only the words, for whoever asked.
                           if (!error.isEmpty()) {
                               if (failed) failed(error);
                               return;
                           }
                           s->tunnels = v.toArray();
                           emit self->tunnelsChanged(s);
                       });
}

void Model::refreshTunnels(const QString &hostId) {
    QPointer<Model> self(this);
    for (Session *s : d.sessions) {
        if (s->hostId != hostId || s->backend.isEmpty() || !s->alive()) continue;
        d.backend->request("tunnel.list", {{"session", s->backend}}, [self, s](const QJsonValue &v, const QString &error) {
            if (!self || !self->d.sessions.contains(s) || !error.isEmpty()) return;
            s->tunnels = v.toArray();
            emit self->tunnelsChanged(s);
        });
    }
}

void Model::reconnect(Session *s) {
    if (!d.sessions.contains(s) || s->alive() || s->hostId == Host::LOCAL || !s->view) return;
    const Host *h = host(s->hostId);
    if (!h) return;
    // What the program that was running had turned on (the alternate screen, the mouse, hidden cursor) goes with it.
    s->view->resetModes();
    s->view->write("\r\n\x1b[90m" + T("terminal.reconnecting", h->name) + "\x1b[0m\r\n");
    s->view->setEnded({});
    s->backend.clear();
    s->tunnels = {};
    emit tunnelsChanged(s);
    s->error.clear();
    s->stopped = false;
    s->state = Session::State::Connecting;
    s->started = QDateTime::currentMSecsSinceEpoch();
    emit sessionChanged(s);
    start(s);
}

Session *Model::retry(Session *failed) {
    return d.sessions.contains(failed) ? replace(failed, failed->hostId) : nullptr;
}

Session *Model::replace(Session *part, const QString &hostId) {
    if (!part || !d.sessions.contains(part)) return nullptr;
    Session *tab = part->tab();
    bool inView = consoleShows(tab);
    Session *fresh;
    if (tab->panes().size() > 1) {
        fresh = create(hostId, tab, [tab, part](Session *x) { tab->pane->replace(part, x); }, -1);
        closePane(part);
    } else {
        fresh = create(hostId, nullptr, nullptr, int(d.sessions.indexOf(part)) + 1);
        closeSession(part);
    }
    if (inView && fresh) showSession(fresh);
    emit sessionsChanged();
    return fresh;
}

void Model::closePane(Session *s) {
    Session *tab = s->tab();
    if (tab->panes().size() < 2) {
        closeSession(tab);
        return;
    }
    bool inView = consoleShows(tab);
    tab->pane->remove(s);
    Session *remaining = tab;
    if (s != tab) {
        if (!tab->pane->divided()) tab->pane.reset();
        d.sessions.removeOne(s);
    } else {
        // The first of the other parts becomes the tab, in its place in the row.
        Session *heir = tab->pane->sessions().first();
        heir->own = nullptr;
        heir->synced = tab->synced;
        remaining = heir;
        if (tab->pane->divided()) heir->pane = std::move(tab->pane);
        tab->pane.reset();
        for (Session *p : heir->panes())
            if (p != heir) p->own = heir;
        if (d.active.value(tab->hostId) == tab) {
            Session *other = heir->hostId == tab->hostId ? heir : nullptr;
            if (!other)
                for (Session *x : d.sessions)
                    if (!x->owner() && x != tab && x->hostId == tab->hostId) other = x;
            if (other) d.active.insert(tab->hostId, other);
            else d.active.remove(tab->hostId);
        }
        if (!d.active.contains(heir->hostId)) d.active.insert(heir->hostId, heir);
        // The heir is right after the tab in the row (see create): it takes its place.
        d.sessions.removeOne(tab);
    }
    // Back to one part, nothing left to sync.
    if (remaining->panes().size() < 2) remaining->synced = false;
    stop(s);
    emit sessionsChanged();
    // The tab stays in view whichever part left: its first part may be on another host now (another key), and the
    // host's other tab, or the first local one, must not come up instead.
    if (inView) showSession(remaining);
    drop(s);
}

void Model::closeSession(Session *part) {
    Session *s = part->tab();
    QList<Session *> parts = s->panes();
    bool inView = consoleShows(s);
    QList<Session *> row = tabs();
    qsizetype i = row.indexOf(s);
    Session *nearby = i > 0 ? row[i - 1] : i + 1 < row.size() ? row[i + 1] : nullptr;
    s->pane.reset();
    for (Session *p : parts) {
        p->own = nullptr;
        stop(p);
        d.sessions.removeOne(p);
    }
    for (Session *p : parts) {
        if (d.active.value(p->hostId) != p) continue;
        Session *other = nullptr;
        for (Session *x : d.sessions)
            if (!x->owner() && x->hostId == p->hostId) other = x;
        if (other) d.active.insert(p->hostId, other);
        else d.active.remove(p->hostId);
    }
    emit sessionsChanged();
    if (inView && nearby) showSession(nearby);
    else if (inView) emit positionChanged();
    for (Session *p : parts) drop(p);
}

void Model::disconnectHost(const QString &hostId) {
    for (Session *s : d.sessions)
        if (s->hostId == hostId) stop(s);
}

bool Model::production(Session *tab) const {
    const QList<Session *> parts = tab->panes();
    return std::any_of(parts.begin(), parts.end(), [this](Session *p) {
        const Host *h = host(p->hostId);
        return h && h->production;
    });
}

void Model::setSynced(Session *tab, bool on) {
    tab->synced = on;
    emit sessionsChanged();
}

void Model::setShowFiles(Session *s, bool on) {
    s->showFiles = on;
    emit sessionsChanged();
}

void Model::stop(Session *s) {
    if (s->alive()) s->stopped = true;
    if (!s->backend.isEmpty()) d.backend->request("session.close", {{"session", s->backend}});
    else if (s->alive()) {
        // Not opened yet: it will never report its end, so it ends here.
        s->state = Session::State::Closed;
        emit sessionChanged(s);
    }
}

/** A session that left the list: its terminal and itself go once the views have let go of them. */
void Model::drop(Session *s) {
    leaving << s;
    QTimer::singleShot(0, this, [this, s] {
        if (leaving.removeOne(s)) dispose(s);
    });
}

void Model::dispose(Session *s) {
    delete s->view.data();
    delete s->files.data();
    delete s;
}

void Model::setVault(bool exists, bool open) {
    d.vaultExists = exists;
    d.vaultOpen = open;
    emit vaultChanged();
}

void Model::setHello(const QJsonObject &hello) {
    d.info = hello;
    d.version = hello["version"].toString(d.version);
    setVault(hello["vaultExists"].toBool(), hello["vaultOpen"].toBool());
}

void Model::setUpdateAvailable(const QJsonObject &release) {
    d.updateAvailable = release;
    emit updateChanged();
}

void Model::clearTransfers() {
    d.transfers.clear();
    emit transfersChanged();
}

QStringList Model::recentHosts() const {
    QStringList out;
    for (const QString &id : d.recent)
        if (host(id)) out << id;
    return out.mid(0, RECENT_HOSTS);
}

void Model::setRecentHosts(const QStringList &ids) {
    d.recent = ids.mid(0, RECENT_HOSTS);
}

void Model::setLaunchGroups(const QList<LaunchGroup> &groups, bool save) {
    d.launches = groups;
    if (!save) return;
    QJsonArray all;
    for (const LaunchGroup &g : groups) all.append(QJsonObject{{"name", g.name}, {"hosts", QJsonArray::fromStringList(g.hosts)}});
    request("prefs.put", {{"node", "ui"}, {"values", QJsonObject{{"launchGroups", QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact))}}}});
}

void Model::setSavedCommands(const QList<SavedCommand> &commands, bool save) {
    d.commands = commands;
    if (!save) return;
    QJsonArray all;
    for (const SavedCommand &c : commands) all.append(QJsonObject{{"name", c.name}, {"text", c.text}});
    request("prefs.put", {{"node", "ui"}, {"values", QJsonObject{{"savedCommands", QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact))}}}});
}

void Model::setTypesCommands(bool on) {
    typing = on;
    for (Session *s : d.sessions)
        if (s->view) s->view->setTypesCommands(on);
    emit typesCommandsChanged(on);
}

void Model::setMenuBar(bool on) {
    if (on == menuBar) return;
    menuBar = on;
    emit menuBarChanged(on);
}

Model::~Model() {
    for (Session *s : d.sessions + leaving) dispose(s);
}
