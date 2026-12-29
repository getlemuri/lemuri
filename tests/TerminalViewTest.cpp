// The terminal's reading of the shell (prompt, ls output, names under the mouse) and its hidden command.
#include "terminal/TerminalView.h"
#include "app/tools/Texts.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>

#include <QSignalSpy>
#include <QtTest>

/** Takes the addresses the app asks the desktop to open, instead of a browser. */
class Opened : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl &u) { urls << u; }
};

class TerminalViewTest : public QObject {
    Q_OBJECT

    using Hit = TerminalView::NameHit;
    using Point = TerminalView::Point;

    /** A terminal with these lines on it (\n between them); the cursor stays at the end of the last one. */
    static TerminalView *with(const QStringList &lines) {
        auto *t = new TerminalView;
        // As a user who turned the setting on: the tests of what is typed need it.
        t->setTypesCommands(true);
        t->resize(800, 400);
        t->write(lines.join("\r\n"));
        return t;
    }

    static QString nameAt(TerminalView *t, int line, int col) { return t->nameAt(Point{line, col}).name; }

private slots:
    void promptsOfTheUsualShells() {
        for (const QString &prompt : {"anna@pc:~$ ", "root@srv:/etc# ", "[root@fedora ~]# ", "anna@Mac ~ % ", "u@h-1.lan:~/a b$ "}) {
            std::unique_ptr<TerminalView> t(with({prompt}));
            QVERIFY2(t->shellReady(), qPrintable(prompt));
        }
    }

    void textFillsItsCellsExactly() {
        TerminalView t;
        for (bool bold : {false, true}) {
            QFont f = t.font;
            f.setBold(bold);
            QCOMPARE(qRound(QFontMetricsF(f).horizontalAdvance(QString(80, 'a'))), 80 * t.cellW);
        }
    }

    void aColouredPromptIsStillAPrompt() {
        std::unique_ptr<TerminalView> t(with({"\x1b[01;32manna@pc\x1b[00m:\x1b[01;34m~\x1b[00m$ "}));
        QCOMPARE(t->lineText(0).trimmed(), QString("anna@pc:~$"));
        QVERIFY(t->shellReady());
    }

    void notReadyWithACommandTypedOrAFullScreenProgram() {
        std::unique_ptr<TerminalView> t(with({"anna@pc:~$ cat x"}));
        QVERIFY(!t->shellReady());
        std::unique_ptr<TerminalView> python(with({">>> "}));
        QVERIFY(!python->shellReady());
        std::unique_ptr<TerminalView> vim(with({"anna@pc:~$ "}));
        vim->write("\x1b[?1049h");
        QVERIFY(!vim->shellReady());
    }

    void namesOfAPlainLs() {
        std::unique_ptr<TerminalView> t(with({"anna@pc:~$ ls", "Documents  'my file'  notes.txt  bin/  run*", "anna@pc:~$ "}));
        QCOMPARE(nameAt(t.get(), 1, 0), QString("Documents"));
        QCOMPARE(nameAt(t.get(), 1, 8), QString("Documents"));
        QCOMPARE(nameAt(t.get(), 1, 14), QString("my file"));
        QCOMPARE(nameAt(t.get(), 1, 23), QString("notes.txt"));
        QCOMPARE(nameAt(t.get(), 1, 34), QString("bin"));
        QCOMPARE(nameAt(t.get(), 1, 40), QString("run"));
        QCOMPARE(nameAt(t.get(), 1, 10), QString());  // between two names
        QCOMPARE(t->nameAt(Point{1, 0}).command, QString("ls"));
        QVERIFY(t->shellReady(1));
    }

    void namesOfAnLsL() {
        std::unique_ptr<TerminalView> t(with({"root@srv:/# ls -la /", "total 64",
                "lrwxrwxrwx   1 root root     7 Apr 22  2024 bin -> usr/bin",
                "drwxr-xr-x  20 root root  4096 Nov 20 10:00 etc",
                "-rw-r--r--.  1 root root 1,234 Nov 20 10:00 a file.txt", "root@srv:/# "}));
        QCOMPARE(nameAt(t.get(), 1, 2), QString());
        QCOMPARE(nameAt(t.get(), 2, 45), QString("bin"));
        QCOMPARE(nameAt(t.get(), 2, 53), QString());  // the target of the link
        QCOMPARE(nameAt(t.get(), 3, 46), QString("etc"));
        QCOMPARE(nameAt(t.get(), 3, 0), QString());  // the permissions
        QCOMPARE(nameAt(t.get(), 4, 48), QString("a file.txt"));
        QCOMPARE(TerminalView::lsFolder(t->nameAt(Point{3, 46}).command), QString("/"));
    }

    void onlyTheOutputOfAnLs() {
        std::unique_ptr<TerminalView> t(with({"anna@pc:~$ cat list", "Documents notes.txt", "anna@pc:~$ cd x && ls", "a b", "anna@pc:~/x$ "}));
        QCOMPARE(nameAt(t.get(), 1, 0), QString());
        QCOMPARE(nameAt(t.get(), 3, 0), QString("a"));
        QCOMPARE(t->nameAt(Point{3, 0}).command, QString("cd x && ls"));
    }

    void anOlderLsCountsOnlyAtTheSamePrompt() {
        std::unique_ptr<TerminalView> t(with({"anna@pc:~$ ls", "a b", "anna@pc:~$ date", "Thu Nov 20", "anna@pc:~$ cd /tmp", "anna@pc:/tmp$ "}));
        QVERIFY(t->shellReady());
        QVERIFY(!t->shellReady(1));  // listed in ~, the shell is now in /tmp
        std::unique_ptr<TerminalView> same(with({"anna@pc:~$ ls", "a b", "anna@pc:~$ date", "Thu Nov 20", "anna@pc:~$ "}));
        QVERIFY(same->shellReady(1));
    }

    void theFolderAnLsListed() {
        QCOMPARE(TerminalView::lsFolder("ls"), QString());
        QCOMPARE(TerminalView::lsFolder("ls -la /etc"), QString("/etc"));
        QCOMPARE(TerminalView::lsFolder("cd /var && ls log"), QString("log"));
        QCOMPARE(TerminalView::lsFolder("ls 'my dir'"), QString("my dir"));
        QCOMPARE(TerminalView::lsFolder("ls a b"), QString());
    }

    void offUntilTheUserTurnsItOn() {
        TerminalView t;
        QVERIFY(!t.typesCommandsOn());
    }

    void theHiddenCommandReadsTheFolderAndLeavesNoTrace() {
        std::unique_ptr<TerminalView> t(with({"anna@pc:~$ "}));
        QSignalSpy typed(t.get(), &TerminalView::command);
        QString folder = "none";
        t->currentFolder([&](const QString &f) { folder = f; });
        QCOMPARE(typed.size(), 1);
        QVERIFY(typed[0][0].toByteArray().startsWith(" printf"));
        // The shell echoes the command, then prints the marks and a new prompt.
        t->write(" printf '\\033]777;lemuri\\007'; printf ...\r\n");
        t->write("\x1b]777;lemuri\x07\x1b]777;lemuri-pwd;/home/anna\x07");
        t->write("anna@pc:~$ ");
        QTRY_COMPARE(folder, QString("/home/anna"));
        QCOMPARE(t->lineText(0).trimmed(), QString("anna@pc:~$"));
        QCOMPARE(t->lineText(1).trimmed(), QString());
        QVERIFY(t->shellReady());
    }

    void theFolderAShellAnnouncesIsUsedWithoutTypingAnything() {
        QCOMPARE(TerminalView::announcedFolder("x\x1b]7;file://pc/home/anna/my%20dir\x07y"), QString("/home/anna/my dir"));
        QCOMPARE(TerminalView::announcedFolder("\x1b]7;file:///tmp\x1b\\"), QString("/tmp"));
        QVERIFY(TerminalView::announcedFolder("\x1b]7;file://pc/half").isNull());
        std::unique_ptr<TerminalView> t(with({}));
        t->setTypesCommands(false);
        QSignalSpy typed(t.get(), &TerminalView::command);
        // Cut in two, then the prompt.
        t->write("\x1b]7;file://pc/srv/");
        t->write("app\x07" "anna@pc:/srv/app$ ");
        QString folder = "none";
        t->currentFolder([&](const QString &f) { folder = f; });
        QTRY_COMPARE(folder, QString("/srv/app"));
        QCOMPARE(typed.size(), 0);
        // A command run (here: ssh elsewhere): not known any more until announced again.
        emit t->input("ssh other\r");
        t->write("\r\nroot@other:~# ");
        folder = "none";
        t->currentFolder([&](const QString &f) { folder = f; });
        QTRY_COMPARE(folder, QString());
    }

    void noHiddenCommandWhenTheShellIsBusyOrTheSettingIsOff() {
        std::unique_ptr<TerminalView> busy(with({"anna@pc:~$ top"}));
        QString folder = "none";
        busy->currentFolder([&](const QString &f) { folder = f; });
        QCOMPARE(folder, QString());
        std::unique_ptr<TerminalView> off(with({"anna@pc:~$ "}));
        off->setTypesCommands(false);
        QSignalSpy typed(off.get(), &TerminalView::command);
        QVERIFY(!off->typeCommand("ls"));
        off->setTypesCommands(true);
        QVERIFY(off->typeCommand("ls"));
        QCOMPARE(typed.size(), 1);
        QCOMPARE(typed[0][0].toByteArray(), QByteArray(" ls\r"));
    }

    void keysBecomeTheBytesOfATerminal() {
        std::unique_ptr<TerminalView> t(with({"anna@pc:~$ "}));
        QSignalSpy sent(t.get(), &TerminalView::input);
        QTest::keyClick(t.get(), Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(t.get(), Qt::Key_Up);
        QTest::keyClick(t.get(), Qt::Key_A);
        QTest::keyClick(t.get(), Qt::Key_Return);
        QByteArray all;
        for (const auto &s : sent) all += s[0].toByteArray();
        QCOMPARE(all, QByteArray("\x03\x1b[Aa\r"));
    }

    /** What the terminal sent to its own shell only (command()) while `act` ran, and whether anything went to input(). */
    static QByteArray toShell(TerminalView *t, const std::function<void()> &act, bool *toAll = nullptr) {
        QSignalSpy own(t, &TerminalView::command), all(t, &TerminalView::input);
        act();
        QByteArray out;
        for (const auto &s : own) out += s[0].toByteArray();
        if (toAll) *toAll = !all.isEmpty();
        return out;
    }

    static void wheel(TerminalView *t, QPoint at, int delta, Qt::KeyboardModifiers m = Qt::NoModifier) {
        QWheelEvent e(at, t->mapToGlobal(at), QPoint(), QPoint(0, delta), Qt::NoButton, m, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(t, &e);
    }

    void clicksGoToAProgramThatAskedForTheMouse() {
        std::unique_ptr<TerminalView> t(with({"htop"}));
        // Clicks only (1000), reported as SGR (1006): button;column;row, M pressed, m released, counted from 1.
        t->write("\x1b[?1000h\x1b[?1006h");
        QPoint cell = t->pixelOf(1, 2);
        bool toAll = false;
        QCOMPARE(toShell(t.get(), [&] { QTest::mouseClick(t.get(), Qt::LeftButton, Qt::NoModifier, cell); }, &toAll),
                 QByteArray("\x1b[<0;3;2M\x1b[<0;3;2m"));
        QVERIFY(!toAll);  // a synced tab does not send it to its other parts
        QVERIFY(!t->hasSelection());
        // The right button too, and no menu.
        QSignalSpy menu(t.get(), &TerminalView::menuRequested);
        QCOMPARE(toShell(t.get(), [&] {
                     QTest::mousePress(t.get(), Qt::RightButton, Qt::NoModifier, cell);
                     QContextMenuEvent c(QContextMenuEvent::Mouse, cell, t->mapToGlobal(cell));
                     QCoreApplication::sendEvent(t.get(), &c);
                     QTest::mouseRelease(t.get(), Qt::RightButton, Qt::NoModifier, cell);
                 }),
                 QByteArray("\x1b[<2;3;2M\x1b[<2;3;2m"));
        QVERIFY(menu.isEmpty());
        // Moves are not asked for: nothing.
        QCOMPARE(toShell(t.get(), [&] { QTest::mouseMove(t.get(), t->pixelOf(3, 5)); }), QByteArray());
    }

    void dragsGoToAProgramThatAskedForThem() {
        std::unique_ptr<TerminalView> t(with({"tmux"}));
        t->write("\x1b[?1002h\x1b[?1006h");
        QByteArray sent = toShell(t.get(), [&] {
            QTest::mousePress(t.get(), Qt::LeftButton, Qt::NoModifier, t->pixelOf(0, 0));
            QMouseEvent move(QEvent::MouseMove, t->pixelOf(0, 4), t->mapToGlobal(t->pixelOf(0, 4)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(t.get(), &move);
            QTest::mouseRelease(t.get(), Qt::LeftButton, Qt::NoModifier, t->pixelOf(0, 4));
        });
        QCOMPARE(sent, QByteArray("\x1b[<0;1;1M\x1b[<32;5;1M\x1b[<0;5;1m"));
    }

    void withShiftTheMouseStaysLemuris() {
        std::unique_ptr<TerminalView> t(with({"some text here"}));
        t->write("\x1b[?1000h\x1b[?1006h");
        QByteArray sent = toShell(t.get(), [&] {
            QTest::mousePress(t.get(), Qt::LeftButton, Qt::ShiftModifier, t->pixelOf(0, 0));
            QMouseEvent move(QEvent::MouseMove, t->pixelOf(0, 4), t->mapToGlobal(t->pixelOf(0, 4)), Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
            QCoreApplication::sendEvent(t.get(), &move);
            QTest::mouseRelease(t.get(), Qt::LeftButton, Qt::ShiftModifier, t->pixelOf(0, 4));
        });
        QCOMPARE(sent, QByteArray());
        QVERIFY(t->hasSelection());
        // Without a program asking, a plain click selects as before.
        std::unique_ptr<TerminalView> plain(with({"some text here"}));
        QCOMPARE(toShell(plain.get(), [&] { QTest::mouseClick(plain.get(), Qt::LeftButton, Qt::NoModifier, plain->pixelOf(0, 1)); }), QByteArray());
    }

    void theWheelGoesToTheProgram() {
        // Asked for the mouse: buttons 4 (up) and 5 (down), one per notch, a touchpad's little turns added up.
        std::unique_ptr<TerminalView> t(with({"htop"}));
        t->write("\x1b[?1000h\x1b[?1006h");
        QPoint at = t->pixelOf(2, 1);
        QCOMPARE(toShell(t.get(), [&] { wheel(t.get(), at, 120); }), QByteArray("\x1b[<64;2;3M"));
        QCOMPARE(toShell(t.get(), [&] { wheel(t.get(), at, -240); }), QByteArray("\x1b[<65;2;3M\x1b[<65;2;3M"));
        QCOMPARE(toShell(t.get(), [&] { wheel(t.get(), at, 60); }), QByteArray());
        QCOMPARE(toShell(t.get(), [&] { wheel(t.get(), at, 60); }), QByteArray("\x1b[<64;2;3M"));
        // On the alternate screen without the mouse (less, man): three arrows a notch, as the program's keys ask.
        std::unique_ptr<TerminalView> less(with({"anna@pc:~$ less log"}));
        less->write("\x1b[?1049h");
        QCOMPARE(toShell(less.get(), [&] { wheel(less.get(), at, -120); }), QByteArray("\x1b[B\x1b[B\x1b[B"));
        less->write("\x1b[?1h");  // application cursor keys
        QCOMPARE(toShell(less.get(), [&] { wheel(less.get(), at, 120); }), QByteArray("\x1bOA\x1bOA\x1bOA"));
        // On the plain screen: the scrollback, nothing to the shell.
        QStringList lines;
        for (int i = 0; i < 100; i++) lines << QString::number(i);
        std::unique_ptr<TerminalView> shell(with(lines));
        QCOMPARE(toShell(shell.get(), [&] { wheel(shell.get(), at, 120); }), QByteArray());
        QVERIFY(shell->scrolled > 0);
    }

    static QList<int> lines(TerminalView *t) {
        QList<int> out;
        for (const auto &m : t->matches) out << m.line;
        return out;
    }

    void theSearchFindsInTheScrollbackAndGoesUpWithEnter() {
        QStringList all;
        for (int i = 0; i < 100; i++) all << (i % 30 == 5 ? QString("error at %1").arg(i) : QString("ok %1").arg(i));
        std::unique_ptr<TerminalView> t(with(all));
        t->show();
        QTest::keyClick(t.get(), Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(t->searching());
        QTest::keyClicks(t->searchField, "ERROR");
        // Not minding case, every line: 5, 35, 65, 95; the newest one in view is the current.
        QCOMPARE(lines(t.get()), (QList<int>{5, 35, 65, 95}));
        QCOMPARE(t->current, 3);
        QCOMPARE(t->matches[3].from, 0);
        QCOMPARE(t->matches[3].to, 5);
        QCOMPARE(t->matchAt(95, 2), 2);
        QCOMPARE(t->matchAt(65, 2), 1);
        QCOMPARE(t->matchAt(95, 6), 0);
        // Enter goes up, scrolling the view to it; Shift+Enter back down; round from the top to the bottom.
        QTest::keyClick(t->searchField, Qt::Key_Return);
        QCOMPARE(t->current, 2);
        QTest::keyClick(t->searchField, Qt::Key_Return);
        QTest::keyClick(t->searchField, Qt::Key_Return);
        QCOMPARE(t->current, 0);
        QVERIFY(t->firstShownLine() <= 5 && 5 < t->firstShownLine() + t->rows);
        QTest::keyClick(t->searchField, Qt::Key_Return);
        QCOMPARE(t->current, 3);
        QTest::keyClick(t->searchField, Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(t->current, 0);
        QCOMPARE(t->searchCount->text(), QString("1/4"));
        // Minding case: none.
        t->matchCase->setChecked(true);
        QVERIFY(t->matches.empty());
        QCOMPARE(t->searchCount->text(), T("terminal.search.none"));
        // Esc closes it: no matches lit, the keys back to the terminal, the view at the bottom.
        QTest::keyClick(t->searchField, Qt::Key_Escape);
        QVERIFY(!t->searching());
        QVERIFY(t->matches.empty());
        QCOMPARE(t->scrolled, 0);
        // The lens opens it and, open, closes it.
        t->toggleSearch();
        QVERIFY(t->searching());
        t->toggleSearch();
        QVERIFY(!t->searching());
    }

    void theSearchTakesARegexAndWideCharacters() {
        std::unique_ptr<TerminalView> t(with({"port 22 and port 8080", "\u4e2d\u6587 port 443"}));
        t->openSearch();
        t->useRegex->setChecked(true);
        t->searchField->setText("port \\d+");
        QCOMPARE(lines(t.get()), (QList<int>{0, 0, 1}));
        QCOMPARE(t->matches[1].from, 12);
        QCOMPARE(t->matches[1].to, 21);
        // After two characters two cells wide each: column 5.
        QCOMPARE(t->matches[2].from, 5);
        QCOMPARE(t->matches[2].to, 13);
        t->searchField->setText("port (");
        QVERIFY(t->matches.empty());
        QCOMPARE(t->searchCount->text(), T("terminal.search.invalid"));
    }

    void aSelectionIsWhatTheSearchLooksFor() {
        std::unique_ptr<TerminalView> t(with({"anna@pc:~$ systemctl status nginx", "nginx.service - A web server"}));
        t->selStart = {0, 28};
        t->selEnd = {0, 33};
        t->openSearch();
        QCOMPARE(t->searchField->text(), QString("nginx"));
        QCOMPARE(t->matches.size(), size_t(2));
    }

    void newOutputKeepsTheCurrentMatch() {
        std::unique_ptr<TerminalView> t(with({"a x", "b x", "c"}));
        t->openSearch();
        t->searchField->setText("x");
        QTest::keyClick(t->searchField, Qt::Key_Return);
        QCOMPARE(t->current, 0);
        t->write("\r\nd x");
        t->search(true);
        QCOMPARE(t->matches.size(), size_t(3));
        QCOMPARE(t->current, 0);
    }

    void theViewStaysWhereItIsReadWhileOutputComes() {
        QStringList lines;
        for (int i = 0; i < 300; i++) lines << "line " + QString::number(i);
        std::unique_ptr<TerminalView> t(with(lines));
        t->scrolled = 200;
        const QString first = t->lineText(t->firstShownLine());
        QVERIFY(t->bottomRect().isEmpty());
        t->write("\r\nnew\r\nnewer\r\nnewest");
        QCOMPARE(t->scrolled, 203);
        QCOMPARE(t->lineText(t->firstShownLine()), first);
        // The button over the terminal goes back to the bottom, and stays away until there is more to see.
        QVERIFY(!t->bottomRect().isEmpty());
        QTest::mouseClick(t.get(), Qt::LeftButton, {}, t->bottomRect().center());
        QCOMPARE(t->scrolled, 0);
        t->grab();
        t->scrolled = 10;
        QVERIFY(t->bottomRect().isEmpty());
        // A key typed goes back too; so does a full screen program.
        QTest::keyClick(t.get(), Qt::Key_A);
        QCOMPARE(t->scrolled, 0);
        t->scrolled = 10;
        t->write("\x1b[?1049h");
        QCOMPARE(t->scrolled, 0);
        // At the bottom, the output is followed.
        t->write("\x1b[?1049l\r\nlast");
        QCOMPARE(t->scrolled, 0);
    }

    void linesLeavingAFullScrollbackMoveNothingInView() {
        TerminalView::setScrollback(TerminalView::MIN_SCROLLBACK);
        QStringList lines;
        for (int i = 0; i < TerminalView::MIN_SCROLLBACK + 100; i++) lines << "line " + QString::number(i);
        std::unique_ptr<TerminalView> t(with(lines));
        t->scrolled = 300;
        const int at = t->firstShownLine();
        const QString first = t->lineText(at);
        t->selStart = {at, 0};
        t->selEnd = {at, 9};
        const QString selected = t->textBetween(t->selStart, t->selEnd);
        t->openSearch();
        t->searchField->setText(first.trimmed());
        QCOMPARE(int(t->matches.size()), 1);
        const int view = t->scrolled;
        const QString shown = t->lineText(t->firstShownLine());
        for (int i = 0; i < 20; i++) {
            t->write("\r\nmore");
            QCOMPARE(t->scrolled, view + i + 1);
            QCOMPARE(t->lineText(t->firstShownLine()), shown);
            QCOMPARE(t->textBetween(t->selStart, t->selEnd), selected);
            QCOMPARE(t->lineText(t->matches[0].line), first);
        }
        // Read until its lines are dropped: the oldest ones left, nothing outside the scrollback.
        for (int i = 0; i < TerminalView::MIN_SCROLLBACK + 50; i++) t->write("\r\nflood");
        QCOMPARE(t->scrolled, int(t->scrollback.size()));
        QCOMPARE(t->current, -1);
        QVERIFY(!t->hasSelection());
        t->grab();
        TerminalView::setScrollback(TerminalView::DEFAULT_SCROLLBACK);
    }

    void whatAnInputMethodMakesGoesToTheShell() {
        std::unique_ptr<TerminalView> t(with({"anna@pc:~$ "}));
        QByteArray sent;
        connect(t.get(), &TerminalView::input, t.get(), [&](const QByteArray &b) { sent += b; });
        QInputMethodEvent making("ni", {});
        QCoreApplication::sendEvent(t.get(), &making);
        QCOMPARE(t->composing, QString("ni"));
        QVERIFY(sent.isEmpty());
        t->grab();
        QInputMethodEvent done;
        done.setCommitString(QString::fromUtf8("你ñ😀\x1b"));
        QCoreApplication::sendEvent(t.get(), &done);
        QCOMPARE(sent, QByteArray("你ñ😀"));  // no control characters
        QVERIFY(t->composing.isEmpty());
        QCOMPARE(t->inputMethodQuery(Qt::ImCursorRectangle).toRect(), t->cursorRect());
    }

    void theProgramChoosesTheCursorsShape() {
        std::unique_ptr<TerminalView> t(with({"vim"}));
        QCOMPARE(t->cursorShape, int(VTERM_PROP_CURSORSHAPE_BLOCK));
        t->write("\x1b[6 q");  // insert mode: a bar
        QCOMPARE(t->cursorShape, int(VTERM_PROP_CURSORSHAPE_BAR_LEFT));
        QVERIFY(!t->grab().isNull());
        t->write("\x1b[4 q");
        QCOMPARE(t->cursorShape, int(VTERM_PROP_CURSORSHAPE_UNDERLINE));
        QVERIFY(!t->grab().isNull());
        t->write("\x1b[2 q");
        QCOMPARE(t->cursorShape, int(VTERM_PROP_CURSORSHAPE_BLOCK));
    }

    void struckOutTextIsDrawnStruckOut() {
        // The same letters, plain and struck out: the second has a line through the middle of its cells.
        std::unique_ptr<TerminalView> t(with({"MMMM \x1b[9mMMMM\x1b[29m"}));
        QImage shot = t->grab().toImage();
        int y = t->pixelOf(0, 0).y();
        auto lit = [&](int col) {
            int n = 0;
            for (int x = t->pixelOf(0, col).x() - t->cellW / 2; x < t->pixelOf(0, col).x() + t->cellW / 2; x++)
                for (int dy = -2; dy <= 2; dy++) n += qGray(shot.pixel(x, y + dy)) > 100;
            return n;
        };
        int plain = lit(0) + lit(1) + lit(2) + lit(3), struck = lit(5) + lit(6) + lit(7) + lit(8);
        QVERIFY2(struck > plain, qPrintable(QString("%1 vs %2").arg(struck).arg(plain)));
    }

    void aThirdClickTakesTheWholeLine() {
        std::unique_ptr<TerminalView> t(with({"first line", "systemctl restart nginx.service", "last"}));
        QPoint at = t->pixelOf(1, 12);
        QTest::mouseDClick(t.get(), Qt::LeftButton, Qt::NoModifier, at);
        QCOMPARE(t->textBetween(t->selStart, t->selEnd), QString("restart"));
        QTest::mouseClick(t.get(), Qt::LeftButton, Qt::NoModifier, at);
        QCOMPARE(t->textBetween(t->selStart, t->selEnd), QString("systemctl restart nginx.service"));
        // Later, a click is a click again.
        t->lastDouble.invalidate();
        QTest::mouseClick(t.get(), Qt::LeftButton, Qt::NoModifier, at);
        QVERIFY(!t->hasSelection());
    }

    static QString linkAt(TerminalView *t, int line, int col) { return t->linkAt(Point{line, col}).url; }

    void addressesInTheTextAreLinks() {
        std::unique_ptr<TerminalView> t(with({"see https://example.org/a_(b) now.", "(docs: https://x.org/a/b?c=1).", "ftp://f.org and www.no.org"}));
        QCOMPARE(linkAt(t.get(), 0, 4), QString("https://example.org/a_(b)"));
        QCOMPARE(linkAt(t.get(), 0, 28), QString("https://example.org/a_(b)"));
        QCOMPARE(linkAt(t.get(), 0, 30), QString());
        QCOMPARE(linkAt(t.get(), 1, 10), QString("https://x.org/a/b?c=1"));
        QCOMPARE(linkAt(t.get(), 1, 28), QString());  // the bracket after it
        QCOMPARE(linkAt(t.get(), 2, 0), QString("ftp://f.org"));
        QCOMPARE(linkAt(t.get(), 2, 20), QString());  // no scheme, no link
    }

    void linksAProgramMarksWithOsc8() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("libvterm 0.1 does not hand over the OSC it does not know");
#endif
        std::unique_ptr<TerminalView> t(with({""}));
        t->write("\x1b]8;;https://lemuri.dev/doc\x1b\\click here\x1b]8;;\x1b\\ and \x1b]8;id=1;https://b.org\aB\x1b]8;;\a");
        QCOMPARE(linkAt(t.get(), 0, 0), QString("https://lemuri.dev/doc"));
        QCOMPARE(linkAt(t.get(), 0, 9), QString("https://lemuri.dev/doc"));
        QCOMPARE(linkAt(t.get(), 0, 10), QString());
        QCOMPARE(linkAt(t.get(), 0, 15), QString("https://b.org"));
        // Still there once the line has gone up into the scrollback.
        for (int i = 0; i < 60; i++) t->write("\r\nmore");
        int line = int(t->scrollback.size()) + t->rows - 61;
        QCOMPARE(linkAt(t.get(), line, 3), QString("https://lemuri.dev/doc"));
        // Written over (a cleared screen, other text there): no link any more.
        std::unique_ptr<TerminalView> u(with({""}));
        u->write("\x1b]8;;https://a.org\x1b\\abc\x1b]8;;\x1b\\\r\x1b[2Kxyz");
        QCOMPARE(linkAt(u.get(), 0, 1), QString());
    }

    void aLinkUnderTheMouseIsReadyAtOnce() {
        std::unique_ptr<TerminalView> t(with({"go to https://example.org now"}));
        t->hoverLink(t->pixelOf(0, 10), Qt::NoModifier);
        QCOMPARE(t->linkHover.url, QString("https://example.org"));
        QVERIFY(t->linkReady);
        QCOMPARE(t->QWidget::cursor().shape(), Qt::PointingHandCursor);
        // With Shift the mouse selects: no hand.
        t->hoverLink(t->pixelOf(0, 10), Qt::ShiftModifier);
        QVERIFY(!t->linkReady);
        // A program that takes the mouse: underlined, but ready only with Ctrl.
        t->write("\x1b[?1000h");
        t->hoverLink(t->pixelOf(0, 10), Qt::NoModifier);
        QVERIFY(!t->linkReady);
        QCOMPARE(t->QWidget::cursor().shape(), Qt::ArrowCursor);
        t->hoverLink(t->pixelOf(0, 10), Qt::ControlModifier);
        QVERIFY(t->linkReady);
        // Off the link: nothing underlined.
        t->hoverLink(t->pixelOf(0, 1), Qt::NoModifier);
        QVERIFY(t->linkHover.url.isEmpty());
    }

    void aClickOpensOnlyWebAddresses() {
        Opened opened;
        QDesktopServices::setUrlHandler("https", &opened, "open");
        QDesktopServices::setUrlHandler("file", &opened, "open");
        std::unique_ptr<TerminalView> t(with({"go to https://example.org now"}));
        t->write("\r\n\x1b]8;;file:///etc/passwd\x1b\\secret\x1b]8;;\x1b\\");
        // A drag from the link selects, it does not open.
        QTest::mousePress(t.get(), Qt::LeftButton, Qt::NoModifier, t->pixelOf(0, 8));
        QMouseEvent move(QEvent::MouseMove, QPointF(t->pixelOf(0, 14)), t->mapToGlobal(QPointF(t->pixelOf(0, 14))), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(t.get(), &move);
        QTest::mouseRelease(t.get(), Qt::LeftButton, Qt::NoModifier, t->pixelOf(0, 14));
        QVERIFY(opened.urls.isEmpty());
        QVERIFY(t->hasSelection());
        // A plain click opens it; so does Ctrl+click.
        QTest::mouseClick(t.get(), Qt::LeftButton, Qt::NoModifier, t->pixelOf(0, 8));
        QCOMPARE(opened.urls, (QList<QUrl>{QUrl("https://example.org")}));
        QTest::mouseClick(t.get(), Qt::LeftButton, Qt::ControlModifier, t->pixelOf(0, 8));
        QCOMPARE(opened.urls.size(), 2);
        // Shift+click selects.
        QTest::mouseClick(t.get(), Qt::LeftButton, Qt::ShiftModifier, t->pixelOf(0, 8));
        QCOMPARE(opened.urls.size(), 2);
        opened.urls.removeLast();
        // A file of the server, or anything but a web address: nothing.
        QTest::mouseClick(t.get(), Qt::LeftButton, Qt::ControlModifier, t->pixelOf(1, 2));
        QTest::mouseClick(t.get(), Qt::LeftButton, Qt::NoModifier, t->pixelOf(1, 2));
        QCOMPARE(opened.urls.size(), 1);
        QVERIFY(!TerminalView::opens(QUrl("javascript:alert(1)")));
        QVERIFY(!TerminalView::opens(QUrl("https://")));
        QDesktopServices::unsetUrlHandler("https");
        QDesktopServices::unsetUrlHandler("file");
    }

    void resettingModesLeavesTheTextAndTurnsOffWhatAProgramLeftOn() {
        std::unique_ptr<TerminalView> t(with({"one", "two"}));
        // Not in the alternate screen: the cursor stays where it is.
        t->resetModes();
        QCOMPARE(t->cursor.row, 1);
        // vim with the mouse and a bar cursor, then the connection goes: all of it off, the shell's screen back.
        t->write("\x1b[?1049h\x1b[?1002h\x1b[6 q\x1b[?25lvim");
        QVERIFY(t->altScreen && t->mouseMode && !t->cursorShown);
        t->resetModes();
        QVERIFY(!t->altScreen);
        QCOMPARE(t->mouseMode, 0);
        QVERIFY(t->cursorShown);
        QCOMPARE(t->cursorShape, int(VTERM_PROP_CURSORSHAPE_BLOCK));
        QCOMPARE(t->lineText(int(t->scrollback.size()) + 1).trimmed(), QString("two"));
    }

    void theScrollbackKeepsLinesWithoutTheirBlankEnd() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("with libvterm 0.1 the scrollback keeps the lines whole");
#endif
        std::unique_ptr<TerminalView> t(with({"short", "\x1b[44m    \x1b[0m"}));
        for (int i = 0; i < 40; i++) t->write("\r\nfill");
        QCOMPARE(t->scrollback[0].size(), size_t(5));          // "short", not the whole width
        QCOMPARE(t->scrollback[1].size(), size_t(4));          // a coloured bar is kept
        QCOMPARE(t->lineText(0), QString("short"));
        QVERIFY(t->cellAt(0, 50).chars[0] == 0);               // past what was kept: blank
        // Taller: the lines come back from the scrollback, whole.
        int before = int(t->scrollback.size());
        t->resize(800, 900);
        QResizeEvent grow(t->size(), QSize(800, 400));
        QCoreApplication::sendEvent(t.get(), &grow);
        QVERIFY(int(t->scrollback.size()) < before);
        QVERIFY(t->whereIs("short").x() >= 0);
        QVERIFY(!t->grab().isNull());
    }

    void theScrollbackSettingTrimsAtOnce() {
        QStringList lines;
        for (int i = 0; i < 3000; i++) lines << QString("line %1").arg(i);
        std::unique_ptr<TerminalView> t(with(lines));
        QVERIFY(int(t->scrollback.size()) > 2000);
        t->scrolled = int(t->scrollback.size());
        TerminalView::setScrollback(1000);
        QCOMPARE(int(t->scrollback.size()), 1000);
        QVERIFY(t->scrolled <= 1000);
        QVERIFY(t->lineText(int(t->scrollback.size()) - 1).startsWith("line "));
        TerminalView::setScrollback(5);  // below the least: the least
        QCOMPARE(int(t->scrollback.size()), TerminalView::MIN_SCROLLBACK);
        TerminalView::setScrollback(TerminalView::DEFAULT_SCROLLBACK);
    }

    /** The terminal at this many columns and rows, as when its window changes size. */
    static void size(TerminalView *t, int cols, int rows) {
        t->fit();
        QSize was = t->size(), now(was.width() + (cols - t->cols) * t->cellW, was.height() + (rows - t->rows) * t->cellH);
        t->resize(now);
        QResizeEvent e(now, was);
        QCoreApplication::sendEvent(t, &e);
        QCOMPARE(t->cols, cols);
        QCOMPARE(t->rows, rows);
    }

    /** Every line, scrollback and screen, without the blank rows at the foot. */
    static QStringList all(TerminalView *t) {
        QStringList r;
        for (int i = 0; i < int(t->scrollback.size()) + t->rows; i++) {
            QString l = t->lineText(i);
            while (l.endsWith(' ')) l.chop(1);
            r << l;
        }
        while (!r.isEmpty() && r.last().isEmpty()) r.removeLast();
        return r;
    }

    static QString longText(int n, int from = 0) {
        QString s;
        for (int i = 0; i < n; i++) s += QChar('a' + (from + i) % 26);
        return s;
    }

    void narrowThenWideGivesTheLinesBack() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("libvterm 0.1 does not say which lines go on: they are not broken again");
#endif
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 80, 20);
        QStringList lines;
        for (int i = 0; i < 60; i++) lines << QString("%1 ").arg(i) + longText(i % 3 ? 70 : 150, i);
        lines << "$ ";
        t->write(lines.join("\r\n"));
        QStringList before = all(t.get());
        int row = t->cursor.row;
        for (int w : {79, 40, 13, 31}) size(t.get(), w, 20);
        QVERIFY(all(t.get()).size() > before.size());
        QCOMPARE(all(t.get()).join("").remove(' '), lines.join("").remove(' '));
        QCOMPARE(t->cursor.col, 2);
        QVERIFY(!t->grab().isNull());
        size(t.get(), 80, 20);
        QCOMPARE(all(t.get()), before);
        QCOMPARE(t->cursor.row, row);
        // Wider than ever: the long ones whole on one line. What is typed goes after the prompt.
        size(t.get(), 160, 20);
        t->write("ls");
        lines.last() = "$ ls";
        QCOMPARE(all(t.get()), lines);
        // Shorter and taller too.
        size(t.get(), 60, 3);
        size(t.get(), 160, 30);
        QCOMPARE(all(t.get()), lines);
    }

    void fullLinesOfTheirOwnAreNotJoined() {
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 40, 10);
        QStringList lines{longText(40), longText(40, 3), "", "end"};
        t->write(lines.join("\r\n"));
        size(t.get(), 90, 10);
        QCOMPARE(all(t.get()), lines);
        // A wrapped line half out of the screen, then clear: the prompt does not go on from it.
        size(t.get(), 40, 3);
        t->write("\r\n" + longText(100) + "\x1b[H\x1b[J$ x");
        size(t.get(), 120, 3);
        QVERIFY(all(t.get()).contains("$ x"));
    }

    void afterAClearTheScrollbackStaysAbove() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("libvterm 0.1 does not say which lines go on: they are not broken again");
#endif
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 80, 10);
        for (int i = 0; i < 30; i++) t->write(QString("old %1\r\n").arg(i));
        t->write("\x1b[H\x1b[J$ ");
        size(t.get(), 30, 10);
        size(t.get(), 100, 14);
        QCOMPARE(t->cursor.row, 0);
        QCOMPARE(t->cursor.col, 2);
    }

    void theCursorWaitingAtTheEdgeAndWideCharactersSurvive() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("libvterm 0.1 does not say which lines go on: they are not broken again");
#endif
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 20, 5);
        t->write(longText(20));  // the line is full: the next character goes on the next line
        size(t.get(), 30, 5);
        t->write("XY");
        QCOMPARE(all(t.get()), QStringList{longText(20) + "XY"});
        size(t.get(), 11, 5);
        t->write("Z");
        size(t.get(), 40, 5);
        QCOMPARE(all(t.get()), QStringList{longText(20) + "XYZ"});
        size(t.get(), 23, 5);
        t->write("!");
        size(t.get(), 40, 5);
        QCOMPARE(all(t.get()), QStringList{longText(20) + "XYZ!"});
        // Wide characters are never cut in half.
        t->write("\r\n" + QString::fromUtf8("日本語日本語日本語"));
        for (int w : {5, 7, 2, 9, 40}) size(t.get(), w, 5);
        std::vector<int> colOf;
        QCOMPARE(t->lineColumns(int(t->scrollback.size()) + t->cursor.row, colOf).trimmed(), QString::fromUtf8("日本語日本語日本語"));
    }

    void aLineTallerThanTheScreenDoesNotStopTheApp() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("libvterm 0.1 does not say which lines go on: they are not broken again");
#endif
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 80, 10);
        t->write("$ " + longText(700));
        for (int w : {10, 3, 200, 2, 80}) size(t.get(), w, w % 3 + 1);
        size(t.get(), 80, 10);
        QCOMPARE(all(t.get()).join(""), "$ " + longText(700));
    }

    void underAFullScreenProgramTheShellKeepsItsLines() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("libvterm 0.1 does not say which lines go on: they are not broken again");
#endif
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 80, 10);
        QStringList lines;
        for (int i = 0; i < 25; i++) lines << QString("%1 ").arg(i) + longText(75, i);
        lines << "$ vim";
        t->write(lines.join("\r\n") + "\r\n\x1b[?10");
        t->write("49h\x1b[Hinside vim");
        lines << "$";
        for (int w : {30, 12, 50}) size(t.get(), w, 6);
        QVERIFY(t->whereIs("inside vim").x() >= 0);
        size(t.get(), 100, 12);
        t->write("bye\x1b[?1049l$ ");
        QCOMPARE(all(t.get()), lines);
        // At another size on the way out.
        t->write("\x1b[?1049hvim");
        size(t.get(), 40, 12);
        t->write("\x1b[?1049lx");
        size(t.get(), 100, 12);
        lines.last() = "$ x";
        QCOMPARE(all(t.get()), lines);
    }

    void aSizeInTheMiddleOfASequenceDoesNotBreakIt() {
        for (const QString &seq : {QString("\x1b[1;31m"), QString("\x1b]0;a title\x1b\\"), QString("\x1b(B"), QString("\x1b]0;other\a")})
            for (int cut = 1; cut < seq.size(); cut++) {
                std::unique_ptr<TerminalView> t(with({"one "}));
                t->write(seq.left(cut));
                size(t.get(), 50, 10);
                t->write(seq.mid(cut) + "two");
                QCOMPARE(all(t.get()), QStringList{"one two"});
            }
    }

    void repeatingACharacterNeverFreezes() {
        auto shows = [](const QStringList &pieces, const QString &expected) {
            std::unique_ptr<TerminalView> t(with({}));
            size(t.get(), 10, 4);
            for (const QString &p : pieces) t->write(p);
            std::vector<int> colOf;
            QCOMPARE(t->lineColumns(0, colOf).trimmed(), expected);
        };
        shows({"\x1b[3b", "ok"}, "ok");  // no character yet: it never ended
        shows({"a\x1b[3bz"}, "aaaaz");
        shows({"a\x1b[bz"}, "aaz");
        shows({"a\x1b[2b\x1b[2bz"}, "aaaaaz");
        shows({"a\x1b[99999999999999bz"}, "aaaaaaaaaa");  // to the edge, the z on the next line
        shows({"0123456789\x1b[5b"}, "0123456789");
        shows({QString::fromUtf8("日\x1b[20b")}, QString::fromUtf8("日日日日日"));
        shows({QString::fromUtf8("x日\x1b[20b")}, QString::fromUtf8("x日日日日"));
        shows({QString::fromUtf8("\x1b(0q\x1b[3b\x1b(B")}, QString::fromUtf8("────"));
        // In pieces, with control characters inside, after a string dropped half way.
        shows({"a\x1b", "[", "3", "b", "z"}, "aaaaz");
        shows({QString("a\x1b[3\x07"), "bz"}, "aaaaz");
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 3
        shows({"a\x1b]0;t\x1b[3bz"}, "a3bz");
#else
        shows({"a\x1b]0;t\x1b[3bz"}, "aaaaz");  // libvterm 0.1 does start a sequence there
#endif
        shows({"a\x1b]0;t\x1b\\\x1b[3bz"}, "aaaaz");
        // Not the sequence: text, and others that end in b.
        shows({"a[3bz"}, "a[3bz");
        shows({"a\x1b[?3bz"}, "az");
        // A size in the middle of it.
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 10, 4);
        t->write("a\x1b[3");
        size(t.get(), 20, 4);
        t->write("bz");
        QCOMPARE(all(t.get()), QStringList{"aaaaz"});
    }

    void parametersTooManyAreDropped() {
        for (const QString &sep : {QString(";"), QString(":")})
            for (int n : {12, 13, 14, 15, 16, 17, 40, 5000}) {
                std::unique_ptr<TerminalView> t(with({}));
                size(t.get(), 40, 4);
                QString seq = "\x1b[" + ("7" + sep).repeated(n) + "38m";
                t->write(seq + "whole ");
                t->write(seq.left(seq.size() / 2));
                size(t.get(), 50, 4);  // written again to libvterm, in the middle
                t->write(seq.mid(seq.size() / 2) + "halves ");
                const QString tail = "\x1b[" + seq.mid(2).right(200);
                for (const QChar &c : tail) t->write(c);  // one at a time
                t->write("end");
                QCOMPARE(all(t.get()), QStringList{"whole halves end"});
            }
        // The longest ones in use: four attributes and two colours, all there.
        std::unique_ptr<TerminalView> t(with({}));
        t->write("\x1b[0;1;3;4;38;2;10;20;30;48;2;40;50;60mx");
        VTermScreenCell c = t->cellAt(0, 0);
        QVERIFY(c.attrs.bold && c.attrs.italic && c.attrs.underline);
        QCOMPARE(t->colour(c.fg, true), QColor(10, 20, 30));
        QCOMPARE(t->colour(c.bg, false), QColor(40, 50, 60));
    }

    void aNulAfterAnEscapeInAStringReadsNothingOutside() {
        // libvterm, at the end of what it is given, took one from a length of 0: a title, or a link, of a gigabyte.
        for (const char *start : {"\x1b]0;title", "\x1b]8;;https://example.org", "\x1b]9;done", "\x1bP$qm"}) {
            for (char c : {'\0', '\x7f', '\r', '\x01'}) {
                std::unique_ptr<TerminalView> t(with({"anna@pc:~$ "}));
                t->write(QString::fromLatin1(QByteArray(start) + '\x1b' + c));
                t->write(QString(QChar(c)));
                QVERIFY(t->windowTitle().size() < 100);
                t->write("\x1b\\after");
                QVERIFY(t->lineText(0).contains("after"));
            }
        }
    }

    void aSavedCursorPastTheEdgeComesBackInside() {
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 80, 20);
        t->write("\x1b[3;18r\x1b[20;70H\x1b" "7");
        size(t.get(), 30, 2);
        t->write("\x1b" "8x\r\ny\r\nz");
        QVERIFY(t->cursor.row < 2 && t->cursor.col < 30);
        QCOMPARE(all(t.get()).last(), QString("z"));
    }

    /** A scrolling region that starts under the last row of a smaller screen: libvterm scrolled a negative height. */
    void aRegionUnderASmallerScreenIsLetGo() {
        for (const char *what : {"\r\nx\r\ny\r\nz", "\x1b[1;1H\x1b[3L\x1b[3M\x1bM\x1b[4S\x1b[4Tz"}) {
            std::unique_ptr<TerminalView> t(with({}));
            size(t.get(), 80, 20);
            t->write("\x1b[10;18r\x1b[12;1H");
            size(t.get(), 80, 4);
            t->write(what);
            QVERIFY(t->cursor.row < 4);
            QVERIFY(all(t.get()).join("").contains('z'));
        }
    }

    /**
     * The same, however the sequence is written: libvterm takes them all, and with fewer rows it wrote outside its
     * memory. Here only the columns are fewer, so that it shows without that: the "x" went to the next line.
     */
    void aSavedCursorComesBackInsideHoweverItIsAsked() {
        const QByteArray ways[] = {"\x1b" "8", "\x1b[?1048l", "\x1b[?01048l", "\x1b[?1;1048l", "\x1b[?1048;1l", QByteArray("\x1b\0" "8", 3),
                                   "\x1b\x01" "8", "\x1b[?10\x01" "48l", "\x1b]0;title\x1b" "8"};
        for (const QByteArray &way : ways)
            for (qsizetype cut = 0; cut < way.size(); cut++) {
                std::unique_ptr<TerminalView> t(with({}));
                size(t.get(), 80, 20);
                t->write("\x1b[6;70H\x1b" "7");
                size(t.get(), 30, 20);
                // Whole or in two pieces, with text right after it.
                const QByteArray rest = way.mid(cut) + "x";
                if (cut > 0) t->write(QString::fromLatin1(way.constData(), cut));
                t->write(QString::fromLatin1(rest.constData(), rest.size()));
                QVERIFY2(t->cellAt(int(t->scrollback.size()) + 5, 29).chars[0] == 'x', way.toHex(' ').constData());
            }
    }

    /**
     * After a new size the half sequence is written again: libvterm and the guard must agree on where they are. In a
     * string, ESC [ starts no sequence: written again it did, and the parameters after it passed uncounted.
     */
    void aSequenceCutByANewSizeStaysTheSame() {
        const QByteArray many = QByteArray(";1").repeated(8);
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 80, 20);
        t->write("\x1b]0;title\x1b[1");
        size(t.get(), 60, 20);
        t->write(QString::fromLatin1(many) + "mz");
        const QString shown = all(t.get()).join("|");
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 3
        QVERIFY2(shown.contains(";1;1;1;1;1;1;1;1mz"), qPrintable(shown));
#else
        QCOMPARE(shown, QString("z"));  // libvterm 0.1 does start a sequence there
#endif
    }

    /**
     * Where libvterm leaves a string and still waits after its ESC, or is not in one yet: a sequence starts there, and
     * its parameters are counted. Whole, cut anywhere, and with a new size at the cut.
     */
    void aSequenceAfterAStringThatIsNotOneIsGuarded() {
        const QByteArray starts[] = {
            "\x1b]0;title\x1b\a", "\x1b]0;title\x1b\xc3\xa9", "\x1bP", "\x1bP1$",
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
            "\x1b]0;title\x1b",  // libvterm 0.1 starts a sequence at any ESC in a string
#endif
        };
        for (const QByteArray &start : starts) {
            const bool dcs = start[1] == 'P';
            const QByteArray way = start + (dcs ? "\x1b[" : "[") + QByteArray("7;").repeated(40) + "38m";
            for (qsizetype cut = 0; cut < start.size() + 40; cut++)
                for (int cols : {40, 50}) {
                    // Not in the middle of a character: it would not arrive like that.
                    if (cut > 0 && (way[cut] & 0xc0) == 0x80) continue;
                    std::unique_ptr<TerminalView> t(with({}));
                    size(t.get(), 40, 4);
                    if (cut > 0) t->write(QString::fromUtf8(way.left(cut)));
                    size(t.get(), cols, 4);
                    t->write(QString::fromUtf8(way.mid(cut)) + "after");
                    QCOMPARE(all(t.get()), QStringList{"after"});
                }
            // A saved cursor put back there comes back inside too.
            std::unique_ptr<TerminalView> t(with({}));
            size(t.get(), 80, 20);
            t->write("\x1b[6;70H\x1b" "7");
            size(t.get(), 30, 20);
            t->write(QString::fromUtf8(start + (dcs ? "\x1b" "8x" : "8x")));
            QVERIFY2(t->cellAt(int(t->scrollback.size()) + 5, 29).chars[0] == 'x', start.toHex(' ').constData());
        }
    }

    void linksAndColouredBarsFollowTheirText() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("libvterm 0.1 does not say which lines go on: they are not broken again");
#endif
        std::unique_ptr<TerminalView> t(with({}));
        size(t.get(), 60, 10);
        t->write(longText(50) + "\x1b]8;;https://example.org\a the link\x1b]8;;\a\r\n\x1b[44m\x1b[K\x1b[0m\r\n$ ");
        size(t.get(), 30, 10);
        QCOMPARE(t->linkAt(Point{1, 22}).url, QString("https://example.org"));
        size(t.get(), 60, 10);
        QCOMPARE(t->linkAt(Point{0, 52}).url, QString("https://example.org"));
        QVERIFY(t->linkAt(Point{0, 40}).url.isEmpty());
        VTermScreenCell bar = t->cellAt(1, 59);
        QVERIFY(!VTERM_COLOR_IS_DEFAULT_BG(&bar.bg));
    }

    void aProgramNeverReachesTheClipboard() {
        std::unique_ptr<TerminalView> t(with({"tmux"}));
        t->show();
        t->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(t.get()));
        QApplication::clipboard()->setText("before");
        // OSC 52, as tmux and neovim send it (ended by BEL or ST), even from the terminal in use: dropped.
        QSignalSpy sent(t.get(), &TerminalView::input);
        t->write("\x1b]52;c;" + QString::fromLatin1(QByteArray("from the server").toBase64()) + "\a");
        t->write("\x1b]52;;" + QString::fromLatin1(QByteArray("again").toBase64()) + "\x1b\\");
        t->write("\x1b]52;c;?\a");  // asked to read it: no answer
        QCOMPARE(QApplication::clipboard()->text(), QString("before"));
        QVERIFY(sent.isEmpty());
        // What follows is shown as usual.
        t->write("after");
        QVERIFY(t->whereIs("after").x() >= 0);
    }

    void programsAskForNotificationsAndRingTheBell() {
#if VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3
        QSKIP("libvterm 0.1 does not hand over the OSC it does not know");
#endif
        std::unique_ptr<TerminalView> t(with({""}));
        QSignalSpy note(t.get(), &TerminalView::notified), rang(t.get(), &TerminalView::bell);
        t->write("\x1b]9;Backup finished\a");
        t->write("\x1b]777;notify;make;done in 3\x01 minutes\a");
        t->write("\x1b]9;4;1;50\a");  // ConEmu's progress: not a message
        t->write("\x1b]777;other;x\a");
        QCOMPARE(note.size(), 2);
        QCOMPARE(note[0][0].toString(), QString());
        QCOMPARE(note[0][1].toString(), QString("Backup finished"));
        QCOMPARE(note[1][0].toString(), QString("make"));
        QCOMPARE(note[1][1].toString(), QString("done in 3 minutes"));  // the control character gone
        t->write("ding\a");
        QCOMPARE(rang.size(), 1);
        // A BEL that ends a title (OSC 0) is not a bell.
        t->write("\x1b]0;title\a");
        QCOMPARE(rang.size(), 1);
    }

    // Scrolled all the way back, then made taller: the screen takes lines back from the scrollback, and the view
    // must still start at a line that exists (it used to read before the first one and crash while painting).
    void aTallerTerminalScrolledBackStillPaints() {
        QStringList lines;
        for (int i = 0; i < 200; i++) lines << QString("line %1").arg(i);
        std::unique_ptr<TerminalView> t(with(lines));
        QVERIFY(t->scrollback.size() > 10);
        t->scrolled = int(t->scrollback.size());
        t->resize(800, 1600);
        QResizeEvent grow(t->size(), QSize(800, 400));
        QCoreApplication::sendEvent(t.get(), &grow);
        QVERIFY(t->firstShownLine() >= 0);
        QVERIFY(t->scrolled <= int(t->scrollback.size()));
        QVERIFY(!t->grab().isNull());
    }
};

QTEST_MAIN(TerminalViewTest)
#include "TerminalViewTest.moc"
