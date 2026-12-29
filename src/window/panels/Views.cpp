#include "window/panels/Views.h"

#include "app/core/Backend.h"
#include "app/core/Model.h"
#include "app/tools/Texts.h"
#include "terminal/FilesView.h"
#include "terminal/TabStrip.h"
#include "terminal/TerminalView.h"
#include "widgets/parts/Chrome.h"
#include "widgets/look/Icons.h"
#include "widgets/look/Theme.h"
#include "widgets/parts/Ui.h"
#include "window/main/Actions.h"

#include <QApplication>
#include <QDateTime>
#include <QRegularExpression>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStyle>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace {
bool inside(const QString &p, const QString &folder) {
    return folder.isEmpty() || p == folder || p.startsWith(folder + "/");
}

QString folderLabel(const QString &f) {
    return f.isEmpty() ? T("tree.datacenter") : f;
}

/** Columns of the host list, by the number of their cells. */
constexpr int ACTIONS = 8, UPDATES = 9;

QTableWidget *grid(const QStringList &headers) {
    auto *t = new QTableWidget(0, int(headers.size()));
    t->setHorizontalHeaderLabels(headers);
    t->verticalHeader()->hide();
    t->verticalHeader()->setDefaultSectionSize(26);
    t->setShowGrid(false);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setFocusPolicy(Qt::NoFocus);
    t->setMouseTracking(true);
    t->horizontalHeader()->setHighlightSections(false);
    t->setWordWrap(false);
    return t;
}

QTableWidgetItem *cell(const QString &text, const QString &key = {}) {
    auto *i = new QTableWidgetItem(text);
    i->setTextAlignment(Qt::AlignCenter);
    if (!key.isEmpty()) i->setData(Qt::UserRole, key);
    return i;
}

/** A widget centred in its table cell. */
QWidget *centred(QWidget *w) {
    auto *box = new QWidget;
    auto *l = new QHBoxLayout(box);
    l->setContentsMargins(4, 0, 4, 0);
    l->setSpacing(2);
    l->setAlignment(Qt::AlignCenter);
    l->addWidget(w);
    return box;
}

QWidget *placeholder(const QList<QWidget *> &items) {
    auto *w = new QWidget;
    auto *col = new QVBoxLayout(w);
    col->setAlignment(Qt::AlignCenter);
    col->setSpacing(10);
    for (QWidget *x : items) col->addWidget(x, 0, Qt::AlignHCenter);
    return w;
}

QLabel *bigIcon(const QString &icon, const QColor &c, int side = 40) {
    auto *l = new QLabel;
    Icons::show(l, icon, side, c);
    return l;
}

QLabel *strong(const QString &text) {
    auto *l = new QLabel(text);
    Theme::style(l, "font-size: 13px; font-weight: bold; color: @text;");
    return l;
}

/** Replaces what a box holds. */
void setChildren(QWidget *box, const QList<QWidget *> &items) {
    QLayout *l = box->layout();
    while (QLayoutItem *i = l->takeAt(0)) {
        if (i->widget()) i->widget()->deleteLater();
        delete i;
    }
    for (QWidget *w : items) l->addWidget(w);
    if (auto *h = qobject_cast<QHBoxLayout *>(l)) h->addStretch(1);
}
}  // namespace

// ── Host list ──

HostListView::HostListView(Model *model, Actions *actions, Scope scope, const QString &folder, QWidget *parent)
    : QWidget(parent), model(model), actions(actions), scope(scope), folder(folder) {
    auto *col = new QVBoxLayout(this);
    col->setContentsMargins(8, 8, 8, 8);
    col->setSpacing(8);

    QString where = scope == InFolder ? folder : QString();
    QPushButton *add = Ui::primary(T("common.add"), "plus", [=] { actions->newHost(where); });
    IconButton *ssh = Ui::action("download", T("sshImport.menu"), [=] { actions->sshImport(where); });
    QPushButton *edit = Ui::button(T("common.edit"), "edit", [this] { this->actions->editHost(selected()); });
    QPushButton *console = Ui::button(T("hosts.console"), "terminal", [this] { this->model->showOrOpen(selected()); });
    QPushButton *remove = Ui::button(T("common.remove"), "trash", [this] { this->actions->removeHost(selected()); });
    QPushButton *disks = Ui::button(T("hosts.checkDisks"), "refresh", [this] { this->actions->checkDisks(shown()); });
    needSelection = {edit, console, remove};
    search = new QLineEdit;
    search->setPlaceholderText(T("hosts.search"));
    search->addAction(Icons::icon("search", 13, Theme::faint), QLineEdit::LeadingPosition);
    search->setFixedWidth(230);
    col->addWidget(Ui::bar({add, ssh, edit, console, remove, disks}, {search}));

    auto *todo = new QWidget;
    auto *tr = new QHBoxLayout(todo);
    tr->setContentsMargins(2, 0, 2, 0);
    tr->setSpacing(6);
    const char *icons[NEEDS] = {"shield", "refresh", "disk", "power"};
    for (int n = 0; n < NEEDS; n++) {
        QPushButton *b = needButtons[n] = Ui::button(QString(), icons[n]);
        b->setCheckable(true);
        Theme::style(b, "QPushButton:checked { background: rgba(63, 191, 138, 0.22); border-color: #3fbf8a; }");
        connect(b, &QPushButton::clicked, this, [this, n](bool on) {
            need = on ? n : -1;
            fill();
        });
        tr->addWidget(b);
    }
    openAll = Ui::button(T("hosts.todo.open"), "grid", [this] { this->model->openSplit(shown()); });
    tr->addWidget(openAll);
    todoNote = Ui::faint(QString());
    tr->addWidget(todoNote);
    tr->addStretch(1);
    col->addWidget(todo);

    table = grid({T("common.status"), T("host.name"), T("host.address"), T("host.user"), T("host.folder"), T("host.system"),
                  T("hosts.col.disk"), T("hosts.col.sessions"), T("hosts.col.actions"), T("summary.updates")});
    // Beside the disk; the cells keep the numbers they had.
    table->horizontalHeader()->moveSection(UPDATES, 6);
    // Name, folder and system share what is left; the others keep their width.
    QList<int> widths{124, 140, 160, 76, 140, 140, 200, 70, 64, 190};
    for (int i = 0; i < widths.size(); i++) {
        table->setColumnWidth(i, widths[i]);
        table->horizontalHeader()->setSectionResizeMode(i, i == 1 || i == 4 || i == 5 ? QHeaderView::Stretch : QHeaderView::Fixed);
    }
    table->horizontalHeader()->setMinimumSectionSize(60);
    table->horizontalHeader()->setSectionsClickable(true);
    connect(table->horizontalHeader(), &QHeaderView::sectionClicked, this, &HostListView::sortBy);
    table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table, &QTableWidget::customContextMenuRequested, this, [this](const QPoint &p) {
        QTableWidgetItem *i = table->itemAt(p);
        if (!i) return;
        QMenu *m = this->actions->hostMenu(table->item(i->row(), 1)->data(Qt::UserRole).toString());
        m->exec(table->viewport()->mapToGlobal(p));
        m->deleteLater();
    });
    connect(table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        this->model->select(Position::HostItem, table->item(row, 1)->data(Qt::UserRole).toString());
    });
    connect(table, &QTableWidget::itemSelectionChanged, this, [this] {
        for (QPushButton *b : needSelection) b->setEnabled(!selected().isEmpty());
    });
    col->addWidget(table, 1);

    connect(search, &QLineEdit::textChanged, this, &HostListView::fill);
    connect(model, &Model::hostsChanged, this, &HostListView::fill);
    connect(model, &Model::sessionChanged, this, &HostListView::fill);
    soon = new QTimer(this);
    soon->setSingleShot(true);
    soon->setInterval(150);
    connect(soon, &QTimer::timeout, this, &HostListView::fill);
    connect(model, &Model::metricsChanged, this, [this](const QString &id) {
        if (found().contains(id)) this->model->readUpdates(id);
        soon->start();
    });
    connect(model, &Model::updatesChanged, this, [this] { soon->start(); });
    fill();
    // Readings older than 5 minutes are read again on opening.
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const QString &id : shown()) {
        QJsonObject m = model->metrics().value(id);
        if (m.isEmpty() || now - qint64(m["when"].toDouble()) > 5 * 60000) model->request("metrics.refresh", {{"host", id}});
        else model->readUpdates(id);
    }
}

bool HostListView::needs(const Todo &t, int need) {
    return need == Security ? t.security > 0 : need == Reboot ? t.reboot : need == DiskFull ? t.disk : t.offline;
}

QStringList HostListView::found() const {
    QStringList ids;
    QString t = search->text().trimmed().toLower();
    for (const Host &h : model->hosts()) {
        bool in = scope == Received ? h.received : !h.received && (scope == All || inside(h.group, folder));
        if (in && (t.isEmpty() || h.name.toLower().contains(t) || h.address.contains(t) || h.user.toLower().contains(t))) ids << h.id;
    }
    return ids;
}

QStringList HostListView::shown() const {
    QStringList ids = found();
    if (need >= 0) ids.removeIf([this](const QString &id) { return !needs(model->todo(id), need); });
    if (sorted < 0) return ids;
    // A number, then a text where the numbers are the same.
    QHash<QString, std::pair<double, QString>> keys;
    for (const QString &id : ids) {
        const Host *h = model->host(id);
        const Todo t = model->todo(id);
        std::pair<double, QString> k{0, h->name.toLower()};
        switch (sorted) {
            case 0: k.first = int(h->reach); break;
            case 2: k.second = h->address; break;
            case 3: k.second = h->user.toLower(); break;
            case 4: k.second = (h->received ? h->fromContact : h->group).toLower(); break;
            case 5: k.second = h->os.toLower(); break;
            case 6: {
                const QJsonObject disk = Ui::fullestDisk(model->metrics().value(id));
                k.first = disk.isEmpty() ? -1 : Ui::quota(disk);
                break;
            }
            case 7: k.first = model->connected(id); break;
            // Security first, then a reboot, then the others; what is not known at the end.
            case UPDATES: k.first = t.when ? std::max(0, t.security) * 1e6 + (t.reboot ? 5e5 : 0) + std::max(0, t.packages) : -1; break;
            default: break;
        }
        keys.insert(id, k);
    }
    std::stable_sort(ids.begin(), ids.end(), [&](const QString &a, const QString &b) {
        return descending ? keys[b] < keys[a] : keys[a] < keys[b];
    });
    return ids;
}

void HostListView::sortBy(int column) {
    if (column == ACTIONS) return;
    // What matters first: the fullest disks, the most updates, the most sessions. The names from A.
    const bool most = column == 6 || column == 7 || column == UPDATES;
    if (column != sorted) {
        sorted = column;
        descending = most;
    } else if (descending == most) {
        descending = !most;
    } else {
        sorted = -1;
    }
    table->horizontalHeader()->setSortIndicatorShown(sorted >= 0);
    if (sorted >= 0) table->horizontalHeader()->setSortIndicator(sorted, descending ? Qt::DescendingOrder : Qt::AscendingOrder);
    fill();
}

QString HostListView::selected() const {
    int r = table->currentRow();
    return r < 0 || !table->item(r, 1) || !table->selectionModel()->hasSelection() ? QString() : table->item(r, 1)->data(Qt::UserRole).toString();
}

void HostListView::fill() {
    QString keep = selected();
    refreshTodo();
    QStringList ids = shown();
    table->setRowCount(int(ids.size()));
    for (int r = 0; r < ids.size(); r++) {
        const Host *h = model->host(ids[r]);
        table->setCellWidget(r, 0, centred(Ui::hostState(h->reach)));
        table->setItem(r, 0, cell(""));
        table->setItem(r, 1, cell(h->name, h->id));
        QTableWidgetItem *a = cell(h->address + ":" + QString::number(h->port));
        a->setFont(QFont("DejaVu Sans Mono", 8));
        table->setItem(r, 2, a);
        table->setItem(r, 3, cell(h->user));
        table->setItem(r, 4, cell(h->received ? T("hosts.from", h->fromContact) : folderLabel(h->group)));
        table->setItem(r, 5, cell(h->os));
        int n = model->connected(h->id);
        table->setItem(r, 7, cell(n ? QString::number(n) : QString()));
        auto *acts = new QWidget;
        auto *row = new QHBoxLayout(acts);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(2);
        row->setAlignment(Qt::AlignCenter);
        QString id = h->id;
        row->addWidget(Ui::action("terminal", T("hosts.console"), [this, id] { model->showOrOpen(id); }));
        row->addWidget(Ui::action("edit", T("common.edit"), [this, id] { actions->editHost(id); }));
        table->setCellWidget(r, ACTIONS, acts);
        if (id == keep) table->selectRow(r);
    }
    refreshDisks();
    refreshUpdates();
    for (QPushButton *b : needSelection) b->setEnabled(!selected().isEmpty());
}

void HostListView::refreshDisks() {
    for (int r = 0; r < table->rowCount(); r++) {
        QString id = table->item(r, 1)->data(Qt::UserRole).toString();
        QJsonObject m = model->metrics().value(id);
        QJsonObject d = Ui::fullestDisk(m);
        QWidget *w;
        if (d.isEmpty()) {
            QLabel *l = Ui::faint(m.isEmpty() ? QString() : m["error"].isString() ? T("metrics.notAvailable") : T("metrics.reading"));
            if (m["error"].isString()) l->setToolTip(m["error"].toString());
            w = l;
        } else {
            QString dot = d["dot"].toString();
            QString free = Ui::measure(qint64(d["freeKb"].toDouble()));
            auto *b = new UsageBar(Ui::quota(d), dot == "/" ? T("disk.free", free) : T("disk.freeIn", free, dot), 50);
            b->setToolTip(Ui::disksTip(m));
            w = b;
        }
        table->setCellWidget(r, 6, centred(w));
    }
}

void HostListView::refreshUpdates() {
    for (int r = 0; r < table->rowCount(); r++) {
        const QString id = table->item(r, 1)->data(Qt::UserRole).toString();
        const Todo t = model->todo(id);
        auto *box = new QWidget;
        auto *row = new QHBoxLayout(box);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        if (t.when) {
            if (t.security > 0) row->addWidget(Ui::chip("error", T("summary.updates.security", t.security)));
            else if (t.packages > 0) row->addWidget(Ui::chip("neutral", T("summary.updates.count", t.packages)));
            else if (t.packages == 0) row->addWidget(Ui::faint(T("summary.updates.none")));
            if (t.reboot) row->addWidget(Ui::chip("warn", T("hosts.todo.rebootChip")));
            QStringList tip;
            if (t.packages >= 0) tip << T("summary.updates.count", t.packages);
            if (t.reboot) tip << T("summary.reboot") + ": " + T("summary.reboot.needed");
            // An old reading must not pass for a new one.
            tip << T("metrics.readAt", Ui::dateTime(t.when));
            box->setToolTip(tip.join('\n'));
        }
        table->setItem(r, UPDATES, cell(""));
        table->setCellWidget(r, UPDATES, centred(box));
    }
}

void HostListView::refreshTodo() {
    int count[NEEDS] = {}, unread = 0;
    qint64 oldest = 0;
    const QStringList ids = found();
    for (const QString &id : ids) {
        const Todo t = model->todo(id);
        for (int n = 0; n < NEEDS; n++) count[n] += needs(t, n);
        if (!t.when) unread += !t.offline;
        else if (!oldest || t.when < oldest) oldest = t.when;
    }
    if (need >= 0 && !count[need]) need = -1;  // the last one is done
    const QString names[NEEDS] = {T("hosts.todo.security"), T("hosts.todo.reboot"),
                                  T("hosts.todo.disk", qRound(Todo::DISK_FULL * 100)), T("hosts.todo.offline")};
    bool any = false;
    for (int n = 0; n < NEEDS; n++) {
        needButtons[n]->setText(names[n] + "  " + QString::number(count[n]));
        needButtons[n]->setVisible(count[n] > 0);
        needButtons[n]->setChecked(need == n);
        any = any || count[n];
    }
    // Several terminals at once make sense for a few servers that can be reached.
    openAll->setVisible(need >= 0 && need != Unreachable && count[need] <= 8);
    QStringList note;
    if (!any && !ids.isEmpty() && !unread) note << T("hosts.todo.nothing");
    if (unread) note << T("hosts.todo.unread", unread);
    if (oldest) note << T("hosts.todo.since", Ui::dateTime(oldest));
    todoNote->setText(note.join(" · "));
}

// ── Host summary ──

void CpuColumns::paintEvent(QPaintEvent *) {
    QPainter p(this);
    constexpr int SAMPLES = 30;
    double w = width() / double(SAMPLES), alt = height() - 4;
    int first = SAMPLES - int(values.size());
    for (int i = 0; i < values.size(); i++) {
        double h = std::max(1.0, values[i] * alt);
        p.fillRect(QRectF((first + i) * w + w * 0.12, height() - h, std::max(1.0, w * 0.76), h), Theme::accent);
    }
}

namespace {
/** A details row: faint caption, then the value; a thin line below. */
void detail(QGridLayout *g, int row, const QString &caption, QWidget *value) {
    auto *c = Ui::faint(caption);
    c->setMinimumWidth(140);
    auto *line = new QFrame;
    line->setFixedHeight(1);
    Theme::style(line, "background: @border;");
    g->addWidget(c, row * 2, 0);
    g->addWidget(value ? value : Ui::faint(T("common.notSet")), row * 2, 1);
    g->addWidget(line, row * 2 + 1, 0, 1, 2);
}

QWidget *hbox() {
    auto *w = new QWidget;
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(6);
    return w;
}

QString duration(qint64 s) {
    qint64 d = s / 86400, h = s % 86400 / 3600, m = s % 3600 / 60;
    return d > 0 ? (d == 1 ? T("uptime.day", d, h) : T("uptime.days", d, h)) : h > 0 ? T("uptime.hours", h, m) : T("uptime.minutes", m);
}

QString tone(std::optional<double> score) {
    return !score ? "none" : *score < 0.5 ? "bad" : *score < 0.8 ? "warn" : "ok";
}

QColor toneColour(const QString &t) {
    return t == "bad" ? Theme::critical : t == "warn" ? Theme::amber : t == "ok" ? Theme::ok : Theme::border;
}

std::optional<double> scoreOf(const QList<QJsonObject> &checks) {
    double got = 0, all = 0;
    for (const QJsonObject &c : checks) {
        double w = c["weight"].toDouble();
        all += w;
        QString l = c["level"].toString();
        got += w * (l == "OK" ? 1 : l == "WARN" ? 0.5 : 0);
    }
    if (all == 0) return std::nullopt;
    return got / all;
}

/** The small ring of a security card, with its percentage. */
class Ring : public QWidget {
public:
    explicit Ring(double s) : score(s) { setFixedSize(42, 42); }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QRectF r(4, 4, 34, 34);
        p.setPen(QPen(Theme::track, 4));
        p.drawEllipse(r);
        p.setPen(QPen(toneColour(tone(score)), 4, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(r, 90 * 16, int(-360 * 16 * std::clamp(score, 0.0, 1.0)));
        QFont f = font();
        f.setPixelSize(10);
        f.setBold(true);
        p.setFont(f);
        p.setPen(Theme::text);
        p.drawText(rect(), Qt::AlignCenter, QString("%1%").arg(qRound(score * 100)));
    }

private:
    double score;
};

/** The switch of a check: on and green when safe, on and amber when it could be better, off and red when not. */
class Switch : public QWidget {
public:
    explicit Switch(const QString &l) : level(l) { setFixedSize(26, 14); }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor c = level == "OK" ? Theme::ok : level == "WARN" ? Theme::amber : Theme::critical;
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(rect(), 7, 7);
        p.setBrush(Qt::white);
        double x = level == "BAD" ? 7 : width() - 7;
        p.drawEllipse(QPointF(x, height() / 2.0), 5, 5);
    }

private:
    QString level;
};

QString shown(const QJsonObject &c) {
    QString v = c["value"].toString();
    QString id = c["id"].toString();
    if (v.isEmpty()) return {};
    if (id == "server.updates") return T("summary.updates.security", v);
    if (id == "conn.version") return v.split(QRegularExpression("\\s+")).first().replace('_', ' ');
    static const QRegularExpression setting("^[A-Z][A-Za-z]+ \\S+$");
    if (id.startsWith("server.") && setting.match(v).hasMatch()) return v.mid(v.indexOf(' ') + 1);
    return QString(v).replace("@openssh.com", "");
}
}  // namespace

HostSummaryView::HostSummaryView(Model *model, Actions *actions, const QString &hostId, QWidget *parent)
    : QWidget(parent), model(model), actions(actions), id(hostId) {
    const Host *h = model->host(id);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *page = new QWidget;
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(8, 8, 8, 8);
    col->setSpacing(8);
    scroll->setWidget(page);
    outer->addWidget(scroll);

    updatesBox = hbox();
    rebootBox = hbox();
    upFor = new QLabel;
    auto *details = new QWidget;
    grid = new QGridLayout(details);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(3);
    grid->setColumnStretch(1, 1);
    showDetails();

    cpu = new Gauge("CPU");
    ram = new Gauge(T("summary.memory"));
    disk = new Gauge(T("summary.diskRoot"));
    security = new Gauge(T("security.gauge"), true);
    auto *rings = new QWidget;
    auto *rl = new QHBoxLayout(rings);
    rl->setContentsMargins(0, 0, 0, 0);
    for (Gauge *x : {cpu, ram, disk, security}) rl->addWidget(x, 1);
    note = Ui::faint("");
    note->setWordWrap(true);
    auto *resources = new QWidget;
    auto *resCol = new QVBoxLayout(resources);
    resCol->setContentsMargins(0, 0, 0, 0);
    resCol->addWidget(rings);
    resCol->addWidget(note);
    resCol->addStretch(1);
    auto *line = new QHBoxLayout;
    line->setSpacing(8);
    line->addWidget(Ui::panel(T("common.status"), details), 1);
    line->addWidget(Ui::panel(T("summary.resources"), resources), 1);
    col->addLayout(line);

    securityBody = new QWidget;
    new QVBoxLayout(securityBody);
    securityBody->layout()->setContentsMargins(0, 0, 0, 0);
    IconButton *again = Ui::action("refresh", T("security.refresh"), [this] {
        haveSecurity = false;
        showSecurity();
        this->model->request(this, "host.security", {{"host", id}, {"force", true}}, [this](const QJsonValue &v) {
            securityReport = v.toObject();
            haveSecurity = true;
            showSecurity();
        }, [](const QString &) {});
    });
    col->addWidget(Ui::panel(T("security.title"), securityBody, again));

    auto *disksBox = new QWidget;
    disks = new QVBoxLayout(disksBox);
    disks->setContentsMargins(0, 0, 0, 0);
    col->addWidget(Ui::panel(T("summary.disks"), disksBox));
    columns = new CpuColumns;
    columns->setFixedHeight(120);
    col->addWidget(Ui::panel(T("summary.cpuHistory", 30 * 4 / 60), columns));

    // Notes: saved with the host.
    auto *notesBox = new QWidget;
    auto *nc = new QVBoxLayout(notesBox);
    nc->setContentsMargins(0, 0, 0, 0);
    noteText = new QPlainTextEdit(h->note);
    noteText->setPlaceholderText(T("notes.prompt"));
    Theme::style(noteText, "font-family: 'DejaVu Sans Mono';");
    noteText->setMinimumHeight(100);
    noteUnsaved = new QLabel(T("notes.unsaved"));
    Theme::style(noteUnsaved, "color: @warn;");
    savedNote = h->note;
    noteSave = Ui::primary(T("common.save"), "save", [this] {
        const Host *x = this->model->host(id);
        if (!x) return;
        QJsonObject c = x->json;
        c["note"] = noteText->toPlainText();
        this->model->request("host.save", {{"host", c}});
    });
    connect(noteText, &QPlainTextEdit::textChanged, this, &HostSummaryView::refreshNote);
    refreshNote();
    nc->addWidget(Ui::bar({noteSave}, {noteUnsaved}));
    nc->addWidget(noteText);
    col->addWidget(Ui::panel(T("summary.notes"), notesBox));
    col->addStretch(1);

    connect(model, &Model::metricsChanged, this, [this](const QString &changed) {
        if (changed != id) return;
        show();
        this->model->request(this, "metrics.history", {{"host", id}}, [this](const QJsonValue &v) {
            columns->values.clear();
            for (const QJsonValue &x : v.toObject()["cpu"].toArray()) columns->values << x.toDouble();
            columns->update();
        });
    });
    round = new QTimer(this);
    round->setInterval(4000);
    connect(round, &QTimer::timeout, this, [this] {
        this->model->request("metrics.refresh", {{"host", id}});
        // The backend keeps the updates for minutes: asking once a minute costs nothing in between.
        if (++ticks % 15 == 0) askUpdates(false);
    });
    showUpdates({});
    showSecurity();
    if (h->reach != Host::Reach::Offline) {
        // Without forcing: a host that refuses access must be left alone.
        model->request("metrics.refresh", {{"host", id}});
        askUpdates(false);
        round->start();
    }
    show();
    model->request(this, "metrics.history", {{"host", id}}, [this](const QJsonValue &v) {
        for (const QJsonValue &x : v.toObject()["cpu"].toArray()) columns->values << x.toDouble();
        columns->update();
    });
}

/** The table of the host's data: drawn again in place when the host changes, the readings around it stay. */
void HostSummaryView::askUpdates(bool force) {
    model->request(this, "host.updates", {{"host", id}, {"force", force}}, [this](const QJsonValue &v) {
        updates = v.toObject();
        this->model->keepUpdates(id, updates);
        haveUpdates = true;
        showUpdates(updates);
        showSecurity();
    }, [](const QString &) {});
    model->request(this, "host.security", {{"host", id}, {"force", force}}, [this](const QJsonValue &v) {
        securityReport = v.toObject();
        haveSecurity = true;
        showSecurity();
    }, [](const QString &) {});
}

void HostSummaryView::showDetails() {
    const Host *h = model->host(id);
    if (!h) return;
    // The boxes filled by the readings are kept: only taken out of the grid, to go back in their rows.
    for (QWidget *keep : {updatesBox, rebootBox, static_cast<QWidget *>(upFor)}) grid->removeWidget(keep);
    while (QLayoutItem *i = grid->takeAt(0)) {
        if (i->widget()) i->widget()->deleteLater();
        delete i;
    }
    QString auth = h->auth == Host::Auth::Key ? (h->key.isEmpty() ? T("summary.auth.keyAuto") : T("summary.auth.key", h->key))
                 : h->auth == Host::Auth::Agent ? T("auth.agent") : T("summary.auth.password");
    int r = 0;
    auto *state = hbox();
    setChildren(state, {Ui::hostState(h->reach)});
    detail(grid, r++, T("common.status"), state);
    detail(grid, r++, T("summary.updates"), updatesBox);
    detail(grid, r++, T("summary.reboot"), rebootBox);
    detail(grid, r++, T("host.address"), Ui::code(h->address + ":" + QString::number(h->port)));
    detail(grid, r++, T("host.user"), new QLabel(h->user));
    detail(grid, r++, T("summary.jump"), h->jump.isEmpty() ? nullptr : Ui::code(h->jump));
    detail(grid, r++, T("host.auth"), new QLabel(auth));
    detail(grid, r++, T("host.os"), h->os.isEmpty() ? nullptr : new QLabel(h->os));
    detail(grid, r++, T("summary.upFor"), upFor);
    detail(grid, r++, T("host.folder"), new QLabel(folderLabel(h->group)));
    detail(grid, r++, T("summary.connected"), new QLabel(QString::number(model->connected(id))));
}

void HostSummaryView::refreshNote() {
    bool changed = noteText->toPlainText() != savedNote;
    noteSave->setEnabled(changed);
    noteUnsaved->setVisible(changed);
}

void HostSummaryView::refresh() {
    const Host *h = model->host(id);
    if (!h) return;
    showDetails();
    // The note: what was saved is the new reference; a note changed elsewhere replaces the text only if untouched here.
    if (noteText->toPlainText() == savedNote && h->note != savedNote) noteText->setPlainText(h->note);
    savedNote = h->note;
    refreshNote();
    show();
    showUpdates(updates);
    showSecurity();
    // Reachable again: the readings start, as when the page opened.
    if (h->reach != Host::Reach::Offline && !round->isActive()) {
        model->request("metrics.refresh", {{"host", id}});
        askUpdates(false);
        round->start();
    }
}

void HostSummaryView::showUpdates(const QJsonObject &u) {
    const Host *h = model->host(id);
    if (!h) return;
    if (!haveUpdates) {
        QString text = h->reach == Host::Reach::Offline ? T("summary.unreachable") : T("summary.updates.checking");
        setChildren(updatesBox, {Ui::chip("neutral", text)});
        setChildren(rebootBox, {Ui::chip("neutral", text)});
        return;
    }
    if (u["error"].isString()) {
        setChildren(updatesBox, {Ui::faint(u["error"].toString())});
        setChildren(rebootBox, {Ui::faint(u["error"].toString())});
        return;
    }
    if (u["packages"].isNull()) setChildren(updatesBox, {Ui::chip("neutral", T("summary.updates.unknown"))});
    else if (u["packages"].toInt() == 0) setChildren(updatesBox, {Ui::chip("ok", T("summary.updates.none"))});
    else {
        QList<QWidget *> l{Ui::chip("warn", T("summary.updates.count", u["packages"].toInt()))};
        if (u["security"].toInt() > 0) l << Ui::chip("error", T("summary.updates.security", u["security"].toInt()));
        setChildren(updatesBox, l);
    }
    if (u["reboot"].isNull()) setChildren(rebootBox, {Ui::chip("neutral", T("summary.reboot.unknown"))});
    else if (!u["reboot"].toBool()) setChildren(rebootBox, {Ui::chip("ok", T("summary.reboot.no"))});
    else {
        QList<QWidget *> l{Ui::chip("error", T("summary.reboot.needed"))};
        if (u["rebootBecause"].isString()) {
            QLabel *why = Ui::faint(u["rebootBecause"].toString());
            why->setToolTip(u["rebootBecause"].toString());
            l << why;
        }
        setChildren(rebootBox, l);
    }
}

void HostSummaryView::show() {
    const Host *h = model->host(id);
    if (!h) return;
    QJsonObject e = model->metrics().value(id);
    QJsonObject r = e["resources"].toObject();
    while (QLayoutItem *i = disks->takeAt(0)) {
        if (i->widget()) i->widget()->deleteLater();
        delete i;
    }
    if (r.isEmpty()) {
        QString why = h->reach == Host::Reach::Offline ? T("summary.unreachable") : e["error"].isString() ? e["error"].toString() : T("metrics.reading");
        for (Gauge *g : {cpu, ram, disk}) g->set(std::nullopt, "");
        note->setText(why);
        upFor->clear();
        disks->addWidget(Ui::faint(why));
        return;
    }
    cpu->set(r["cpuUsage"].isNull() ? std::nullopt : std::optional<double>(r["cpuUsage"].toDouble()), QString("%1 vCPU").arg(r["cpu"].toInt()));
    qint64 total = qint64(r["memTotalKb"].toDouble()), used = total - qint64(r["memFreeKb"].toDouble());
    ram->set(total > 0 ? std::optional<double>(double(used) / total) : std::nullopt, T("summary.usedOf", Ui::measure(used), Ui::measure(total)));
    QJsonObject root;
    for (const QJsonValue &v : r["disks"].toArray())
        if (v.toObject()["dot"].toString() == "/") root = v.toObject();
    disk->set(root.isEmpty() ? std::nullopt : std::optional<double>(Ui::quota(root)),
              root.isEmpty() ? QString() : T("summary.usedOf", Ui::measure(qint64(root["usedKb"].toDouble())), Ui::measure(qint64(root["totalKb"].toDouble()))));
    upFor->setText(duration(qint64(r["onForS"].toDouble())));
    note->setText(e["error"].isString() ? T("metrics.stale", e["error"].toString()) : QString());
    for (const QJsonValue &v : r["disks"].toArray()) {
        QJsonObject d = v.toObject();
        auto *row = new QWidget;
        auto *l = new QHBoxLayout(row);
        l->setContentsMargins(0, 2, 0, 2);
        l->setSpacing(12);
        QLabel *dot = Ui::code(d["dot"].toString());
        dot->setFixedWidth(120);
        l->addWidget(dot);
        l->addWidget(new UsageBar(Ui::quota(d), T("summary.diskLine", Ui::measure(qint64(d["usedKb"].toDouble())), Ui::measure(qint64(d["totalKb"].toDouble())),
                                                  Ui::measure(qint64(d["freeKb"].toDouble()))), 260));
        l->addStretch(1);
        disks->addWidget(row);
    }
}

void HostSummaryView::showSecurity() {
    const Host *h = model->host(id);
    if (!h) return;
    QList<QJsonObject> checks;
    for (const QJsonValue &v : securityReport["checks"].toArray()) checks << v.toObject();
    // The security updates count of the summary, as a check of the server.
    if (haveUpdates && !updates["error"].isString() && !updates["security"].isNull()) {
        checks.erase(std::remove_if(checks.begin(), checks.end(), [](const QJsonObject &c) { return c["id"].toString() == "server.updates"; }), checks.end());
        int n = updates["security"].toInt();
        checks << QJsonObject{{"id", "server.updates"}, {"level", n > 0 ? "BAD" : "OK"}, {"value", QString::number(n)}, {"fix", QJsonValue()}, {"weight", 2}};
    }
    QWidget *box = securityBody;
    QLayout *l = box->layout();
    while (QLayoutItem *i = l->takeAt(0)) {
        if (i->widget()) i->widget()->deleteLater();
        delete i;
    }
    QString waiting = h->reach == Host::Reach::Offline ? T("summary.unreachable") : T("summary.updates.checking");
    if (!haveSecurity || checks.isEmpty()) {
        l->addWidget(Ui::faint(haveSecurity && securityReport["error"].isString() ? securityReport["error"].toString() : waiting));
        security->set(std::nullopt, "");
        return;
    }
    auto score = scoreOf(checks);
    int bad = int(std::count_if(checks.begin(), checks.end(), [](const QJsonObject &c) { return c["level"].toString() != "OK"; }));
    security->set(score, bad == 0 ? T("security.allGood") : T("security.toLook", bad));
    auto *cards = new QWidget;
    auto *row = new QHBoxLayout(cards);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(10);
    struct Area { QString prefix, icon, title; };
    for (const Area &a : {Area{"conn.", "lock", "security.area.connection"}, Area{"client.", "key", "security.area.key"},
                          Area{"server.", "server", "security.area.server"}}) {
        QList<QJsonObject> mine;
        for (const QJsonObject &c : checks)
            if (c["id"].toString().startsWith(a.prefix)) mine << c;
        // Red, then amber, then green; inside each, what counts more first.
        std::sort(mine.begin(), mine.end(), [](const QJsonObject &x, const QJsonObject &y) {
            auto rank = [](const QString &level) { return level == "BAD" ? 0 : level == "WARN" ? 1 : 2; };
            int a1 = rank(x["level"].toString()), b1 = rank(y["level"].toString());
            return a1 != b1 ? a1 < b1 : x["weight"].toInt() > y["weight"].toInt();
        });
        row->addWidget(securityCard(a.prefix, a.icon, T(a.title.toLatin1().constData()), mine), 1);
    }
    l->addWidget(cards);
    QString text = T("security.readOnly");
    if (std::any_of(checks.begin(), checks.end(), [](const QJsonObject &c) {
            return c["level"].toString() != "OK" && c["fix"].isString() && c["id"].toString().startsWith("server.");
        }))
        text += " " + T("security.fixHint");
    if (bad > 0) text += " " + T("security.hover");
    QLabel *n = Ui::faint(text);
    n->setWordWrap(true);
    Theme::style(n, "color: @faint; font-size: 11px;");
    l->addWidget(n);
}

QWidget *HostSummaryView::securityCard(const QString &prefix, const QString &icon, const QString &title, const QList<QJsonObject> &checks) {
    auto score = scoreOf(checks);
    QString t = tone(score);
    QColor c = toneColour(t);
    auto *card = new QFrame;
    card->setObjectName("card");
    Theme::style(card, QString("#card { background: @veil; border: 1px solid @border; border-top: 3px solid %1; border-radius: 6px; }").arg(c.name()));
    auto *col = new QVBoxLayout(card);
    col->setContentsMargins(12, 10, 12, 12);
    col->setSpacing(10);
    auto *head = new QHBoxLayout;
    head->setSpacing(10);
    auto *badge = new QLabel;
    badge->setFixedSize(34, 34);
    badge->setAlignment(Qt::AlignCenter);
    QColor bg = t == "none" ? Theme::on : QColor(int(c.red() * 0.35), int(c.green() * 0.35), int(c.blue() * 0.35));
    Theme::style(badge, QString("background: %1; border-radius: 17px;").arg(bg.name()));
    badge->setPixmap(Icons::pixmap(icon, 18, t == "none" ? Theme::text : c.lighter(140), 2, devicePixelRatioF()));
    head->addWidget(badge);
    auto *names = new QVBoxLayout;
    names->setSpacing(1);
    auto *tl = new QLabel(title);
    Theme::style(tl, "font-size: 14px; font-weight: bold;");
    names->addWidget(tl);
    int toLook = int(std::count_if(checks.begin(), checks.end(), [](const QJsonObject &x) { return x["level"].toString() != "OK"; }));
    names->addWidget(Ui::faint(checks.isEmpty() ? QString() : toLook == 0 ? T("security.allGood") : T("security.toLook", toLook)));
    head->addLayout(names);
    head->addStretch(1);
    if (score) head->addWidget(new Ring(*score));
    col->addLayout(head);
    if (checks.isEmpty()) {
        QLabel *e = Ui::faint(prefix == "server." ? (securityReport["error"].isString() ? securityReport["error"].toString() : T("security.serverUnknown"))
                                                  : T("security.keyUnknown"));
        e->setWordWrap(true);
        col->addWidget(e);
    }
    for (const QJsonObject &x : checks) {
        QString cid = x["id"].toString();
        auto *rowBox = new QWidget;
        auto *rc = new QVBoxLayout(rowBox);
        rc->setContentsMargins(0, 0, 0, 0);
        rc->setSpacing(3);
        auto *line = new QHBoxLayout;
        line->setSpacing(8);
        line->addWidget(new Switch(x["level"].toString()));
        line->addWidget(new QLabel(T(("security." + cid).toLatin1().constData())));
        line->addStretch(1);
        QString s = shown(x);
        if (!s.isEmpty()) {
            QLabel *v = Ui::code(s);
            Theme::style(v, "font-family: 'DejaVu Sans Mono'; font-size: 11px; color: @faint;");
            line->addWidget(v);
        }
        rc->addLayout(line);
        QString found = cid == "server.updates" ? s : x["value"].toString();
        QString name = T(("security." + cid).toLatin1().constData());
        rowBox->setToolTip(x["level"].toString() == "OK" ? name + (found.isEmpty() ? "" : ": " + found)
                                                         : T(("security." + cid + ".advice").toLatin1().constData()) + (found.isEmpty() ? "" : "\n\n" + found));
        if (x["level"].toString() != "OK" && x["fix"].isString()) {
            bool isBad = x["level"].toString() == "BAD";
            auto *fix = new QLabel((cid.startsWith("client.") ? "$ " : "→ ") + x["fix"].toString());
            Theme::style(fix, QString("font-family: 'DejaVu Sans Mono'; font-size: 11px; border-radius: 3px; padding: 1px 6px; background: %1; color: %2;")
                                   .arg(isBad ? "@errorBack" : "@warnBack", isBad ? "@errorText" : "@warn"));
            fix->setTextInteractionFlags(Qt::TextSelectableByMouse);
            auto *in = new QHBoxLayout;
            in->setContentsMargins(34, 0, 0, 0);
            in->addWidget(fix);
            in->addStretch(1);
            rc->addLayout(in);
        }
        col->addWidget(rowBox);
    }
    col->addStretch(1);
    return card;
}

// ── Console ──

namespace {
/** A thin upright line between the groups on the band. */
class Separator : public QWidget {
public:
    Separator() { setFixedSize(11, 13); }

protected:
    void paintEvent(QPaintEvent *) override { QPainter(this).fillRect(QRect(5, 0, 1, height()), Theme::bandSeparator); }
};

/** Over a terminal while it connects: a turning arc, the host and where. */
class Connecting : public QWidget {
public:
    Connecting(Model *model, Session *s, QWidget *parent) : QWidget(parent), model(model), s(s) {
        setAttribute(Qt::WA_StyledBackground);
        Theme::style(this, "background: @terminalBg;");
        auto *col = new QVBoxLayout(this);
        col->setAlignment(Qt::AlignCenter);
        col->setSpacing(10);
        spinner = new QWidget;
        spinner->setFixedSize(34, 34);
        spinner->installEventFilter(this);
        col->addWidget(spinner, 0, Qt::AlignHCenter);
        const Host *h = model->host(s->hostId);
        what = new QLabel;
        Theme::style(what, "color: @actionHover; font-size: 14px;");
        what->setAlignment(Qt::AlignCenter);
        col->addWidget(what, 0, Qt::AlignHCenter);
        why = new QLabel;
        Theme::style(why, "color: @errorSoft; font-size: 13px;");
        why->setWordWrap(true);
        why->setObjectName("why");
        why->setAlignment(Qt::AlignCenter);
        col->addWidget(why, 0, Qt::AlignHCenter);
        auto *where = new QLabel(h ? h->destination() : QString());
        Theme::style(where, "color: @actionIcon; font-size: 12px; font-family: 'DejaVu Sans Mono';");
        col->addWidget(where, 0, Qt::AlignHCenter);
        buttons = new QWidget;
        auto *row = new QHBoxLayout(buttons);
        row->setSpacing(8);
        row->addWidget(Ui::primary(T("session.retry"), "refresh", [model, s] { model->retry(s); }));
        row->addWidget(Ui::button(T("session.showTerminal"), "terminal", [this] {
            uncovered = true;
            refresh();
        }));
        row->addWidget(Ui::button(T("window.close"), "close", [model, s] { model->closePane(s); }));
        col->addWidget(buttons, 0, Qt::AlignHCenter);
        timer.setInterval(30);
        QObject::connect(&timer, &QTimer::timeout, spinner, [this] {
            angle = (angle + 8) % 360;
            spinner->update();
        });
        QObject::connect(model, &Model::sessionChanged, this, [this](Session *x) {
            if (x == this->s) refresh();
        });
        refresh();
    }

    void refresh() {
        // Only before it ever connected: a connection lost later is said in the terminal, which keeps what it showed.
        bool first = !s->everConnected;
        bool connecting = first && s->state == Session::State::Connecting, failed = first && s->state == Session::State::Error && !uncovered;
        setVisible(connecting || failed);
        const Host *h = model->host(s->hostId);
        QString name = h ? h->name : QString();
        what->setText(connecting ? T("session.connectingTo", name) : T("session.failedTo", name));
        QString e = s->error;
        if (!e.isEmpty()) e[0] = e[0].toUpper();
        why->setText(e);
        why->setVisible(failed && !e.isEmpty());
        fitWhy();
        buttons->setVisible(failed);
        if (connecting) timer.start();
        else timer.stop();
        spinner->update();
        raise();
    }

protected:
    bool eventFilter(QObject *o, QEvent *e) override {
        if (o == spinner && e->type() == QEvent::Paint) {
            QPainter p(spinner);
            p.setRenderHint(QPainter::Antialiasing);
            QRectF r(3, 3, 28, 28);
            if (s->state == Session::State::Connecting) {
                p.setPen(QPen(QColor(124, 196, 255, 60), 3));
                p.drawEllipse(r);
                p.setPen(QPen(Theme::ghostAccent, 3, Qt::SolidLine, Qt::RoundCap));
                p.drawArc(r, -angle * 16, 100 * 16);
            } else {
                Icons::paint(p, "plug-off", QRectF(2, 2, 30, 30), Theme::failure);
            }
            return true;
        }
        return false;
    }
    void resizeEvent(QResizeEvent *) override { fitWhy(); }

private:
    /** The reason as wide as its text, up to WIDEST or the pane, and as tall as it then needs: centred in the column,
     *  a wrapped label is given the height of a narrower guess, and its first and last lines were cut. */
    void fitWhy() {
        constexpr int WIDEST = 520, AIR = 4;
        why->ensurePolished();
        const int natural = why->fontMetrics().boundingRect(QRect(0, 0, WIDEST, 10000), Qt::TextWordWrap, why->text()).width() + 2 * AIR;
        const int wide = std::max(60, std::min({WIDEST, natural, width() - 24}));
        why->setFixedSize(wide, std::max(0, why->heightForWidth(wide)));  // -1 while there is no text
    }

    Model *model;
    Session *s;
    QWidget *spinner, *buttons;
    QLabel *what, *why;
    QTimer timer;
    int angle = 0;
    bool uncovered = false;
};

/**
 * A slot: a band across its top (as Terminator's title bars: the host, what the shell says it is doing, the
 * commands on the right), the terminal right under it, and the cover over the terminal; an amber edge when synced.
 */
/**
 * Over the terminal being typed in: a 1 px line along its top, brightest in the middle and fading out at both ends,
 * with a faint green fading down from it. In the green the waves of the backdrop are lit with (it follows the theme).
 */
class FocusFrame : public QWidget {
public:
    explicit FocusFrame(QWidget *parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        hide();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        constexpr int lineAlpha = 140;  // the middle of the line, out of 255
        constexpr int haze = 12;        // how far the green fades down, in px
        constexpr int hazeAlpha = 20;
        QPainter p(this);
        p.setPen(Qt::NoPen);
        QColor clear = Theme::backdropCrest;
        clear.setAlpha(0);
        QColor soft = Theme::backdropCrest;
        soft.setAlpha(hazeAlpha);
        QLinearGradient down(0, 0, 0, haze);
        down.setColorAt(0, soft);
        down.setColorAt(1, clear);
        p.fillRect(QRectF(0, 0, width(), haze), down);
        QColor strong = Theme::backdropCrest;
        strong.setAlpha(lineAlpha);
        QLinearGradient across(0, 0, width(), 0);
        across.setColorAt(0, clear);
        across.setColorAt(0.5, strong);
        across.setColorAt(1, clear);
        p.fillRect(QRectF(0, 0, width(), 1), across);
    }
};

/** The bottom edge of the files drawer: dragged up or down, it gives the files more or less of the terminal. */
class DrawerEdge : public QWidget {
public:
    DrawerEdge(std::function<void(int globalY)> dragged, std::function<void()> released)
        : dragged(std::move(dragged)), released(std::move(released)) {
        setCursor(Qt::SizeVerCursor);
        setFixedHeight(6);
        setAttribute(Qt::WA_StyledBackground);
        setObjectName("drawerEdge");
        Theme::style(this, "#drawerEdge { background: @border; } #drawerEdge:hover { background: @edge; }");
        setToolTip(T("files.drawer.drag"));
    }

protected:
    void mousePressEvent(QMouseEvent *e) override { e->accept(); }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (e->buttons() & Qt::LeftButton) dragged(int(e->globalPosition().y()));
    }
    void mouseReleaseEvent(QMouseEvent *) override { released(); }

private:
    std::function<void(int)> dragged;
    std::function<void()> released;
};

class Slot : public QWidget {
public:
    /**
     * `files`, if given, is a drawer lowered over the top of the terminal: it slides down when `slide`, the first
     * time it shows, and takes the share of the terminal's height the session keeps. The terminal then fits in what
     * is left below it, so its prompt stays in sight; it is resized once the drawer stops (not at every step of the
     * slide or of a drag, each of which would resize the shell on the server).
     */
    Slot(QWidget *view, QWidget *bar, Connecting *cover, TerminalView *terminal, bool synced, bool ghost, bool production,
         Session *session = nullptr, QWidget *files = nullptr, bool slide = false)
        : view(view), bar(bar), cover(cover), terminal(terminal), session(session), sliding(slide) {
        setAttribute(Qt::WA_StyledBackground);
        setObjectName("slot");
        QString bg = ghost ? "transparent" : "@terminalBg";
        Theme::style(this, "#slot { background: " + bg + "; border-radius: " + QString::number(CORNER) + "px;" +
                               (synced ? " border: 2px solid @syncedBorder; }" : production ? " border: 2px solid #b91c1c; }" : " }"));
        int pad = synced ? 4 : production ? 2 : 0;
        auto *l = new QVBoxLayout(this);
        l->setContentsMargins(pad, pad, pad, pad);
        l->setSpacing(0);
        l->addWidget(bar);
        if (files) {
            room = new QWidget;
            room->setFixedHeight(0);
            l->addWidget(room);
        }
        l->addWidget(view, 1);
        // The files view keeps its own sheet.
        if (qobject_cast<TerminalView *>(view)) Theme::style(view, "border: none;");
        cover->setParent(this);
        if (files) {
            // Opaque even in ghost mode: lists over the text of a see-through terminal could not be read.
            drawer = new QWidget(this);
            drawer->setObjectName("filesDrawer");
            drawer->setAttribute(Qt::WA_StyledBackground);
            Theme::style(drawer, ghost ? "#filesDrawer { background: rgba(12, 14, 16, 0.94); }" : "#filesDrawer { background: @bg; }");
            auto *dl = new QVBoxLayout(drawer);
            dl->setContentsMargins(0, 0, 0, 0);
            dl->setSpacing(0);
            dl->addWidget(files, 1);
            dl->addWidget(new DrawerEdge([this](int y) { drag(y); }, [this] {
                held = false;
                settle();
            }));
            drawer->setGeometry(0, 0, 0, 0);
        }
        frame = new FocusFrame(this);
    }

    /**
     * `now` takes the keys: the line on top of this terminal if it is this one. Anything that is not a terminal
     * (the tree, another window) leaves it where it was, on the last terminal typed in.
     */
    void typing(QWidget *now) {
        if (!qobject_cast<TerminalView *>(now)) return;
        bool on = now == terminal;
        frame->setVisible(on);
        if (on) frame->raise();
    }

    /** How round the corners of a terminal are, in px: barely. */
    static constexpr int CORNER = 7;

protected:
    void resizeEvent(QResizeEvent *) override {
        // Slightly round corners: what is inside (band, terminal, drawer) is cut to them.
        QPainterPath round;
        round.addRoundedRect(QRectF(rect()), CORNER, CORNER);
        setMask(QRegion(round.toFillPolygon().toPolygon()));
        // Over the terminal only: the band stays usable while it connects.
        QRect in = inside();
        if (drawer) {
            if (sliding && !animation) slideDown();
            else if (!sliding && !held) settle();
            drawer->raise();
        }
        cover->setGeometry(in);
        cover->raise();
        // The glow on the terminal alone, not on the band above it nor on the drawer.
        frame->setGeometry(in.adjusted(0, room ? room->minimumHeight() : 0, 0, 0));
        frame->raise();
        if (auto *t = qobject_cast<TerminalView *>(view)) t->setScrollTop(0);
    }

private:
    /** Where the terminal is: below the band, inside the border of a synced tab. */
    QRect inside() const {
        QRect in = rect().marginsRemoved(layout()->contentsMargins());
        in.setTop(in.top() + bar->sizeHint().height());
        return in;
    }

    /** The drawer's place: its share of the terminal, leaving at least a few lines of the terminal below it. */
    QRect drawn(const QRect &in) const {
        int most = std::max(0, in.height() - 60);
        int h = std::clamp(int(in.height() * session->filesShare), std::min(160, most), most);
        return QRect(in.topLeft(), QSize(in.width(), h));
    }

    void slideDown() {
        QRect to = drawn(inside());
        animation = new QPropertyAnimation(drawer, "geometry", this);
        animation->setDuration(180);
        animation->setEasingCurve(QEasingCurve::OutCubic);
        animation->setStartValue(QRect(to.topLeft(), QSize(to.width(), 0)));
        animation->setEndValue(to);
        connect(animation, &QPropertyAnimation::finished, this, [this] {
            sliding = false;
            settle();
        });
        animation->start();
    }

    /** The drawer where it belongs, and the terminal in the room left below it. */
    void settle() {
        QRect to = drawn(inside());
        drawer->setGeometry(to);
        room->setFixedHeight(to.height());
        frame->setGeometry(inside().adjusted(0, to.height(), 0, 0));
    }

    void drag(int globalY) {
        QRect in = inside();
        if (in.height() <= 0 || sliding) return;
        held = true;
        int y = mapFromGlobal(QPoint(0, globalY)).y() - in.top();
        session->filesShare = std::clamp(double(y) / in.height(), 0.2, 0.9);
        drawer->setGeometry(drawn(in));
    }

    QWidget *view, *bar;
    Connecting *cover;
    TerminalView *terminal;
    Session *session;
    QWidget *drawer = nullptr, *room = nullptr;
    QPropertyAnimation *animation = nullptr;
    bool sliding, held = false;
    FocusFrame *frame = nullptr;
};
}  // namespace

ConsoleView::ConsoleView(Model *model, Actions *actions, const QString &hostId, QWidget *parent)
    : QWidget(parent), model(model), actions(actions), hostId(hostId) {
    build(nullptr);
}

ConsoleView::ConsoleView(Model *model, Actions *actions, QWidget *extra, QWidget *parent)
    : QWidget(parent), model(model), actions(actions), ghost(true) {
    build(extra);
}

void ConsoleView::build(QWidget *extra) {
    setAttribute(Qt::WA_StyledBackground, !ghost);
    Theme::style(this, ghost ? "" : "ConsoleView { background: transparent; }");
    auto *col = new QVBoxLayout(this);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    strip = new TabStrip;
    strip->ghost = ghost;
    if (extra) {
        auto *top = new QHBoxLayout;
        top->setContentsMargins(0, 0, 6, 0);
        top->setSpacing(4);
        top->addWidget(strip, 1);
        top->addWidget(extra);
        col->addLayout(top);
    } else {
        col->addWidget(strip);
    }
    area = new QWidget;
    areaLayout = new QVBoxLayout(area);
    areaLayout->setContentsMargins(0, 0, 0, 0);
    col->addWidget(area, 1);
    connect(strip, &TabStrip::currentChanged, this, [this](int i) {
        if (i < 0 || i >= shownTabs.size()) return;
        if (ghost) shown = shownTabs[i];
        this->model->showSession(shownTabs[i]);
    });
    connect(strip, &TabStrip::tabClicked, this, &ConsoleView::terminalsWanted);
    connect(strip, &TabStrip::plusClicked, this, &ConsoleView::terminalsWanted);
    connect(strip, &TabStrip::closeRequested, this, [this](int i) {
        if (i >= 0 && i < shownTabs.size()) this->model->closeSession(shownTabs[i]);
    });
    // Always a local shell, whatever the tab in view: another session of a server is in the menu of its host.
    connect(strip, &TabStrip::plusClicked, this, [this] { this->model->openLocal(); });
    connect(model, &Model::sessionsChanged, this, &ConsoleView::rebuild);
    connect(model, &Model::sessionChanged, this, &ConsoleView::refreshStrip);
    // Another tab of the same host is the same page for the window, which leaves this console in place: it shows the
    // tab by itself. For any other position the window puts another page here.
    connect(model, &Model::positionChanged, this, [this] {
        const Position &p = this->model->position();
        if (ghost || (p.kind == Position::HostItem && p.item == "console" && p.key == this->hostId)) rebuild();
    });
    rebuild();
}

void ConsoleView::setPage(QWidget *p) {
    if (page && page != p) page->hide();
    page = p;
    if (p && layout()->indexOf(p) < 0) static_cast<QVBoxLayout *>(layout())->addWidget(p, 1);
    if (p) p->show();
    area->setVisible(!p);
}

/** Ghost mode: the active tab of the host chosen in the tree, otherwise the one shown, otherwise the last one opened. */
Session *ConsoleView::chooseTab() {
    Session *next = nullptr;
    if (model->position().kind == Position::HostItem) next = model->active().value(model->position().key);
    if (next && !model->sessions().contains(next)) next = nullptr;
    if (!next && shown && model->sessions().contains(shown)) next = shown;
    if (!next && !model->sessions().isEmpty()) next = model->sessions().last()->tab();
    return next ? next->tab() : nullptr;
}

ConsoleView::~ConsoleView() {
    release();
}

/** The terminals belong to their sessions: taken out before the containers they sit in are thrown away. */
void ConsoleView::release() {
    for (Session *s : model->sessions())
    {
        if (s->view && s->view->parentWidget() && this->isAncestorOf(s->view)) {
            s->view->hide();
            s->view->setGhost(false);
            s->view->setParent(nullptr);
        }
        if (s->files && s->files->parentWidget() && this->isAncestorOf(s->files)) {
            s->files->hide();
            s->files->setParent(nullptr);
        }
    }
}

void ConsoleView::refreshStrip() {
    shownTabs = model->tabs();
    Session *active = ghost ? shown : model->active().value(hostId);
    QList<TabStrip::Item> items;
    int current = -1;
    for (int i = 0; i < shownTabs.size(); i++) {
        Session *s = shownTabs[i];
        const Host *h = model->host(s->hostId);
        using State = Session::State;
        TabStrip::State st = s->state == State::Connected ? TabStrip::State::Connected : s->state == State::Error ? TabStrip::State::Error
                           : s->state == State::Closed ? TabStrip::State::Closed : TabStrip::State::Connecting;
        QString stateText = Ui::sessionStateText(s->state);
        bool attention = false;
        for (Session *p : s->panes()) attention = attention || p->attention;
        items.append({s->title, s->title + "\n" + (h ? h->destination() : QString()) + " · " + stateText, st, attention});
        if (s == active) current = i;
    }
    strip->setTabs(items, current);
}

void ConsoleView::rebuild() {
    // The part that has the keyboard gets it back.
    QWidget *focus = QApplication::focusWidget();
    release();
    while (QLayoutItem *i = areaLayout->takeAt(0)) {
        if (i->widget()) i->widget()->deleteLater();
        delete i;
    }
    if (ghost) shown = chooseTab();
    refreshStrip();
    Session *active = ghost ? shown : model->active().value(hostId);
    const Host *h = model->host(hostId);
    QWidget *body;
    if (ghost && !active) {
        body = new QWidget;
    } else if (model->sessions().isEmpty()) {
        auto *dest = new QWidget;
        auto *dl = new QHBoxLayout(dest);
        dl->setContentsMargins(0, 0, 0, 0);
        dl->addWidget(Ui::faint(T("sessions.col.destination")));
        dl->addWidget(Ui::code(h ? h->destination() : QString()));
        body = placeholder({bigIcon("terminal", Theme::faint), strong(T("sessions.none")), dest,
                            Ui::primary(T("console.open"), "terminal", [this] { model->openSession(hostId); })});
        strip->hide();
    } else if (!active || !model->sessions().contains(active)) {
        body = placeholder({bigIcon("terminal", Theme::faint), strong(T("console.noSessionsOn", h ? h->name : QString())),
                            Ui::primary(T("console.open"), "terminal", [this] { model->openSession(hostId); })});
        strip->show();
    } else {
        Session *tab = active->tab();
        // In sight now (the ghost window too, which chooses its own tab): what it rang for is seen.
        QTimer::singleShot(0, model, [m = model, tab] {
            if (m->sessions().contains(tab)) m->seen(tab);
        });
        body = tab->layout() ? draw(tab->layout(), tab) : slot(tab, false);
        strip->show();
        for (Session *p : tab->panes()) p->view->setGhost(ghost);
        Session *keys = nullptr;
        for (Session *p : tab->panes())
            if (p->view == focus) keys = p;
        if (!keys) keys = tab;
        // Marked at once, even before the window has the keyboard (at launch, the first terminal).
        QList<QWidget *> parts = body->findChildren<QWidget *>();
        parts.append(body);
        for (QWidget *w : parts)
            if (auto *sl = dynamic_cast<Slot *>(w)) sl->typing(keys->view);
        QTimer::singleShot(0, keys->view, [v = QPointer<TerminalView>(keys->view)] {
            if (v) v->setFocus();
        });
    }
    areaLayout->addWidget(body);
}

QWidget *ConsoleView::draw(Pane *p, Session *tab) {
    bool synced = tab->synced && tab->panes().size() > 1;
    if (!p->divided()) return slot(p->session(), synced);
    auto *split = new QSplitter(p->sideBySide() ? Qt::Horizontal : Qt::Vertical);
    split->setHandleWidth(2);
    split->setChildrenCollapsible(false);
    Theme::style(split, QString("QSplitter { background: transparent; }") + " QSplitter::handle { background: @border; }"
                         "QSplitter::handle:hover { background: @checkEdge; }");
    split->addWidget(draw(p->first(), tab));
    split->addWidget(draw(p->second(), tab));
    // Where the separator was, once the splitter knows its size.
    QTimer::singleShot(0, split, [split, p] {
        int total = p->sideBySide() ? split->width() : split->height();
        int a = int(total * p->divider);
        split->setSizes({a, total - a});
    });
    connect(split, &QSplitter::splitterMoved, split, [split, p] {
        QList<int> s = split->sizes();
        if (s.size() == 2 && s[0] + s[1] > 0) p->divider = double(s[0]) / (s[0] + s[1]);
    });
    return split;
}

QWidget *ConsoleView::slot(Session *s, bool synced) {
    auto *bar = new QWidget;
    bar->setObjectName("terminalActions");
    bar->setAttribute(Qt::WA_StyledBackground);
    // Its height is matched by the head over the hosts on the left (MainWindow::hostColumn).
    bar->setFixedHeight(22);
    // The band shades across like the window's backdrop behind the tabs; in ghost mode it fades into the see-through.
    // The same on every terminal: the one being typed in is marked by a line on top of the terminal (FocusFrame).
    Theme::style(bar, ghost ? "#terminalActions { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 rgba(255,255,255,0.08), stop:1 rgba(255,255,255,0)); }"
                            : "#terminalActions { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 @backdropFrom, stop:0.55 @backdropMiddle, stop:1 @backdropTo); }");
    // A server in production: a red band in every theme, so that it is not taken for another.
    const Host *host = model->host(s->hostId);
    const bool production = host && host->production;
    if (production) bar->setStyleSheet("#terminalActions { background: #991b1b; }");
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(6, 2, 6, 2);
    row->setSpacing(2);
    // The host on the left, the commands on the right and, in the middle of the band, what the shell calls itself
    // (user@host: folder): the two sides stretch alike, so the title stays at the centre of the terminal.
    QList<QWidget *> buttons = actions->terminalButtons(s);
    auto *left = new QWidget, *right = new QWidget;
    auto *ll = new QHBoxLayout(left), *rl = new QHBoxLayout(right);
    for (QBoxLayout *l : {ll, rl}) {
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(2);
    }
    // Lines set the host apart from the title, and the title from the commands.
    if (!buttons.isEmpty() && s->hostId != Host::LOCAL) {
        ll->addWidget(buttons.takeFirst());
        ll->addWidget(new Separator);
    }
    ll->addStretch(1);
    rl->addStretch(1);
    if (!buttons.isEmpty()) rl->addWidget(new Separator);
    for (QWidget *b : buttons) rl->addWidget(b);
    // On the band (not in ghost mode, where it is see-through): its own colours for the text and the icons.
    if (!ghost) {
        for (QWidget *side : {left, right}) {
            for (IconButton *b : side->findChildren<IconButton *>())
                if (b->colour.get() == Theme::actionIcon) {
                    b->colour = Theme::bandIcon;
                    b->hoverColour = Theme::bandHover;
                }
            for (QLabel *l : side->findChildren<QLabel *>("hostName")) Theme::style(l, "color: @bandText;");
        }
    }
    auto *title = new QLabel(s->view->windowTitle());
    Theme::style(title, ghost ? "color: @faint; font-size: 11px; padding: 0 8px;" : "color: @bandText; font-size: 11px; padding: 0 8px;");
    title->setAlignment(Qt::AlignCenter);
    title->setMinimumWidth(0);
    connect(s->view, &QWidget::windowTitleChanged, title, &QLabel::setText);
    row->addWidget(left, 1);
    row->addWidget(title);
    row->addWidget(right, 1);
    auto *cover = new Connecting(model, s, nullptr);
    // The files of this computer and of the server, in a drawer lowered over the top of the terminal; it slides down
    // only when it opens, not each time the consoles are laid out again.
    QWidget *drawer = nullptr;
    bool slide = false;
    if (s->showFiles && s->hostId != Host::LOCAL) {
        if (!s->files) s->files = new FilesView(model, s);
        static_cast<FilesView *>(s->files.data())->setGhost(ghost);
        drawer = s->files;
        slide = !drawer->property("open").toBool();
        drawer->setProperty("open", true);
        drawer->show();
    } else if (s->files) {
        s->files->setProperty("open", false);
    }
    s->view->show();
    TerminalView *view = s->view;
    auto *sl = new Slot(s->view, bar, cover, view, synced, ghost, production, s, drawer, slide);
    // It stays on the last terminal typed in while the keyboard is elsewhere (the tree, another window).
    if (view->hasFocus()) sl->typing(view);
    connect(qApp, &QApplication::focusChanged, sl, [sl](QWidget *, QWidget *now) { sl->typing(now); });
    // A menu and file drops, once per terminal: the view outlives the console.
    if (!s->view->property("wired").toBool()) {
        s->view->setProperty("wired", true);
        Model *m = model;
        Actions *a = actions;
        connect(s->view, &TerminalView::menuRequested, m, [m, a, s](const QPoint &at) {
            if (!m->sessions().contains(s)) return;
            QMenu *menu = a->terminalMenu(s);
            menu->exec(at);
            menu->deleteLater();
        });
        connect(s->view, &TerminalView::filesDropped, m, [a, s](const QStringList &files) { a->upload(s, files); });
        connect(s->view, &TerminalView::nameDoubleClicked, m, [a, m, s](const QString &name, const QString &command, const QPoint &at) {
            if (m->sessions().contains(s)) a->openName(s, name, command, at);
        });
    }
    cover->refresh();
    return sl;
}

