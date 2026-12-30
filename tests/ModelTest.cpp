// The tabs and splits of the Model, against tests/fakecore.py.
#include "app/core/Backend.h"
#include "app/core/Model.h"
#include "app/tools/Texts.h"
#include "dialogs/Commands.h"
#include "terminal/TabStrip.h"
#include "terminal/TerminalView.h"
#include "window/main/Actions.h"
#include "window/panels/Views.h"

#include <QClipboard>
#include <QDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QtTest>

class ModelTest : public QObject {
    Q_OBJECT

    Backend *backend = nullptr;
    Model *model = nullptr;

    /** Waits for a reply of the fake backend. */
    QJsonValue ask(const QString &op) {
        QJsonValue got;
        bool done = false;
        backend->request(op, {}, [&](const QJsonValue &v, const QString &) {
            got = v;
            done = true;
        });
        if (!QTest::qWaitFor([&] { return done; }, 5000)) qFatal("no reply to %s", qPrintable(op));
        return got;
    }

    static bool connected(Session *s) { return s->state == Session::State::Connected; }

    static QString name(Session::State s) {
        using State = Session::State;
        return s == State::Connected ? "CONNECTED" : s == State::Error ? "ERROR" : s == State::Closed ? "CLOSED" : "CONNECTING";
    }

    /** The parts of the tab as "host:state", left to right. */
    static QStringList parts(Session *tab) {
        QStringList r;
        for (Session *p : tab->panes()) r << p->hostId + ":" + name(p->state);
        return r;
    }

    QStringList tabHosts() const {
        QStringList r;
        for (Session *t : model->tabs()) r << t->hostId;
        return r;
    }

    /** What the shell of `s` would get if the user typed `text`. */
    void type(Session *s, const QString &text) { backend->request("session.input", {{"session", s->backend}, {"data", text}}); }

    /** The sessions the fake backend got some input for. */
    QStringList inputsTo() {
        QStringList r;
        for (const QJsonValue &v : ask("fake.log").toArray())
            if (v["op"] == "session.input") r << v["session"].toString();
        return r;
    }

private slots:
    void init() {
        qputenv("LEMURI_CORE", QFINDTESTDATA("fakecore.py").toUtf8());
        backend = new Backend;
        backend->start();
        model = new Model(backend);
        QJsonObject hosts = ask("hosts").toObject();
        emit backend->event("hosts", hosts);
        QCOMPARE(model->hosts().size(), 2);
    }

    void cleanup() {
        delete model;
        delete backend;
        QTest::qWait(10);  // the terminals go on the next turn
    }

    void anAnswerForAWidgetThatIsGoneIsDropped() {
        // A host's page asks for its updates, and is left before the server answers: the answer must not reach it.
        auto *page = new QObject;
        int calls = 0;
        model->request(page, "anything", {}, [&calls](const QJsonValue &) { calls++; });
        delete page;
        auto *kept = new QObject;
        model->request(kept, "anything", {}, [&calls](const QJsonValue &) { calls += 10; });
        ask("fake.log");  // answered after both
        QCOMPARE(calls, 10);
        delete kept;
    }

    void aTabOpensAndConnects() {
        Session *s = model->openSession("h1");
        QVERIFY(s);
        QTRY_VERIFY(connected(s));
        QCOMPARE(s->title, QString("alpha #1"));
        QCOMPARE(model->active().value("h1"), s);
        QCOMPARE(model->position().key, QString("h1"));
        QCOMPARE(model->position().item, QString("console"));
    }

    void splitPartsStayAfterTheirTab() {
        Session *a = model->openSession("h1");
        Session *b = model->openSession("h2");
        Session *a2 = model->split(a, true);
        Session *a3 = model->split(a2, false, "h2");
        QTRY_VERIFY(connected(a2) && connected(a3));
        QCOMPARE(model->sessions(), (QList<Session *>{a, a2, a3, b}));
        QCOMPARE(model->tabs(), (QList<Session *>{a, b}));
        QCOMPARE(a3->owner(), a);
        QVERIFY(a->layout()->divided());
        QVERIFY(a->layout()->sideBySide());
        QCOMPARE(parts(a), (QStringList{"h1:CONNECTED", "h1:CONNECTED", "h2:CONNECTED"}));
    }

    /** The shape of a layout: "h1" for a terminal, "(a|b)" side by side, "(a/b)" one above the other. */
    static QString shape(Pane *p) {
        if (!p->divided()) return p->session()->hostId;
        return "(" + shape(p->first()) + (p->sideBySide() ? "|" : "/") + shape(p->second()) + ")";
    }

    void serversOpenedTogetherFillTabsOfFourAsAGrid() {
        // Seven names, one unknown: four in a grid, then two side by side; the first tab in view.
        model->openSplit({"h1", "h2", "h1", "h2", "nope", "h2", "h1"});
        QList<Session *> tabs = model->tabs();
        QCOMPARE(tabs.size(), 2);
        QCOMPARE(shape(tabs[0]->layout()), QString("((h1|h2)/(h1|h2))"));
        QCOMPARE(shape(tabs[1]->layout()), QString("(h2|h1)"));
        QCOMPARE(model->position().key, QString("h1"));
        // Three: two side by side above, the third across the bottom.
        model->openSplit({"h2", "h1", "h2"});
        QCOMPARE(shape(model->tabs().last()->layout()), QString("((h2|h1)/h2)"));
        // One alone: a tab without splits.
        model->openSplit({"h1"});
        QVERIFY(!model->tabs().last()->layout());
    }

    void aSplitOfSeveralPartsMakesAGridTwoToALine() {
        Session *a = model->openSession("h1");
        // One: a plain split.
        model->splitGrid(a, true, "h2", 1);
        QCOMPARE(shape(a->layout()), QString("(h1|h2)"));
        // Four to the right of h1, in its half: rows of two, three rows as tall as each other, in order.
        model->splitGrid(a, true, "h2", 4);
        Pane *left = a->layout()->first();
        QCOMPARE(shape(left), QString("((h1|h2)/((h2|h2)/h2))"));
        QCOMPARE(left->divider, 1.0 / 3);
        QCOMPARE(left->second()->divider, 0.5);
        QList<Session *> cells = left->sessions();
        QCOMPARE(cells.first(), a);
        for (int i = 2; i < cells.size(); i++) QVERIFY(cells[i]->id.toInt() > cells[i - 1]->id.toInt());
        // Down: columns of two from top to bottom.
        Session *b = model->openSession("h1");
        model->splitGrid(b, false, {}, 2);
        QCOMPARE(shape(b->layout()), QString("((h1/h1)|h1)"));
        // At most MAX_SPLIT.
        Session *c = model->openSession("h2");
        model->splitGrid(c, true, "h1", 9);
        QCOMPARE(c->panes().size(), 1 + Model::MAX_SPLIT);
    }

    void openHereTakesThePlaceOfThePart() {
        Session *a = model->openSession("h1");
        Session *b = model->split(a, true, "h1");
        QCOMPARE(shape(a->layout()), QString("(h1|h1)"));
        int tabs = model->tabs().size();
        // The second part becomes h2, in the same place; the first stays.
        Session *c = model->replace(b, "h2");
        QVERIFY(c && c != b);
        QVERIFY(!model->sessions().contains(b));
        QCOMPARE(shape(a->layout()), QString("(h1|h2)"));
        QCOMPARE(model->tabs().size(), tabs);
        // A tab of its own: a new tab to h2 where it was, the old one closed.
        Session *d = model->openSession("h1");
        int at = model->tabs().indexOf(d);
        Session *e = model->replace(d, "h2");
        QVERIFY(!model->sessions().contains(d));
        QCOMPARE(model->tabs().indexOf(e), at);
        QCOMPARE(e->hostId, QString("h2"));
        // With the counter at 3: a grid of three h1 in its place, two on top and one below.
        Session *f = model->replace(e, "h1");
        model->splitGrid(f, true, "h1", 2);
        QCOMPARE(shape(f->layout()), QString("((h1|h1)/h1)"));
    }

    void aLostConnectionComesBackInTheSameTerminal() {
        Session *a = model->openSession("h1");
        Session *b = model->split(a, true, "h2");
        QTRY_VERIFY(connected(a) && connected(b));
        TerminalView *view = b->view;
        // Laid out, as in the console: wide enough for the lines.
        view->resize(800, 400);
        view->show();
        // The fake shell echoes what it gets: a new line after it, so that what follows does not write over it.
        type(b, "history line\r\n");
        QTRY_VERIFY(view->whereIs("history line").x() >= 0);
        QString before = b->backend;
        // The network goes: the terminal stays, with its text and a note at its foot; nothing typed goes anywhere.
        type(b, "drop\r\n");
        QTRY_COMPARE(b->state, Session::State::Error);
        QVERIFY(view->ended());
        QCOMPARE(b->view, view);
        QCOMPARE(a->panes(), (QList<Session *>{a, b}));
        // Enter: connected again, the same terminal in the same place, what it showed still there.
        QSignalSpy asked(view, &TerminalView::reconnectRequested);
        QTest::keyClick(view, Qt::Key_Return);
        QCOMPARE(asked.size(), 1);
        QTRY_VERIFY(connected(b));
        QVERIFY(b->backend != before);
        QVERIFY(!view->ended());
        QCOMPARE(b->view, view);
        QCOMPARE(a->panes(), (QList<Session *>{a, b}));
        QVERIFY(view->whereIs("history line").x() >= 0);
        QVERIFY(view->whereIs("drop").x() >= 0);
        type(b, "after\r");
        QTRY_VERIFY(view->whereIs("after").x() >= 0);
    }

    void tunnelsAreStartedStoppedAndFollowed() {
        Session *a = model->openSession("h1");
        QTRY_VERIFY(connected(a));
        QSignalSpy changed(model, &Model::tunnelsChanged);
        model->setTunnel(a, "web", true);
        // The reply, then the event with the connections counted.
        QTRY_COMPARE(a->tunnels.size(), 1);
        QTRY_COMPARE(a->tunnels[0].toObject()["connections"].toInt(), 2);
        QCOMPARE(a->tunnels[0].toObject()["state"].toString(), QString("on"));
        QVERIFY(changed.size() >= 2);
        model->setTunnel(a, "web", false);
        QTRY_COMPARE(a->tunnels[0].toObject()["state"].toString(), QString("off"));
        QString why;
        model->setTunnel(a, "bad", true, [&](const QString &e) { why = e; });
        QTRY_VERIFY(why.contains("already taken"));
    }

    void aBellOutOfSightMarksItsTabUntilItIsSeen() {
        Session *a = model->openSession("h1");
        Session *b = model->openSession("h2");
        QTRY_VERIFY(connected(a) && connected(b));
        QSignalSpy called(model, &Model::attention);
        // Neither terminal is on screen in this test: both are out of sight.
        emit a->view->bell();
        QVERIFY(a->attention);
        QCOMPARE(called.size(), 1);
        emit a->view->bell();
        QCOMPARE(called.size(), 1);  // once until it is seen
        emit a->view->notified("make", "done");
        QCOMPARE(called.size(), 2);
        QCOMPARE(called[1][2].toString(), QString("done"));
        // Asked again at once (a program in a loop): one notification every few seconds.
        emit a->view->notified("make", "again");
        QCOMPARE(called.size(), 2);
        model->showSession(a);
        QVERIFY(!a->attention);
        QVERIFY(!b->attention);
    }

    void exitInAPartLeavesALocalShellInItsPlace() {
        Session *a = model->openSession("h1");
        Session *a2 = model->split(a, true);
        Session *a3 = model->split(a2, true, "h2");
        QTRY_VERIFY(connected(a2) && connected(a3));
        type(a2, "exit\r");
        QTRY_COMPARE(parts(a), (QStringList{"h1:CONNECTED", "local:CONNECTED", "h2:CONNECTED"}));
        QVERIFY(!model->sessions().contains(a2));
        QCOMPARE(model->tabs(), QList<Session *>{a});
    }

    void exitInATabLeavesALocalTabInItsPlace() {
        Session *a = model->openSession("h1");
        Session *b = model->openSession("h2");
        QTRY_VERIFY(connected(a) && connected(b));
        type(a, "exit\r");
        QTRY_COMPARE(tabHosts(), (QStringList{"local", "h2"}));
        QVERIFY(!model->sessions().contains(a));
        QVERIFY(!model->active().contains("h1"));
    }

    void thePlusOpensALocalShellFromAServersConsole() {
        Session *a = model->openSession("h1");
        QTRY_VERIFY(connected(a));
        QWidget window;
        Actions actions(model, &window);
        ConsoleView console(model, &actions, "h1");
        emit console.findChild<TabStrip *>()->plusClicked();
        QCOMPARE(tabHosts(), (QStringList{"h1", "local"}));
        QCOMPARE(inView(), model->tabs().last());
    }

    void aClickOnATabOfTheSameHostShowsItsTerminal() {
        Session *first = model->openLocal();
        QWidget window;
        Actions actions(model, &window);
        ConsoleView console(model, &actions, Host::LOCAL);
        auto *strip = console.findChild<TabStrip *>();
        emit strip->plusClicked();
        Session *second = model->tabs().last();
        QVERIFY(second != first);
        QTRY_VERIFY(connected(first) && connected(second));
        QVERIFY(console.isAncestorOf(second->view));
        // The position is the same, the local console: only the tab in view changes.
        emit strip->currentChanged(0);
        QCOMPARE(inView(), first);
        QVERIFY(console.isAncestorOf(first->view));
        QVERIFY(!console.isAncestorOf(second->view));
        emit strip->currentChanged(1);
        QVERIFY(console.isAncestorOf(second->view));
        QVERIFY(!console.isAncestorOf(first->view));
    }

    /** A reading of a host's resources, with its disk that full (percent) or an error. */
    void reading(const QString &id, int full, const QString &error = {}) {
        const QJsonObject disk{{"dot", "/"}, {"totalKb", 100}, {"usedKb", full}, {"freeKb", 100 - full}};
        emit backend->event("metrics", {{"host", id}, {"result", QJsonObject{
            {"when", double(QDateTime::currentMSecsSinceEpoch())}, {"error", error.isEmpty() ? QJsonValue() : QJsonValue(error)},
            {"resources", QJsonObject{{"disks", QJsonArray{disk}}}}}}});
    }

    int asked(const QString &op) {
        int n = 0;
        for (const QJsonValue &v : ask("fake.log").toArray()) n += v["op"] == op;
        return n;
    }

    void updatesAreReadOnlyAfterAGoodReading() {
        model->readUpdates("h1");
        reading("h1", 10, "sign-in failed");
        model->readUpdates("h1");
        QCOMPARE(asked("host.updates"), 0);
        reading("h1", 10);
        model->readUpdates("h1");
        model->readUpdates("h1");  // already being read
        QCOMPARE(asked("host.updates"), 1);
        const double now = double(QDateTime::currentMSecsSinceEpoch());
        model->keepUpdates("h1", {{"packages", 5}, {"security", 2}, {"reboot", true}, {"when", now}});
        model->readUpdates("h1");
        QCOMPARE(asked("host.updates"), 1);
        // A failed one leaves the good one; asked by hand, read again however recent.
        model->keepUpdates("h1", {{"error", "no"}, {"when", now + 1}});
        QCOMPARE(model->todo("h1").security, 2);
        model->updatesAgain("h1");
        model->readUpdates("h1");
        QCOMPARE(asked("host.updates"), 2);
    }

    void theListSaysWhatTheServersNeedAndSortsByIt() {
        const double now = double(QDateTime::currentMSecsSinceEpoch());
        reading("h1", 40);
        reading("h2", 85);
        model->keepUpdates("h1", {{"packages", 0}, {"security", 0}, {"reboot", true}, {"when", now}});
        model->keepUpdates("h2", {{"packages", 9}, {"security", QJsonValue()}, {"reboot", QJsonValue()}, {"when", now}});
        QVERIFY(!model->todo("h1").disk && model->todo("h1").reboot && model->todo("h1").security == 0);
        QVERIFY(model->todo("h2").disk && !model->todo("h2").reboot && model->todo("h2").security == -1);
        QWidget window;
        Actions actions(model, &window);
        HostListView list(model, &actions, HostListView::All);
        auto *table = list.findChild<QTableWidget *>();
        auto names = [&] {
            QStringList l;
            for (int r = 0; r < table->rowCount(); r++) l << table->item(r, 1)->text();
            return l;
        };
        QCOMPARE(names(), (QStringList{"alpha", "beta"}));
        // The disk's head: the fullest first, then the other way, then as before.
        for (const QStringList &want : {QStringList{"beta", "alpha"}, {"alpha", "beta"}, {"alpha", "beta"}}) {
            emit table->horizontalHeader()->sectionClicked(6);
            QCOMPARE(names(), want);
        }
        // The button of the full disks leaves only that server, until the disk has room again.
        QPushButton *full = nullptr;
        for (QPushButton *b : list.findChildren<QPushButton *>())
            if (b->isCheckable() && !b->isHidden() && b->text().startsWith(T("hosts.todo.disk", 80))) full = b;
        QVERIFY(full);
        full->click();
        QCOMPARE(names(), QStringList{"beta"});
        reading("h2", 50);
        QTRY_COMPARE(names(), (QStringList{"alpha", "beta"}));
        QVERIFY(full->isHidden());
    }

    void alertsNameTheServerAndObeyTheSetting() {
        QSignalSpy told(model, &Model::alerted);
        emit backend->event("alert", {{"kind", "down"}, {"hosts", QJsonArray{"h1"}}});
        QCOMPARE(told.size(), 1);
        QCOMPARE(told[0][0].toString(), "h1");
        // Many together: about no one of them. One no longer in the list: nothing to say.
        emit backend->event("alert", {{"kind", "down"}, {"hosts", QJsonArray{"h1", "h2"}}});
        QCOMPARE(told.size(), 2);
        QCOMPARE(told[1][0].toString(), QString());
        QCOMPARE(told[1][2].toString(), "alpha, beta");
        emit backend->event("alert", {{"kind", "disk"}, {"hosts", QJsonArray{"gone"}}, {"mount", "/"}, {"used", 0.95}});
        QCOMPARE(told.size(), 2);
        model->setAlerts(false);
        emit backend->event("alert", {{"kind", "down"}, {"hosts", QJsonArray{"h1"}}});
        QCOMPARE(told.size(), 2);
        // Security updates have a setting of their own, in the backend.
        emit backend->event("alert", {{"kind", "updates"}, {"hosts", QJsonArray{"h1"}}, {"security", QJsonObject{{"h1", 3}}}, {"reboot", QJsonArray{}}});
        QCOMPARE(told.size(), 3);
        QCOMPARE(told[2][0].toString(), "h1");
        emit backend->event("alert", {{"kind", "updates"}, {"hosts", QJsonArray{"h1", "h2"}}, {"security", QJsonObject{{"h1", 3}}}, {"reboot", QJsonArray{"h2"}}});
        QCOMPARE(told.size(), 4);
        QCOMPARE(told[3][0].toString(), QString());
        const QStringList said = told[3][2].toString().split(", ");
        QCOMPARE(said.size(), 2);
        QCOMPARE(said[0], "alpha (3)");
        QVERIFY(said[1].startsWith("beta ("));
        QCOMPARE(told[3][3].toString(), "updates");
        // Back: in the place of the one that said it was down.
        QCOMPARE(told[0][3].toString(), "reach:h1");
        model->setAlerts(true);
    }

    void variablesOfASavedCommand() {
        // The shell's own braces are left alone.
        QCOMPARE(CommandsDialog::variables("echo ${HOME} {a,b} {1..3} | awk '{print $1}'; docker ps --format '{{.Names}}'"), QStringList());
        QCOMPARE(CommandsDialog::variables("ssh {{host}} journalctl -u {{ unità 2 }} {{host}}"), (QStringList{"host", "unità 2"}));
        QCOMPARE(CommandsDialog::filled("a {{x}} {{y}} {{x}}", {{"x", "{{y}}"}}), "a {{y}} {{y}} {{y}}");
        QCOMPARE(CommandsDialog::filled("a {{x}}!", {{"x", "1"}}), "a 1!");
    }

    /** What the fake backend was given to type, by session. */
    QStringList typed(Session *s) {
        QString all;
        for (const QJsonValue &v : ask("fake.log").toArray())
            if (v["op"] == "session.input" && v["session"] == s->backend) all += v["data"].toString();
        return {all};
    }

    void aSavedCommandIsWrittenAndNeverRun() {
        QWidget window;
        Session *a = model->openSession("h1");
        Session *b = model->split(a, true, "h2");
        QTRY_VERIFY(connected(a) && connected(b));
        // Even with new lines in it (a file of preferences edited by hand).
        CommandsDialog::write(model, &window, a, {"disks", "df -h\r\n\x1b[31m; ls\n"});
        QCOMPARE(typed(a), QStringList{"df -h[31m; ls"});
        QCOMPARE(typed(b), QStringList{""});
        // Synced: a dialog first, which says where; accepted, in both.
        model->setSynced(a->tab(), true);
        for (bool accept : {false, true}) {
            QTimer::singleShot(0, this, [&] {
                auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                QVERIFY(d);
                if (accept) d->accept();
                else d->reject();
            });
            CommandsDialog::write(model, &window, a, {"up", "uptime"});
            QCOMPARE(typed(b), QStringList{accept ? "uptime" : ""});
        }
        QCOMPARE(typed(a), QStringList{"df -h[31m; lsuptime"});
    }

    void pastingLinesInProductionAsksFirst() {
        QJsonObject list = ask("hosts").toObject();
        QJsonArray hosts = list["hosts"].toArray();
        QJsonObject beta = hosts[1].toObject();
        beta["production"] = true;
        hosts[1] = beta;
        list["hosts"] = hosts;
        Session *a = model->openSession("h1");
        Session *b = model->split(a, true, "h2");
        QTRY_VERIFY(connected(a) && connected(b));
        QSignalSpy drawn(model, &Model::sessionsChanged);
        emit backend->event("hosts", list);
        QCOMPARE(drawn.size(), 1);  // the open terminals take their red band
        QVERIFY(model->production(a->tab()));
        int asked = 0;
        bool answer = false;
        model->mayPaste = [&](Session *, const QString &) {
            asked++;
            return answer;
        };
        auto paste = [](Session *s, const QString &text) {
            QApplication::clipboard()->setText(text);
            s->view->pasteClipboard();
        };
        paste(b, "one");  // a single line waits for Enter: not asked
        QCOMPARE(asked, 0);
        paste(b, "rm x\nrm y");
        QCOMPARE(asked, 1);
        QCOMPARE(typed(b), QStringList{"one"});
        paste(a, "p\n");
        QCOMPARE(asked, 1);  // alpha is not in production
        QCOMPARE(typed(a), QStringList{"p\r"});
        // Synced, what is pasted in alpha reaches beta.
        model->setSynced(a->tab(), true);
        paste(a, "q\n");
        QCOMPARE(asked, 2);
        answer = true;
        paste(a, "q\n");
        QCOMPARE(typed(b), QStringList{"oneq\r"});
    }

    void theReasonOfAFailedConnectionIsNotCut() {
        QWidget window;
        Actions actions(model, &window);
        ConsoleView console(model, &actions, "h1");
        Session *s = model->openSession("h1");
        QTRY_VERIFY(connected(s));
        for (const QSize &size : {QSize(1200, 700), QSize(330, 500)}) {
            console.resize(size);
            console.show();
            s->everConnected = false;
            s->state = Session::State::Error;
            s->error = "the server refuses the connection. SSH is not running on that port, or the port is wrong. " + QString("word ").repeated(30);
            emit model->sessionChanged(s);
            QTest::qWait(50);
            QLabel *why = nullptr;
            for (QLabel *l : console.findChildren<QLabel *>("why"))
                if (l->isVisible()) why = l;
            QVERIFY(why);
            QVERIFY2(why->height() >= why->heightForWidth(why->width()), qPrintable(QString("%1 < %2").arg(why->height()).arg(why->heightForWidth(why->width()))));
            QVERIFY(why->width() <= size.width());
        }
    }

    void savedCommandsAreKept() {
        model->setSavedCommands({{"disks", "df -h"}});
        QCOMPARE(asked("prefs.put"), 1);
        model->setSavedCommands({}, false);
        QCOMPARE(asked("prefs.put"), 1);
    }

    void exitInALocalTabClosesIt() {
        Session *l = model->openLocal();
        Session *a = model->openSession("h1");
        QTRY_VERIFY(connected(l) && connected(a));
        type(l, "exit\r");
        QTRY_COMPARE(model->tabs(), QList<Session *>{a});
    }

    /** The tab in view: the console's position and its active session. */
    Session *inView() const {
        if (model->position().item != "console") return nullptr;
        Session *a = model->active().value(model->position().key);
        return a ? a->tab() : nullptr;
    }

    void exitTwiceInTheFirstPartOfAGroupStaysOnTheGroup() {
        // A local tab, then a group of two servers in a new tab, in view.
        Session *l = model->openLocal();
        model->openSplit({"h1", "h2"});
        Session *g = model->tabs().last(), *g2 = g->panes().last();
        QTRY_VERIFY(connected(l) && connected(g) && connected(g2));
        QCOMPARE(inView(), g);
        // exit in the first part: a local shell takes its place, the group stays in view.
        type(g, "exit\r");
        QTRY_COMPARE(parts(inView()), (QStringList{"local:CONNECTED", "h2:CONNECTED"}));
        Session *shell = inView()->panes().first();
        // exit in that shell: the other part of the group is left, still in view, not the first local tab.
        type(shell, "exit\r");
        QTRY_VERIFY(!model->sessions().contains(shell));
        QCOMPARE(inView(), g2);
        QCOMPARE(model->tabs(), (QList<Session *>{l, g2}));
    }

    void closingAPartLeavesItsTabInView() {
        Session *l = model->openLocal();
        Session *a = model->openSession("h1");
        Session *a2 = model->split(a, true, Host::LOCAL);
        QTRY_VERIFY(connected(l) && connected(a2));
        model->closePane(a);
        QCOMPARE(inView(), a2);
        Session *b = model->split(a2, true, "h2");
        model->closePane(a2);
        QCOMPARE(inView(), b);
    }

    void closingTheFirstPartPassesTheTabOn() {
        Session *a = model->openSession("h1");
        Session *b = model->openSession("h2");
        Session *a2 = model->split(a, true, "h2");
        Session *a3 = model->split(a2, false);
        QTRY_VERIFY(connected(a3));
        model->setSynced(a, true);
        model->closePane(a);
        // The heir is the first of the other parts, in the tab's place in the row, and keeps the rest.
        QCOMPARE(model->tabs(), (QList<Session *>{a2, b}));
        QCOMPARE(a2->owner(), nullptr);
        QCOMPARE(a3->owner(), a2);
        QCOMPARE(a2->panes(), (QList<Session *>{a2, a3}));
        QVERIFY(a2->synced);
        QVERIFY(!model->active().contains("h1"));
        QCOMPARE(model->active().value("h2"), b);
    }

    void closingTheLastButOnePartUnsyncs() {
        Session *a = model->openSession("h1");
        Session *a2 = model->split(a, true);
        QTRY_VERIFY(connected(a2));
        model->setSynced(a, true);
        model->closePane(a2);
        QVERIFY(!a->synced);
        QVERIFY(!a->layout());
        QCOMPARE(a->panes(), QList<Session *>{a});
    }

    void closingATabClosesAllItsParts() {
        Session *a = model->openSession("h1");
        Session *a2 = model->split(a, true, "h2");
        Session *b = model->openSession("h2");
        QTRY_VERIFY(connected(a2) && connected(b));
        QString first = a->backend, second = a2->backend;
        model->closeSession(a2);
        QCOMPARE(model->sessions(), QList<Session *>{b});
        QCOMPARE(model->active().value("h2"), b);
        QStringList closed;
        for (const QJsonValue &v : ask("fake.log").toArray())
            if (v["op"] == "session.close") closed << v["session"].toString();
        QCOMPARE(closed, (QStringList{first, second}));
    }

    void syncedTabsTypeInEveryPart() {
        Session *a = model->openSession("h1");
        Session *a2 = model->split(a, true);
        QTRY_VERIFY(connected(a) && connected(a2));
        emit a2->view->input("x");
        QTRY_COMPARE(inputsTo(), QStringList{a2->backend});
        model->setSynced(a, true);
        emit a2->view->input("y");
        QTRY_COMPARE(inputsTo(), (QStringList{a2->backend, a->backend, a2->backend}));
    }

    void showOrOpenReusesALiveTab() {
        Session *a = model->openSession("h1");
        QTRY_VERIFY(connected(a));
        model->openSession("h2");
        QCOMPARE(model->showOrOpen("h1"), a);
        QCOMPARE(model->tabs().size(), 2);
        model->disconnectHost("h1");
        QTRY_VERIFY(a->state == Session::State::Closed);
        // Disconnected by hand: no local shell takes its place, and the next click opens a new one.
        QCOMPARE(tabHosts(), (QStringList{"h1", "h2"}));
        Session *again = model->showOrOpen("h1");
        QVERIFY(again != a);
        QCOMPARE(model->tabs().size(), 3);
    }

    void aRetryTakesThePlaceOfTheFailedPart() {
        Session *a = model->openSession("h1");
        Session *a2 = model->split(a, true, "h2");
        QTRY_VERIFY(connected(a2));
        Session *fresh = model->retry(a2);
        QVERIFY(fresh && fresh != a2);
        QCOMPARE(a->panes(), (QList<Session *>{a, fresh}));
        QCOMPARE(fresh->hostId, QString("h2"));
    }

    // ── The backend gone ──

    void aRequestWaitingWhenTheBackendEndsGetsAnError() {
        qputenv("LEMURI_CORE", "/bin/true");
        Backend gone;
        gone.start();
        QString error = "none";
        gone.request("hosts", {}, [&](const QJsonValue &, const QString &e) { error = e; });
        // "exit code 0", or the write error that can come first when the process is already gone (under ASan, often).
        QTRY_VERIFY(error != "none" && !error.isEmpty());
        // After it has gone: an error too, never a request left waiting.
        QString later = "none";
        gone.request("hosts", {}, [&](const QJsonValue &, const QString &e) { later = e; });
        QTRY_VERIFY(later != "none" && !later.isEmpty());
    }

    void aBackendThatCannotStartFailsItsRequests() {
        qputenv("LEMURI_CORE", "/nonexistent/lemuri-core");
        Backend missing;
        QSignalSpy failed(&missing, &Backend::failed);
        missing.start();
        QString error = "none";
        missing.request("hosts", {}, [&](const QJsonValue &, const QString &e) { error = e; });
        QTRY_VERIFY(error != "none" && !error.isEmpty());
        QCOMPARE(failed.size(), 1);
    }
};

QTEST_MAIN(ModelTest)
#include "ModelTest.moc"
