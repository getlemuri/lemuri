#pragma once

#include <QElapsedTimer>
#include <QFont>
#include <QPainter>
#include <QKeyEvent>
#include <QWidget>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

class QLabel;
class QLineEdit;
class QToolButton;

extern "C" {
#include <vterm.h>
}

/**
 * A terminal drawn by Qt: libvterm keeps the screen (escape sequences, colours, the alternate screen of full-screen
 * programs), this widget draws it, sends keys and pastes as the bytes a terminal sends, and keeps the lines that
 * scroll off the top. What the shell prints comes in through write(); what the user types goes out by input().
 */
class TerminalView : public QWidget {
    Q_OBJECT
    friend class TerminalViewTest;
public:
    explicit TerminalView(QWidget *parent = nullptr);
    /**
     * Whether Lemuri may type commands into this shell (the "terminalCommands" setting, given by the Model). Off unless
     * the user turns it on: what looks like a prompt may be a program reading its input, which would get the command.
     */
    void setTypesCommands(bool on) { typesCommands = on; }
    bool typesCommandsOn() const { return typesCommands; }
    /** Ghost mode: no background of its own, the window behind (black and see-through) gives it. */
    void setGhost(bool on);
    /**
     * The font of every terminal, from the settings: a family (empty: DejaVu Sans Mono, or the Mac's) and a size in
     * pixels (0: 13). The open terminals take it at once, their lines and columns made again.
     */
    static void setLook(const QString &family, int px);
    static constexpr int DEFAULT_PX = 13;
    /** How many lines each terminal keeps above its screen (a setting): every terminal, the oldest lines over it dropped. */
    static void setScrollback(int lines);
    static constexpr int DEFAULT_SCROLLBACK = 10000, MIN_SCROLLBACK = 1000, MAX_SCROLLBACK = 100000;
    /** Whether the line being typed on is lit, as in a code editor (a setting, on unless turned off): every terminal. */
    static void setCurrentLine(bool on);
    /** The scroll bar starts this many pixels down: the commands over the terminal sit above it. */
    void setScrollTop(int px);
    ~TerminalView() override;

    void write(const QString &text);
    int columns() const { return cols; }
    int lines() const { return rows; }
    bool hasSelection() const { return !(selStart == selEnd); }
    void copySelection() { copy(true); }
    void pasteClipboard();
    /** Asked before pasting text of more than one line, which may run as it lands; null: never asked. */
    std::function<bool(const QString &)> mayPaste;
    /** Writes this at the prompt as if pasted, without anything that could run it: no new line, no control character. */
    void insertLine(const QString &text);
    /**
     * The folder the shell is in, asked with a command the user does not see;
     * `then` gets it, or an empty string if the shell is busy or does not answer within 3 seconds.
     */
    void currentFolder(std::function<void(const QString &)> then);
    /** Types a command as if by hand, only if Lemuri may and the shell waits at an empty prompt. */
    bool typeCommand(const QString &command);
    /**
     * The server stopped answering (`on`, for `ms` already): a quiet band across the foot of the terminal says so and counts the
     * time, as the terminal otherwise just freezes. Off again: "connected again" for a moment, then it fades; with
     * `quietly` (the session ended) it fades without a word.
     */
    void setStalled(bool on, int ms = 0, bool quietly = false);
    /**
     * The connection is lost (`title` not empty): a band across the foot of the terminal says so, and Enter (or a
     * click on the band) asks to connect again with reconnectRequested(). Empty: the band goes. The text above stays.
     */
    void setEnded(const QString &title, const QString &note = {});
    /**
     * What a program that ended without a word had turned on goes: the alternate screen (left only if it is on, as
     * leaving it moves the cursor back), the mouse reports, bracketed paste, application keys, a hidden cursor, colours.
     */
    void resetModes();
    bool ended() const { return !endedTitle.isEmpty(); }
    /** A short note near the mouse, that goes by itself: why a double click did nothing. */
    void hint(const QString &text, const QPoint &global);
    /** The name under the last right click, from an ls at the current prompt, and that ls; empty if none. */
    /** The middle of the last place where `text` is on screen, in the view's coordinates; (-1, -1) if nowhere (pictures). */
    QPoint whereIs(const QString &text) const;
    QString menuName() const { return menuHit.name; }
    QString menuCommand() const { return menuHit.command; }
    /** The folder an ls was asked to list, if it was given exactly one; empty for the shell's own. */
    static QString lsFolder(const QString &command);
    /**
     * The search bar at the top of the terminal (Ctrl+Shift+F, Cmd+F on a Mac): what is typed is looked for in the
     * scrollback and on the screen, every match lit; Enter goes to the one above, Shift+Enter to the one below, Esc
     * closes it. A selection on one line is looked for at once.
     */
    void openSearch();
    /** The lens over the terminal: the bar opens, or closes if it is open. */
    void toggleSearch();

signals:
    /** What the user types or pastes (a synced tab sends it to all its parts). */
    void input(const QByteArray &bytes);
    /** What the app types itself: only to this shell. */
    void command(const QByteArray &bytes);
    void resized(int columns, int lines);
    /** Files dragged from the computer onto the terminal. */
    void filesDropped(const QStringList &paths);
    void menuRequested(const QPoint &global);
    /** The program rang the bell (BEL): the tab says so if it is not in sight. */
    void bell();
    /** It got the keyboard: whatever it rang for is seen. */
    void focused();
    /** A program asked for a notification (OSC 9 or OSC 777), cleaned of control characters and cut short. */
    void notified(const QString &title, const QString &message);
    /** Enter on a terminal whose connection was lost (see setEnded). */
    void reconnectRequested();
    /** A double click on a name listed by ls: what to do with it is asked to the server first. */
    void nameDoubleClicked(const QString &name, const QString &command, const QPoint &global);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void keyReleaseEvent(QKeyEvent *) override;
    void focusInEvent(QFocusEvent *e) override {
        QWidget::focusInEvent(e);
        emit focused();
    }
    void focusOutEvent(QFocusEvent *) override;
    /** What an input method makes (Chinese, Japanese, dead keys, Compose): the text it settles on goes to the shell. */
    void inputMethodEvent(QInputMethodEvent *) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void leaveEvent(QEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    bool focusNextPrevChild(bool) override { return false; }
    void contextMenuEvent(QContextMenuEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;

    /** The folder in an OSC 7 announcement (see the .cpp), or null. */
    static QString announcedFolder(const QString &text);

private:
    void colours();
    /** The font of setLook(), this terminal's zoom on it, and the cell it makes. */
    void applyFont();
    /** Ctrl+plus, Ctrl+minus, Ctrl+0: this terminal's font a pixel bigger, smaller, or back to the settings' size. */
    bool zoomKey(QKeyEvent *e);
    /** The lines and columns that fit, given to libvterm and the shell when they change. */
    void fit();
    bool typesCommands = false;
    /** The folder the shell last announced; forgotten when a command is run, until the next prompt says it again. */
    QString shellFolder;
    QString oscTail;
    /** A line kept, without the blank cells at its end; `wraps`: the one under it goes on from it, broken at the edge. */
    struct Line : std::vector<VTermScreenCell> {
        using std::vector<VTermScreenCell>::vector;
        bool wraps = false;
    };
    /** A point of the text: line counted from the oldest kept one (scrollback first, then the screen), column. */
    struct Point {
        int line = 0, col = 0;
        bool operator<(const Point &o) const { return line < o.line || (line == o.line && col < o.col); }
        bool operator==(const Point &o) const { return line == o.line && col == o.col; }
    };

    static int onDamage(VTermRect, void *);
    static int onMoveCursor(VTermPos, VTermPos, int, void *);
    static int onProp(VTermProp, VTermValue *, void *);
    static int onPushLine(int, const VTermScreenCell *, void *);
    static int onPopLine(int, VTermScreenCell *, void *);
    static void onOutput(const char *, size_t, void *);
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 2
    static int onOsc(int command, VTermStringFragment frag, void *self);
    /** The piece of a string libvterm hands over; nothing if its length is not a true one (see SequenceGuard). */
    static QByteArray piece(const VTermStringFragment &frag) {
        return frag.len < (1u << 29) ? QByteArray(frag.str, qsizetype(frag.len)) : QByteArray();
    }
#endif
    static int onBell(void *self);
    void oscNotify(int command, const QByteArray &body);

    VTermScreenCell cellAt(int line, int col) const;
    QColor colour(VTermColor c, bool foreground) const;
    Point pointAt(const QPoint &p) const;
    QString textBetween(Point a, Point b) const;
    void paste(QString text);
    void copy(bool clipboard);
    int firstShownLine() const { return int(scrollback.size()) - scrolled; }
    QRectF scrollTrack() const;
    QRectF thumb() const;
    void paintScrollBar(QPainter &p);
    /** The note of setStalled: where it goes (empty if none), and drawing it. */
    QRect stallRect() const;
    void paintStall(QPainter &p);
    QString endedTitle, endedNote;
    QRect endedRect() const;
    void paintEnded(QPainter &p);
    /** When the server stopped answering (ms of the steady clock), 0 if it answers; when it came back, 0 if not. */
    qint64 stalledSince = 0, backSince = 0;
    /** The note's opacity, faded in and out, and the timer that redraws it (the dot breathes, the time counts). */
    double stallOpacity = 0;
    QTimer *stallTick = nullptr;
    void scrollTo(double y);
    /** The oldest lines dropped past the setting's number. */
    void trimScrollback();
    /** Output arrived while the view was scrolled back: the button that goes to the bottom says so. */
    bool unseen = false;
    /** That button: where it is (empty if none), and drawing it. */
    QRect bottomRect() const;
    void paintBottom(QPainter &p);
    /** That many of the oldest lines are gone: the selection and the matches stay on their text. */
    void follow(qint64 gone);

    /** The text an input method is still making, drawn at the cursor. */
    QString composing;
    QRect cursorRect() const;
    void paintComposing(QPainter &p);

    /**
     * The mouse of a program that asked for it (htop, mc, vim with mouse=a, tmux): libvterm says which reports it wants
     * (VTERM_PROP_MOUSE), and makes them. With Shift held the mouse stays Lemuri's, to select and paste, as in every
     * terminal; the scroll bar stays Lemuri's too.
     */
    int mouseMode = 0;
    /** The buttons pressed for the program: their release goes to it even if Shift was pressed meanwhile. */
    Qt::MouseButtons programHeld;
    /** What is left of the wheel's turns, for touchpads that turn it a little at a time (120 is one notch). */
    int wheelRest = 0;
    /** While on: what libvterm writes goes to this shell only (command()), not to every part of a synced tab. */
    bool toThisShell = false;
    bool mouseForProgram(const QMouseEvent *e) const;
    /** The cell of the screen (not of the scrollback) under a point of the view. */
    VTermPos cellUnder(const QPointF &p) const;
    /** The middle of a cell of the screen, in the view's coordinates (for the tests). */
    QPoint pixelOf(int row, int col) const;
    void programButton(QMouseEvent *e, bool pressed);
    void toProgram(const std::function<void()> &make);

    // ── Search (see openSearch) ──
    /** A match: its line (scrollback first, then the screen) and its columns, `to` excluded. */
    struct Match {
        int line = 0, from = 0, to = 0;
    };
    std::vector<Match> matches;
    int current = -1;
    /** Lines dropped from the top of the scrollback so far: a match keeps its place while new output pushes lines out. */
    qint64 dropped = 0;
    QWidget *searchBox = nullptr;
    QLineEdit *searchField = nullptr;
    QLabel *searchCount = nullptr;
    QToolButton *matchCase = nullptr, *useRegex = nullptr;
    QTimer *searchAgain = nullptr;
    bool searching() const;
    /** Every match again; `keep` the current one where it was (new output), otherwise the one nearest the bottom of the view. */
    void search(bool keep);
    /** The next match up (`by` 1) or down (-1), round from the top to the bottom. */
    void step(int by);
    void showCurrent();
    void closeSearch();
    void placeSearch();
    /** 0: no match on this cell; 1: a match; 2: the current one. */
    int matchAt(int line, int col) const;
    /** The text of a line as a string, and the column of each of its characters (then the line's end). */
    QString lineColumns(int line, std::vector<int> &colOf) const;

    // ── Links: Ctrl+click opens them (Cmd+click on a Mac) ──
    /**
     * A link a program wrote with OSC 8 (ESC ] 8 ; params ; URI ... ESC ] 8 ; ; ): its place, counted with `dropped` so it
     * stays put while lines leave the scrollback, its address, and the text it was on, to tell when that was written over.
     */
    struct Link {
        qint64 fromLine = 0, toLine = 0;
        int fromCol = 0, toCol = 0;
        QString url, text;
    };
    std::deque<Link> links;

    // ── A new size (TerminalReflow.cpp) ──
    /** The shell's screen as it was: its lines, its cursor, its links; `joined`: its first line goes on from the scrollback. */
    struct Screenful {
        int cols = 0, rows = 0;
        std::vector<Line> lines;
        bool joined = false;
        VTermPos cursor{0, 0};
        std::deque<Link> links;
    };
    static void trimBlank(Line &l);
    Screenful takeScreen();
    void changeSize(int newCols, int newRows);
    /** The scrollback and `s`, broken again at the columns of now. */
    void reflow(Screenful s);
    /** The whole screen written anew, one line for each row, with the cursor there. */
    void fill(const std::vector<Line> &lines, VTermPos at);
    /** While fill() runs: the lines libvterm takes back, from the last one, and how many it took. */
    const std::vector<Line> *filling = nullptr;
    int pops = 0;
    /** The shell's screen while a full screen program covers it; `holding`: resized meanwhile, nothing goes to the scrollback. */
    std::optional<Screenful> below;
    bool holding = false;
    /** The start of an escape sequence whose end has not arrived: a new size in between must not lose it. */
    QByteArray unfinished;
    /** `unfinished` written to libvterm again after a new size, through a guard that starts again with it. */
    void resume();
    /** After a new size: no scrolling region nor side margins, the cursor and the unfinished sequence where they were. */
    void noRegion();
    void toScreen(const QByteArray &bytes);

    /**
     * What must not reach libvterm, found in what arrives; it reads the sequences as libvterm does, across the pieces
     * they come in. REP (CSI n b: the last character again, n times): libvterm loops for ever if there is no character
     * yet, and writes outside the line with a wide one. The parameters of a sequence past MAX_ARGUMENTS: libvterm has
     * room for 16, writes the others over its own memory, and may read two past the last. A control character after an
     * ESC in a string (a title, a link): libvterm would give the string a length of -1, a gigabyte to read.
     */
    struct SequenceGuard {
        static constexpr int MAX_ARGUMENTS = 14;
        static constexpr int CURSOR_BACK = -1;
        /**
         * libvterm 0.1 (Debian 12) reads otherwise: any sequence starts after an ESC in a string, "[" does also after an
         * intermediate character, and ESC X, ESC ^ and ESC _ start no string.
         */
        static constexpr bool OLD_PARSER = VTERM_VERSION_MAJOR == 0 && VTERM_VERSION_MINOR < 3;
        /**
         * From `at` up to `end`: the final "b" of a REP, with how many times, or what to drop (`count` 0). With
         * CURSOR_BACK nothing is dropped: there ends a sequence that may put a saved cursor back.
         */
        struct Found {
            qsizetype at, end;
            int count;
        };
        /** Reads `b` on from `from`; before it there is only the sequence not finished yet, from its start. */
        std::vector<Found> find(const QByteArray &b, qsizetype from);
        /** Where that sequence starts in the bytes last read; -1 if it is not in them. */
        qsizetype start = -1;
        QByteArray unfinished(const QByteArray &b) const { return in == In::Text || start < 0 ? QByteArray() : b.mid(start); }

    private:
        /** DcsCommand: after ESC P, up to its letter; not a string yet, an ESC there starts another sequence. */
        enum class In { Text, Escape, Leader, Arguments, Intermediates, DcsCommand, String, StringEscape } in = In::Text;
        bool plain = true, intermediate = false;
        int arguments = 1, count = 0;
        /** The next character of a sequence; true if it is of a parameter too many. */
        bool sequence(unsigned char c);
    };
    SequenceGuard guard;
    void repeatLast(int count);

    /** The OSC 8 being read (it may come in pieces), and the link opened and not closed yet. */
    QByteArray oscPiece;
    bool linkOpen = false;
    Link opening;
    void osc8(const QByteArray &body);
    /** A link under the mouse: where it is (`to` excluded) and its address; no address if none. */
    struct LinkHit {
        Point from, to;
        QString url;
    };
    LinkHit linkAt(Point p) const;
    /** Under the mouse: underlined, the address in a tip; with Ctrl held (linkReady) a hand too. */
    LinkHit linkHover;
    /** Ctrl held over linkHover: a click opens it. */
    bool linkReady = false;
    /** The link a plain click went down on: opened when the button comes up there, without a drag. */
    QString pressedLink;
    void hoverLink(const QPoint &pos, Qt::KeyboardModifiers m);
    /** Only addresses a browser opens: never a file:// of the server, nor a command. */
    static bool opens(const QUrl &url);

    VTerm *vt;
    VTermScreen *screen;
    QFont font;
    int cellW = 8, cellH = 16, ascent = 12;
    int zoom = 0;  // pixels over or under the settings' size, for this terminal only
    int rows = 24, cols = 80;
    VTermPos cursor{0, 0};
    bool cursorShown = true;
    /** VTERM_PROP_CURSORSHAPE_*: a block unless the program asks for a bar or an underline. */
    int cursorShape = VTERM_PROP_CURSORSHAPE_BLOCK;
    /** The last double click, for a third click that takes the whole line. */
    QElapsedTimer lastDouble;
    int doubleLine = -1;
    std::deque<Line> scrollback;
    int scrolled = 0;  // lines scrolled back from the bottom
    bool selecting = false;
    bool dragging = false;  // the scroll bar's thumb
    double dragOffset = 0;
    Point selStart, selEnd;
    bool altScreen = false;
    bool ghost = false;
    int scrollTop = 0;
    /** While the hidden command runs: what arrives is kept until the mark, then the echo before it is dropped. */
    bool hiding = false;
    QString hidden, reply;
    std::function<void(const QString &)> onFolder;
    /** A name of an ls output under the mouse: its line, columns, text and the command that listed it. */
    struct NameHit {
        int line = -1, from = 0, to = 0;
        QString name, command;
    };
    NameHit nameAt(Point p) const;
    QString lineText(int line) const;
    bool inLsOutput(int y) const;
    QString commandOf(int y) const;
    bool shellReady(int y = -1) const;
    NameHit hover, menuHit;
    void feed(const QString &text);
};
