#include "dialogs/Tunnels.h"
#include "app/core/Model.h"
#include "app/tools/Texts.h"
#include "widgets/parts/Chrome.h"
#include "widgets/look/Icons.h"
#include "widgets/look/Theme.h"
#include "widgets/parts/Ui.h"
#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <optional>

namespace {
/** "8006", "0.0.0.0:8006", "[::1]:8006", "db.lan:5432": the address (empty if none) and the port. */
bool splitAddress(const QString &text, QString *host, int *port) {
    QString t = text.trimmed();
    host->clear();
    QString number = t;
    if (t.startsWith('[')) {
        qsizetype close = t.indexOf("]:");
        if (close < 0) return false;
        *host = t.mid(1, close - 1);
        number = t.mid(close + 2);
    } else if (qsizetype colon = t.lastIndexOf(':'); colon >= 0) {
        *host = t.left(colon);
        number = t.mid(colon + 1);
        if (host->contains(':')) return false;
    }
    bool ok = false;
    *port = number.toInt(&ok);
    return ok && *port > 0 && *port < 65536;
}

QString joinAddress(const QString &host, int port) {
    if (host.isEmpty()) return QString::number(port);
    return (host.contains(':') ? "[" + host + "]" : host) + ":" + QString::number(port);
}
}  // namespace

QString TunnelsDialog::browserAddress(const QJsonObject &t) {
    static const QList<int> secure{443, 8006, 8443, 9090, 10000};
    int listening = t["listening"].toInt(t["port"].toInt());
    QString bind = t["bind"].toString();
    QString host = bind.isEmpty() || bind == "0.0.0.0" || bind == "::" ? "localhost" : bind;
    return QString(secure.contains(t["toPort"].toInt()) ? "https" : "http") + "://" + joinAddress(host, listening);
}

namespace {
/** One row of the window: a tunnel being written. */
struct TunnelRow {
    QLineEdit *name, *port, *to;
    QComboBox *kind;
    QCheckBox *autoStart;
    QWidget *first;  // what finds the row again when its trash button is pressed

    bool empty() const {
        return port->text().trimmed().isEmpty() && to->text().trimmed().isEmpty() && name->text().trimmed().isEmpty();
    }
};

/**
 * The window: a table of rows, what is wrong with them, and who else could reach them. What the text of a row says
 * (a port, an address) is read here; whether a tunnel may run and who could reach it is the backend's rule
 * (tunnel.check), asked each time the rows change.
 */
class TunnelsWindow {
public:
    TunnelsWindow(Model *model, QWidget *parent, const Host &host)
        : model(model), d(parent, T("tunnel.dialog.title", host.name)) {
        build();
        for (const QJsonValue &v : host.json["tunnels"].toArray()) addRow(v.toObject());
        if (rows.isEmpty()) addRow({{"kind", "local"}});
        check();
    }

    /** The tunnels as the host keeps them, once saved; nothing if the window was cancelled. */
    std::optional<QJsonArray> exec() {
        if (d.exec() != QDialog::Accepted) return std::nullopt;
        QString why;
        QJsonArray out = collect(&why);
        if (!why.isEmpty()) return std::nullopt;
        return out;
    }

private:
    void build();
    void addRow(const QJsonObject &t);
    void removeRow(QWidget *first);
    QJsonArray collect(QString *why) const;
    void check();
    void checked(const QList<int> &sent, const QJsonValue &answer, int when);

    Model *model;
    FramedDialog d;
    QTableWidget *table = nullptr;
    QLabel *problem = nullptr, *exposed = nullptr;
    QPushButton *ok = nullptr;
    QList<TunnelRow> rows;
    /** The rows' lines (1 for the first) of what collect() last gave, in the same order. */
    mutable QList<int> lines;
    /** Each check asked of the backend: an answer to an older one is dropped. */
    int asked = 0;
};

QWidget *centred(QWidget *w) {
    auto *cell = new QWidget;
    auto *l = new QHBoxLayout(cell);
    l->setContentsMargins(0, 0, 0, 0);
    l->setAlignment(Qt::AlignCenter);
    l->addWidget(w);
    return cell;
}

void TunnelsWindow::build() {
    auto *help = new QLabel(T("tunnel.help"));
    help->setWordWrap(true);
    Theme::style(help, "color: @faint;");
    d.body()->addWidget(help);
    table = new QTableWidget(0, 6);
    table->setHorizontalHeaderLabels({T("tunnel.col.name"), T("tunnel.col.kind"), T("tunnel.col.port"), T("tunnel.col.to"), T("tunnel.col.auto"), ""});
    table->verticalHeader()->hide();
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    const int widths[] = {150, 130, 140, 0, 50, 36};
    for (int c = 0; c < 6; c++)
        if (widths[c]) table->setColumnWidth(c, widths[c]);
    table->setMinimumSize(760, 240);
    d.body()->addWidget(table);
    problem = new QLabel;
    Theme::style(problem, "color: @errorSoft;");
    // Not a problem, but said: a tunnel others can reach.
    exposed = new QLabel;
    Theme::style(exposed, "color: @warn;");
    for (QLabel *l : {problem, exposed}) {
        l->setWordWrap(true);
        l->hide();
        d.body()->addWidget(l);
    }
    QPushButton *add = d.addButton(T("tunnel.add"), true);
    ok = d.buttons(T("common.save"));
    QObject::connect(add, &QPushButton::clicked, &d, [this] {
        addRow({{"kind", "local"}});
        rows.last().port->setFocus();
        check();
    });
}

void TunnelsWindow::addRow(const QJsonObject &t) {
    TunnelRow r;
    r.name = new QLineEdit(t["name"].toString());
    r.name->setPlaceholderText(T("tunnel.col.name.hint"));
    r.kind = new QComboBox;
    r.kind->addItem(T("tunnel.kind.local"), "local");
    r.kind->addItem(T("tunnel.kind.remote"), "remote");
    r.kind->addItem(T("tunnel.kind.socks"), "socks");
    r.kind->setCurrentIndex(std::max(0, r.kind->findData(t["kind"].toString("local"))));
    r.port = new QLineEdit(t.contains("port") ? joinAddress(t["bind"].toString(), t["port"].toInt()) : QString());
    r.port->setPlaceholderText("8006");
    r.to = new QLineEdit(t.contains("toHost") ? joinAddress(t["toHost"].toString(), t["toPort"].toInt()) : QString());
    r.autoStart = new QCheckBox;
    r.autoStart->setChecked(t["auto"].toBool());
    r.autoStart->setToolTip(T("tunnel.col.auto.tip"));
    r.first = r.name;
    IconButton *remove = Ui::action("trash", T("tunnel.remove"));
    int at = table->rowCount();
    table->insertRow(at);
    QWidget *cells[] = {r.name, r.kind, r.port, r.to, centred(r.autoStart), centred(remove)};
    for (int c = 0; c < 6; c++) table->setCellWidget(at, c, cells[c]);
    rows.append(r);
    QObject::connect(remove, &QAbstractButton::clicked, table, [this, first = r.first] { removeRow(first); });
    for (QLineEdit *f : {r.name, r.port, r.to}) QObject::connect(f, &QLineEdit::textChanged, table, [this] { check(); });
    // SOCKS goes wherever each connection asks: nothing to write there.
    auto socksOrNot = [to = r.to, kind = r.kind] {
        bool socks = kind->currentData().toString() == "socks";
        to->setEnabled(!socks);
        to->setPlaceholderText(socks ? QString::fromUtf8("\u2014") : "localhost:8006");
    };
    QObject::connect(r.kind, &QComboBox::currentIndexChanged, table, [this, socksOrNot] {
        socksOrNot();
        check();
    });
    socksOrNot();
}

void TunnelsWindow::removeRow(QWidget *first) {
    for (int i = 0; i < rows.size(); i++)
        if (rows[i].first == first) {
            table->removeRow(i);
            rows.removeAt(i);
            break;
        }
    check();
}

QJsonArray TunnelsWindow::collect(QString *why) const {
    QJsonArray out;
    QStringList seen;
    lines.clear();
    auto fail = [why](const QString &text) {
        if (why->isEmpty()) *why = text;
    };
    for (int i = 0; i < rows.size(); i++) {
        const TunnelRow &r = rows[i];
        if (r.empty()) continue;  // a row left empty is no tunnel
        QString kind = r.kind->currentData().toString(), bind, toHost, line = QString::number(i + 1);
        int port = 0, toPort = 0;
        if (!splitAddress(r.port->text(), &bind, &port)) {
            fail(T("tunnel.error.port", line));
            continue;
        }
        QJsonObject t{{"kind", kind}, {"port", port}, {"auto", r.autoStart->isChecked()}};
        if (!r.name->text().trimmed().isEmpty()) t["name"] = r.name->text().trimmed();
        if (!bind.isEmpty()) t["bind"] = bind;
        if (kind != "socks") {
            if (!splitAddress(r.to->text(), &toHost, &toPort) || toHost.isEmpty()) {
                fail(T("tunnel.error.to", line));
                continue;
            }
            t["toHost"] = toHost;
            t["toPort"] = toPort;
        }
        // Two forwards on the same port here (or on the server) cannot both run.
        QString place = (kind == "remote" ? "r:" : "l:") + bind + ":" + QString::number(port);
        if (int before = int(seen.indexOf(place)); before >= 0) fail(T("tunnel.error.same", line, QString::number(before + 1)));
        seen << place;
        out.append(t);
        lines << i + 1;
    }
    return out;
}

void TunnelsWindow::check() {
    QString why;
    QJsonArray tunnels = collect(&why);
    problem->setText(why);
    problem->setVisible(!why.isEmpty());
    // Saved only once the backend has said the rows may run.
    ok->setEnabled(false);
    if (!why.isEmpty()) {
        exposed->hide();
        return;
    }
    int now = ++asked;
    QList<int> sent = lines;
    model->request(&d, "tunnel.check", {{"tunnels", tunnels}}, [this, sent, now](const QJsonValue &v) { checked(sent, v, now); });
}

void TunnelsWindow::checked(const QList<int> &sent, const QJsonValue &answer, int when) {
    if (when != asked) return;
    QString why;
    QStringList network, internet;
    QJsonArray items = answer.toArray();
    for (int i = 0; i < items.size() && i < sent.size(); i++) {
        QJsonObject a = items[i].toObject();
        QString line = QString::number(sent[i]);
        if (!a["problem"].toString().isEmpty() && why.isEmpty()) why = T("tunnel.error.row", line, a["problem"].toString());
        if (a["exposure"].toString() == "network") network << line;
        if (a["exposure"].toString() == "internet") internet << line;
    }
    problem->setText(why);
    problem->setVisible(!why.isEmpty());
    QStringList warnings;
    if (!network.isEmpty()) warnings << T("tunnel.warning.open", network.join(", "));
    if (!internet.isEmpty()) warnings << T("tunnel.warning.internet", internet.join(", "));
    exposed->setText(warnings.join("\n"));
    exposed->setVisible(!warnings.isEmpty());
    ok->setEnabled(why.isEmpty());
}
}  // namespace

void TunnelsDialog::open(Model *model, QWidget *window, const QString &hostId) {
    const Host *h = model->host(hostId);
    if (!h) return;
    TunnelsWindow w(model, window, *h);
    std::optional<QJsonArray> tunnels = w.exec();
    if (!tunnels) return;
    // The host as it is now (it may have changed while the window was open), with its new tunnels.
    const Host *now = model->host(hostId);
    if (!now) return;
    QJsonObject host = now->json;
    host["tunnels"] = *tunnels;
    model->request("host.save", {{"host", host}}, [model, hostId](const QJsonValue &) { model->refreshTunnels(hostId); });
}
