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
#include <memory>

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

void TunnelsDialog::open(Model *model, QWidget *window, const QString &hostId) {
    const Host *h = model->host(hostId);
    if (!h) return;
    QJsonObject host = h->json;
    FramedDialog d(window, T("tunnel.dialog.title", h->name));
    auto *help = new QLabel(T("tunnel.help"));
    help->setWordWrap(true);
    Theme::style(help, "color: @faint;");
    d.body()->addWidget(help);
    auto *table = new QTableWidget(0, 6);
    table->setHorizontalHeaderLabels({T("tunnel.col.name"), T("tunnel.col.kind"), T("tunnel.col.port"), T("tunnel.col.to"), T("tunnel.col.auto"), ""});
    table->verticalHeader()->hide();
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table->setColumnWidth(0, 150);
    table->setColumnWidth(1, 130);
    table->setColumnWidth(2, 140);
    table->setColumnWidth(4, 50);
    table->setColumnWidth(5, 36);
    table->setMinimumSize(760, 240);
    d.body()->addWidget(table);
    auto *problem = new QLabel;
    Theme::style(problem, "color: @errorSoft;");
    problem->setWordWrap(true);
    d.body()->addWidget(problem);
    // Not a problem, but said: a tunnel on an address other than loopback is open to everyone on the network.
    auto *exposed = new QLabel;
    Theme::style(exposed, "color: @warn;");
    exposed->setWordWrap(true);
    d.body()->addWidget(exposed);
    QPushButton *add = d.addButton(T("tunnel.add"), true);
    QPushButton *ok = d.buttons(T("common.save"));

    struct Row {
        QLineEdit *name, *port, *to;
        QComboBox *kind;
        QCheckBox *autoStart;
        QWidget *cells[6];
    };
    auto rows = std::make_shared<QList<Row>>();
    std::function<void()> check;
    auto centred = [](QWidget *w) {
        auto *cell = new QWidget;
        auto *l = new QHBoxLayout(cell);
        l->setContentsMargins(0, 0, 0, 0);
        l->setAlignment(Qt::AlignCenter);
        l->addWidget(w);
        return cell;
    };
    auto addRow = [&, table, rows](const QJsonObject &t) {
        Row r;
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
        r.to->setPlaceholderText("localhost:8006");
        r.autoStart = new QCheckBox;
        r.autoStart->setChecked(t["auto"].toBool());
        r.autoStart->setToolTip(T("tunnel.col.auto.tip"));
        IconButton *remove = Ui::action("trash", T("tunnel.remove"));
        int at = table->rowCount();
        table->insertRow(at);
        r.cells[0] = r.name;
        r.cells[1] = r.kind;
        r.cells[2] = r.port;
        r.cells[3] = r.to;
        r.cells[4] = centred(r.autoStart);
        r.cells[5] = centred(remove);
        for (int c = 0; c < 6; c++) table->setCellWidget(at, c, r.cells[c]);
        rows->append(r);
        QWidget *mark = r.cells[0];
        QObject::connect(remove, &QAbstractButton::clicked, table, [table, rows, mark, &check] {
            for (int i = 0; i < rows->size(); i++)
                if ((*rows)[i].cells[0] == mark) {
                    table->removeRow(i);
                    rows->removeAt(i);
                    break;
                }
            check();
        });
        for (QLineEdit *f : {r.name, r.port, r.to}) QObject::connect(f, &QLineEdit::textChanged, table, [&check] { check(); });
        QLineEdit *to = r.to;
        // SOCKS goes wherever each connection asks: nothing to write there.
        auto socksOrNot = [to, kind = r.kind] {
            bool socks = kind->currentData().toString() == "socks";
            to->setEnabled(!socks);
            to->setPlaceholderText(socks ? QString::fromUtf8("\u2014") : "localhost:8006");
        };
        QObject::connect(r.kind, &QComboBox::currentIndexChanged, table, [&check, socksOrNot] {
            socksOrNot();
            check();
        });
        socksOrNot();
    };
    // What the rows say, as the host keeps it; the first problem in `why`, the rows open to the network in `open`.
    auto read = [rows](QString *why, QStringList *open = nullptr) {
        QJsonArray out;
        QStringList seen;
        for (int i = 0; i < rows->size(); i++) {
            const Row &r = (*rows)[i];
            QString kind = r.kind->currentData().toString(), bind, toHost;
            int port = 0, toPort = 0;
            QString line = QString::number(i + 1);
            // A row left empty is no tunnel.
            if (r.port->text().trimmed().isEmpty() && r.to->text().trimmed().isEmpty() && r.name->text().trimmed().isEmpty()) continue;
            if (!splitAddress(r.port->text(), &bind, &port)) {
                if (why->isEmpty()) *why = T("tunnel.error.port", line);
                continue;
            }
            // On loopback unless said: another address is reachable by anyone on the same network.
            QString b = bind.toLower();
            bool loop = b.isEmpty() || b == "localhost" || b == "::1" || b.startsWith("127.");
            if (!loop && kind == "socks") {
                if (why->isEmpty()) *why = T("tunnel.error.socksOpen", line);
                continue;
            }
            if (!loop && kind == "local" && open) *open << line;
            QJsonObject t{{"kind", kind}, {"port", port}, {"auto", r.autoStart->isChecked()}};
            if (!r.name->text().trimmed().isEmpty()) t["name"] = r.name->text().trimmed();
            if (!bind.isEmpty()) t["bind"] = bind;
            if (kind != "socks") {
                if (!splitAddress(r.to->text(), &toHost, &toPort) || toHost.isEmpty()) {
                    if (why->isEmpty()) *why = T("tunnel.error.to", line);
                    continue;
                }
                t["toHost"] = toHost;
                t["toPort"] = toPort;
            }
            // Two forwards on the same port here (or on the server) cannot both run.
            QString place = (kind == "remote" ? "r:" : "l:") + bind + ":" + QString::number(port);
            if (int before = int(seen.indexOf(place)); before >= 0 && why->isEmpty()) *why = T("tunnel.error.same", line, QString::number(before + 1));
            seen << place;
            out.append(t);
        }
        return out;
    };
    check = [&] {
        QString why;
        QStringList open;
        read(&why, &open);
        problem->setText(why);
        problem->setVisible(!why.isEmpty());
        exposed->setText(T("tunnel.warning.open", open.join(", ")));
        exposed->setVisible(!open.isEmpty());
        ok->setEnabled(why.isEmpty());
    };
    for (const QJsonValue &v : host["tunnels"].toArray()) addRow(v.toObject());
    QObject::connect(add, &QPushButton::clicked, &d, [&] {
        addRow({{"kind", "local"}});
        (*rows).last().port->setFocus();
        check();
    });
    if (rows->isEmpty()) addRow({{"kind", "local"}});
    check();
    if (d.exec() != QDialog::Accepted) return;
    QString why;
    QJsonArray tunnels = read(&why);
    if (!why.isEmpty()) return;
    // The host as it is now (it may have changed while the window was open), with its new tunnels.
    if (const Host *now = model->host(hostId)) host = now->json;
    host["tunnels"] = tunnels;
    model->request("host.save", {{"host", host}}, [model, hostId](const QJsonValue &) { model->refreshTunnels(hostId); });
}
