#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QWidget>
#include <QStringList>
#include <functional>
#include <memory>

class Backend;
class TerminalView;

/** A saved host, as the backend sends it (see backend/PROTOCOL.md): the fields used here, and the whole object. */
struct Host {
    enum class Auth { Key, Password, Agent };
    /** Whether the last probe reached its SSH port. */
    enum class Reach { Online, Offline, Unknown };
    /** As hosts.json writes it. */
    static QString authName(Auth a);

    QJsonObject json;
    QString id, name, group, address, user, key, note, os, fromContact, jump;
    Auth auth = Auth::Key;
    Reach reach = Reach::Unknown;
    int port = 22;
    bool received = false;
    /** Marked by the user: its terminals say so in red, and pasting lines or typing in many asks first. */
    bool production = false;

    static Host from(const QJsonObject &o);
    QString destination() const { return user + "@" + address + ":" + QString::number(port); }
    bool local() const { return id == LOCAL; }
    static inline const QString LOCAL = QStringLiteral("local");
};

class Session;

/**
 * How a tab is divided: a single session, or two parts side by side (or one above the other), each divided again
 * the same way.
 */
class Pane {
public:
    explicit Pane(Session *s) : leaf(s) {}
    bool divided() const { return leaf == nullptr; }
    Session *session() const { return leaf; }
    bool sideBySide() const { return across; }
    Pane *first() const { return a.get(); }
    Pane *second() const { return b.get(); }
    double divider = 0.5;

    QList<Session *> sessions() const;
    bool split(Session *target, Session *added, bool sideBySide);
    /**
     * The part made of `cells` but the last (only its first, at the start) laid out again as a grid of all of them,
     * two to a line: lines one under the other when `rows`, otherwise columns side by side.
     */
    bool arrange(const QList<Session *> &cells, bool rows);
    bool replace(Session *old, Session *fresh);
    bool remove(Session *s);

private:
    void collect(QList<Session *> &all) const;
    Pane *holding(const QList<Session *> &cells);
    void fill(const QList<Session *> &cells, bool rows);
    Session *leaf;
    bool across = false;
    std::unique_ptr<Pane> a, b;
};

/** An open shell: its connection in the backend, its terminal, and where it sits among the tabs. */
class Session {
public:
    enum class State { Connecting, Connected, Closed, Error };
    /** From the protocol's "state" events. */
    static State parse(const QString &state);

    QString id;       // ours, stable
    QString backend;  // the backend's ("s3"), once it answered
    QString hostId;
    QString title;
    State state = State::Connecting;
    QString error;
    bool synced = false;
    qint64 started = 0;
    /** It was connected once: a later error is a lost connection, shown in the terminal, not over it. */
    bool everConnected = false;
    /** It rang the bell (or asked for a notification) out of sight: its tab is marked until it is looked at. */
    bool attention = false;
    /** When it last asked for a notification (ms since the epoch): one every NOTICE_GAP at most. */
    qint64 lastNotice = 0;
    /** The forwards of its host and how each one is doing on this session (see backend/PROTOCOL.md, Tunnels). */
    QJsonArray tunnels;
    /** Null once gone: a view may delete it with the container it had put it in. */
    QPointer<TerminalView> view;
    /** Closed by the app (tab closed, disconnect): its end is not an "exit" typed in the shell. */
    bool stopped = false;
    /** The files of this computer and of the server, in a drawer lowered over the top of the terminal (FilesView). */
    bool showFiles = false;
    QPointer<QWidget> files;
    /** How much of the terminal's height the drawer covers, as dragged by its bottom edge. */
    double filesShare = 0.6;

    Session *owner() const { return own; }
    Session *tab() { return own ? own : this; }
    Pane *layout() const { return pane.get(); }
    QList<Session *> panes() { return pane ? pane->sessions() : QList<Session *>{this}; }
    bool alive() const { return state == State::Connecting || state == State::Connected; }

private:
    friend class Model;
    Session *own = nullptr;
    std::unique_ptr<Pane> pane;
};

/** What is in view: a node of the tree and, for a host, its summary or its console. */
struct Position {
    enum Kind { Datacenter, Folder, HostItem, Received, Team };
    Kind kind = Datacenter;
    QString key;   // folder path or host id
    QString item;  // "" (the node's page) or "console"
    bool operator==(const Position &o) const { return kind == o.kind && key == o.key && item == o.item; }
};

/** What a server needs today, from its last readings. */
struct Todo {
    /** A disk this full is to be looked at. */
    static constexpr double DISK_FULL = 0.8;
    bool offline = false, disk = false, reboot = false;
    /** Pending updates and those of security among them; -1 when not known. */
    int packages = -1, security = -1;
    /** When the updates were read (ms since the epoch); 0 if they were not. */
    qint64 when = 0;
};

/** Servers opened together, split in a tab (see Model::openSplit): a name and the servers in their order. */
struct LaunchGroup {
    QString name;
    QStringList hosts;
};

/** A command kept to be written at a prompt again (see dialogs/Commands.h): one line. */
struct SavedCommand {
    QString name, text;
};

/** A transfer in progress or just ended, from the backend's "transfer" events. */
struct Transfer {
    /** Running until the last event, which says how it ended. */
    enum class Outcome { Running, Done, Cancelled, Failed };
    int id = 0;
    bool up = true;
    Outcome outcome = Outcome::Running;
    QString what, file, message;
    bool started = false, finished = false;
    qint64 done = 0, total = 1;
};

/**
 * The state of the interface and the actions that change it, through the backend: hosts, sessions with their tabs
 * and splits, the log, transfers, the team. Views read it and listen to its signals.
 */
class Model : public QObject {
    Q_OBJECT
public:
    explicit Model(Backend *backend, QObject *parent = nullptr);
    /** The sessions still open, and those on their way out, go with it. */
    ~Model() override;
    Backend *backend() const { return d.backend; }

    // ── Hosts ──
    const QList<Host> &hosts() const { return d.hosts; }
    /** All folders, sorted. */
    const QStringList &folders() const { return d.folders; }
    const QStringList &created() const { return d.created; }
    /** host id -> MetricsResult */
    const QHash<QString, QJsonObject> &metrics() const { return d.metrics; }
    /** host id -> Updates (see backend/PROTOCOL.md): the last good ones read. */
    const QHash<QString, QJsonObject> &updates() const { return d.updates; }
    void keepUpdates(const QString &id, const QJsonObject &updates);
    /**
     * Reads the host's pending updates if they are not known or older than UPDATES_EVERY_MS. Only on a connection that
     * a good reading has just shown to work: one that cannot sign in is not tried once more (fail2ban counts).
     */
    void readUpdates(const QString &id);
    /** Asked by hand: its next good reading is followed by the updates, however recent the known ones. */
    void updatesAgain(const QString &id) { d.updatesAgain.insert(id); }
    static constexpr qint64 UPDATES_EVERY_MS = 60 * 60'000;
    Todo todo(const QString &id) const;
    const Host *host(const QString &id) const;
    /** The local shell's host: this computer. */
    const Host &localHost() const { return local; }
    bool folderExists(const QString &path) const;
    int connected(const QString &hostId) const;  // sessions CONNECTED; empty id: all

    // ── Vault, team, updates ──
    enum class TeamState { VaultLocked, Ready };
    enum class LanState { Off, VaultLocked, Active, Error };
    bool vaultExists() const { return d.vaultExists; }
    bool vaultOpen() const { return d.vaultOpen; }
    /** What the backend answered about the vault: vaultChanged follows. */
    void setVault(bool exists, bool open);
    TeamState teamState() const { return d.teamState; }
    const QString &teamMessage() const { return d.teamMessage; }
    int deliveries() const { return d.deliveries; }
    /** See backend/PROTOCOL.md, "Team and local network". */
    const QJsonArray &deliveryList() const { return d.deliveryList; }
    const QJsonArray &contacts() const { return d.contacts; }
    const QJsonArray &peers() const { return d.peers; }
    LanState lanState() const { return d.lanState; }
    const QString &lanMessage() const { return d.lanMessage; }
    bool lanOn() const { return d.lanOn; }
    bool lanCarrierGrade() const { return d.lanCarrierGrade; }
    const QString &firewall() const { return d.firewall; }
    const QString &fingerprint() const { return d.fingerprint; }
    const QString &keyCard() const { return d.keyCard; }
    /** Asks the backend for the whole team state (the page opens with it). */
    void refreshTeam();
    const QJsonObject &updateOffered() const { return d.updateOffered; }
    const QJsonObject &updateAvailable() const { return d.updateAvailable; }
    /** A check asked by hand found this (or nothing): updateChanged follows. */
    void setUpdateAvailable(const QJsonObject &release);
    const QString &version() const { return d.version; }
    /** What "hello" said: user, data folder... */
    const QJsonObject &info() const { return d.info; }
    /** "hello" answered: the version, the vault. */
    void setHello(const QJsonObject &hello);

    // ── Log, transfers ──
    /** Running ones, then those ended since the last summary was closed. */
    const QList<Transfer> &transfers() const { return d.transfers; }
    /** The summary closed: transfersChanged follows. */
    void clearTransfers();

    // ── Navigation ──
    const Position &position() const { return d.position; }
    void select(Position::Kind kind, const QString &key = {}, const QString &item = {});

    // ── Sessions ──
    /** Tabs and their parts, in the row's order. */
    const QList<Session *> &sessions() const { return d.sessions; }
    /** host id -> the session shown in its console. */
    const QHash<QString, Session *> &active() const { return d.active; }
    Session *openLocal();
    Session *openSession(const QString &hostId);
    Session *showOrOpen(const QString &hostId);
    /**
     * These servers in new tabs, PER_TAB to a tab, split as a grid from left to right, two to a row: three with two
     * above and the third across the bottom; four two by two. The first tab comes into view.
     */
    void openSplit(const QStringList &hostIds);
    static constexpr int PER_TAB = 4;
    void showSession(Session *part);
    /** The mark of the bell off the parts of a tab: it is in sight. */
    void seen(Session *tab);
    Session *split(Session *target, bool sideBySide, const QString &hostId = {});
    /**
     * `count` new parts of this host where `target` is, all of them as a grid two to a line: rows from left to right
     * when `sideBySide`, otherwise columns from top to bottom. One is a plain split.
     */
    void splitGrid(Session *target, bool sideBySide, const QString &hostId, int count);
    static constexpr int MAX_SPLIT = 4;
    /** The least time between two notifications of one terminal. */
    static constexpr qint64 NOTICE_GAP_MS = 5000;
    void closePane(Session *s);
    void closeSession(Session *part);
    Session *retry(Session *failed);
    /**
     * A new session to `hostId` (Host::LOCAL: the local shell) where `part` is: the same place in the split, or the
     * same tab; `part` is closed. Its view comes to the front if `part` was.
     */
    Session *replace(Session *part, const QString &hostId);
    /**
     * A server session whose connection was lost: connected again in the same terminal, which keeps what it showed,
     * and in the same place of its tab.
     */
    void reconnect(Session *s);
    /** Starts (`on`) or stops a forward of the session's host by its key; `failed` gets why it could not. */
    void setTunnel(Session *s, const QString &key, bool on, std::function<void(const QString &)> failed = nullptr);
    /** The forwards of the open sessions of a host asked again: after they were edited. */
    void refreshTunnels(const QString &hostId);
    void disconnectHost(const QString &hostId);
    void setSynced(Session *tab, bool on);
    /** The file view in place of the terminal of `s`, or the terminal again. */
    void setShowFiles(Session *s, bool on);
    QList<Session *> tabs() const;

    /** The "terminalCommands" setting, applied to every terminal (see TerminalView::setTypesCommands). */
    bool typesCommands() const { return typing; }
    void setTypesCommands(bool on);
    /** The "menuBar" setting: the commands in a menu bar at the top (File, Edit...) instead of the activity bar. */
    bool menuBarOn() const { return menuBar; }
    void setMenuBar(bool on);
    /** The servers last started, the latest first (at most RECENT_HOSTS), still in the list; kept in the "ui" prefs. */
    QStringList recentHosts() const;
    void setRecentHosts(const QStringList &ids);
    static constexpr int RECENT_HOSTS = 5;
    /** The launch groups, kept in the "ui" prefs; set without saving when read from them. */
    const QList<LaunchGroup> &launchGroups() const { return d.launches; }
    void setLaunchGroups(const QList<LaunchGroup> &groups, bool save = true);

    /** The saved commands, kept in the "ui" prefs as the launch groups are. */
    const QList<SavedCommand> &savedCommands() const { return d.commands; }
    void setSavedCommands(const QList<SavedCommand> &commands, bool save = true);
    /** Whether some part of this tab is a terminal of a server in production. */
    bool production(Session *tab) const;
    /** Asked before a paste of more lines into a terminal in production (see Actions). */
    std::function<bool(Session *, const QString &)> mayPaste;
    /**
     * The "alerts" setting: whether a server that stops answering or a disk nearly full is notified. That of the
     * updates ("updateAlerts") is followed by the backend, which without it does not read them.
     */
    bool alertsOn() const { return alerts; }
    void setAlerts(bool on) { alerts = on; }

    /** A request to the backend; errors without a reply go to a warning. */
    void request(const QString &op, const QJsonObject &params = {}, std::function<void(const QJsonValue &)> ok = nullptr,
                 std::function<void(const QString &)> failed = nullptr);
    /**
     * The same for a widget that may be gone when the answer comes (a page left before a server answered): the
     * answer is then dropped instead of reaching a deleted object.
     */
    void request(const QObject *owner, const QString &op, const QJsonObject &params, std::function<void(const QJsonValue &)> ok,
                 std::function<void(const QString &)> failed = nullptr);

signals:
    void hostsChanged();
    void metricsChanged(const QString &hostId);
    void updatesChanged(const QString &hostId);
    void vaultChanged();
    void teamChanged();
    /** A host sent by a contact has just arrived: the interface offers it at once. */
    void arrival(const QJsonObject &delivery);
    void updateChanged();
    void transfersChanged();
    void positionChanged();
    void sessionsChanged();
    void sessionChanged(Session *s);
    /** A session's forwards changed: started, stopped, a connection through them opened or closed. */
    void tunnelsChanged(Session *s);
    /**
     * A terminal out of sight wants to be looked at: the bell (`title` and `message` empty), or a notification a
     * program asked for. The window flashes in the task bar; a notification is shown by the system.
     */
    void attention(Session *s, const QString &title, const QString &message);
    /**
     * The monitoring has something to notify; `hostId` is the server it is about, empty when they are many. One with
     * the same `key` takes the place of the one before: a server back, of the server down.
     */
    void alerted(const QString &hostId, const QString &title, const QString &message, const QString &key);
    void typesCommandsChanged(bool on);
    void menuBarChanged(bool on);
    /** An error the user should see, from a request nobody else answers. */
    void warning(const QString &title, const QString &text);

private:
    void onEvent(const QString &name, const QJsonObject &m);
    void showHosts(const QJsonObject &m);
    void showAlert(const QJsonObject &m);
    Session *create(const QString &hostId, Session *owner, std::function<void(Session *)> place, int at);
    void start(Session *s);
    /** New parts of these hosts after `target`, all of them as a grid (see Pane::arrange). */
    void grid(Session *target, const QStringList &hostIds, bool rows);
    void onState(Session *s, Session::State state, const QString &message);
    void replaceWithLocal(Session *ended);
    void stop(Session *s);
    void drop(Session *s);
    void dispose(Session *s);
    bool consoleShows(Session *tab) const;
    Session *byBackend(const QString &id) const;

    /** The state the views read; changed only here, each change followed by its signal. */
    struct State {
        Backend *backend = nullptr;
        QList<Host> hosts;
        QStringList folders, created;
        QHash<QString, QJsonObject> metrics, updates;
        QSet<QString> updatesAsked, updatesAgain;
        bool vaultExists = false, vaultOpen = false;
        TeamState teamState = TeamState::VaultLocked;
        QString teamMessage;
        int deliveries = 0;
        QJsonArray deliveryList, contacts, peers;
        LanState lanState = LanState::Off;
        QString lanMessage, firewall, fingerprint, keyCard;
        bool lanOn = false, lanCarrierGrade = false;
        QJsonObject updateOffered, updateAvailable;
        QString version = "v0.1";
        QJsonObject info;
        QList<Transfer> transfers;
        Position position;
        QList<Session *> sessions;
        QHash<QString, Session *> active;
        QStringList recent;
        QList<LaunchGroup> launches;
        QList<SavedCommand> commands;
    } d;
    Host local;
    int counter = 0;
    bool typing = false;
    bool menuBar = false;
    bool alerts = true;
    /** Out of the list, deleted on the next turn (see drop); here until then, so that none is left if the model goes first. */
    QList<Session *> leaving;
};
