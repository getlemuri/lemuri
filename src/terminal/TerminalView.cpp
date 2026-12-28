#include "terminal/TerminalView.h"
#include "terminal/TerminalParts.h"
#include "app/tools/Texts.h"
#include "widgets/look/Icons.h"
#include "widgets/look/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>
#include <QMimeData>
#include <QRegularExpression>
#include <QToolTip>
#include <QTimer>
#include <QUrl>
#include <QPainter>
#include <QPointer>
#include <algorithm>
#include <cmath>

namespace {
/** Lines kept above the screen, from the settings (setScrollback). */
int maxScrollback = TerminalView::DEFAULT_SCROLLBACK;
// Margins: 6 px on the left, 4 above, 2 below; then the 12 px scroll bar on the right.
constexpr int PAD_X = 6, PAD_Y = 4, PAD_BOTTOM = 2, SCROLL_BAR = TerminalParts::SCROLL_BAR;
// The theme's (see Theme::apply), read when used.
const QColor &BACKGROUND = Theme::terminalBg;
const QColor &FOREGROUND = Theme::terminalFg;
const QColor &SELECTION = Theme::terminalSelection;

/** A match of the search: amber, the current one brighter, with text that reads on it (dark or light terminal). */
QColor matchColour(bool current, bool text) {
    bool light = BACKGROUND.lightness() > 128;
    if (text) return current ? QColor("#1a1a1a") : (light ? QColor("#1a1a1a") : FOREGROUND);
    if (current) return QColor("#f0b429");
    return light ? QColor("#fde68a") : QColor("#5e4a12");
}
// The font of setLook(), and the terminals that take it at once.
QString lookFamily;
int lookPx = TerminalView::DEFAULT_PX;
bool currentLine = true;
QList<TerminalView *> terminals;
// The sizes a terminal's zoom stays between.
constexpr int MIN_PX = 6, MAX_PX = 48;
const QString MARK = QStringLiteral("\x1b]777;lemuri\x07");
const QString DIR = QStringLiteral("\x1b]777;lemuri-pwd;");
// A prompt line ("user@host:~$ command"), an ls command, and the "cd x && " a double click types.
const QRegularExpression PROMPT(R"(^\[?[\w.-]+@[\w.-]+(?::|\s+)[^$#%\]]*\]?[$#%] ?(.*)$)");
const QRegularExpression LS(R"(^(ls|ll|la|l|dir)(\s|$))");
const QRegularExpression CD_THEN(R"(^cd\s.*?&&\s*)");

#ifdef Q_OS_MACOS
// On a Mac Qt reports Command as Control and the Control key as Meta: the Control key is the terminal's Ctrl, and
// Command is the app's (Command+C and Command+V copy and paste, as in Terminal.app).
constexpr Qt::KeyboardModifier CONTROL = Qt::MetaModifier;
#else
constexpr Qt::KeyboardModifier CONTROL = Qt::ControlModifier;
#endif

VTermModifier modifiers(Qt::KeyboardModifiers m) {
    int r = VTERM_MOD_NONE;
    if (m & Qt::ShiftModifier) r |= VTERM_MOD_SHIFT;
    if (m & Qt::AltModifier) r |= VTERM_MOD_ALT;
    if (m & CONTROL) r |= VTERM_MOD_CTRL;
    return VTermModifier(r);
}
}  // namespace

TerminalView::TerminalView(QWidget *parent) : QWidget(parent) {
    // A command run (ssh to another server, a cd in a shell that does not announce it): the folder is not known any
    // more, until the next prompt announces it again.
    connect(this, &TerminalView::input, this, [this](const QByteArray &bytes) {
        if (bytes.contains('\r')) shellFolder = QString();
    });
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_InputMethodEnabled);
    setCursor(Qt::IBeamCursor);
    setAcceptDrops(true);
    setMouseTracking(true);

    applyFont();
    terminals.append(this);

    vt = vterm_new(rows, cols);
    vterm_set_utf8(vt, 1);
    vterm_output_set_callback(vt, &TerminalView::onOutput, this);
    screen = vterm_obtain_screen(vt);

    static VTermScreenCallbacks callbacks = [] {
        VTermScreenCallbacks c{};
        c.damage = &TerminalView::onDamage;
        c.movecursor = &TerminalView::onMoveCursor;
        c.settermprop = &TerminalView::onProp;
        c.sb_pushline = &TerminalView::onPushLine;
        c.sb_popline = &TerminalView::onPopLine;
        c.bell = &TerminalView::onBell;
        return c;
    }();
    vterm_screen_set_callbacks(screen, &callbacks, this);
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 2
    // What libvterm does not know itself: OSC 8, the links.
    static VTermStateFallbacks fallbacks = [] {
        VTermStateFallbacks f{};
        f.osc = &TerminalView::onOsc;
        return f;
    }();
    vterm_screen_set_unrecognised_fallbacks(screen, &fallbacks, this);
#endif
    // No selection callbacks: OSC 52 (a program writing or reading the clipboard) is dropped by libvterm.
    vterm_screen_enable_altscreen(screen, 1);
    colours();
    // A change of theme: the new colours, the text as it is.
    Theme::follow(this, [this] {
        colours();
        update();
    });
    VTermState *state = vterm_obtain_state(vt);
    vterm_state_set_bold_highbright(state, 1);
    vterm_screen_reset(screen, 1);
}

/** The default colours and the 16 ANSI ones, the theme's. */
void TerminalView::colours() {
    VTermState *state = vterm_obtain_state(vt);
    VTermColor fg, bg;
    vterm_color_rgb(&fg, FOREGROUND.red(), FOREGROUND.green(), FOREGROUND.blue());
    vterm_color_rgb(&bg, BACKGROUND.red(), BACKGROUND.green(), BACKGROUND.blue());
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 2
    vterm_screen_set_default_colors(screen, &fg, &bg);
#else
    // libvterm 0.1 (Debian 12): the screen takes its default colours from the state.
    vterm_state_set_default_colors(state, &fg, &bg);
#endif
    for (int i = 0; i < 16; i++) {
        VTermColor c;
        const QColor &q = Theme::terminalPalette[i];
        vterm_color_rgb(&c, q.red(), q.green(), q.blue());
        vterm_state_set_palette_color(state, i, &c);
    }
}

TerminalView::~TerminalView() {
    terminals.removeOne(this);
    vterm_free(vt);
}

void TerminalView::setLook(const QString &family, int px) {
    px = px > 0 ? px : DEFAULT_PX;
    if (family == lookFamily && px == lookPx) return;
    lookFamily = family;
    lookPx = px;
    for (TerminalView *t : std::as_const(terminals)) {
        t->applyFont();
        t->fit();
        t->update();
    }
}

void TerminalView::setCurrentLine(bool on) {
    if (on == currentLine) return;
    currentLine = on;
    for (TerminalView *t : std::as_const(terminals)) t->update();
}

void TerminalView::applyFont() {
    // The chosen family first; DejaVu Sans Mono, or on a Mac (no DejaVu) the fonts of its Terminal, if it is missing.
    QStringList families{"DejaVu Sans Mono", "Menlo", "SF Mono", "Monaco"};
    if (!lookFamily.isEmpty()) families.prepend(lookFamily);
    font = QFont();
    font.setFamilies(families);
    font.setStyleHint(QFont::Monospace);
    font.setFixedPitch(true);
    font.setPixelSize(std::clamp(lookPx + zoom, MIN_PX, MAX_PX));
    QFontMetrics fm(font);
    cellW = std::max(1, fm.horizontalAdvance(QLatin1Char('M')));
    cellH = std::max(1, fm.height());
    ascent = fm.ascent();
    // Cells are whole pixels, glyphs are not (7.8 px at 13 px): without this a run of text comes out shorter than its
    // cells, leaving gaps between coloured parts and drifting away from the cursor along the line.
    font.setLetterSpacing(QFont::AbsoluteSpacing, cellW - QFontMetricsF(font).horizontalAdvance(QLatin1Char('M')));
}

/**
 * The folder a shell announces with OSC 7 (ESC ] 7 ; file://host/path, ended by BEL or ESC \): bash's vte.sh, fish,
 * zsh and others send it at every prompt. The last one in `text`, or null.
 */
QString TerminalView::announcedFolder(const QString &text) {
    static const QRegularExpression osc7("\x1b\\]7;file://[^/\x07\x1b]*(/[^\x07\x1b]*)(?:\x07|\x1b\\\\)");
    QString found;
    for (auto it = osc7.globalMatch(text); it.hasNext();) found = QUrl::fromPercentEncoding(it.next().captured(1).toUtf8());
    return found;
}

void TerminalView::write(const QString &incoming) {
    QString d = incoming;
    // Kept across writes: the sequence may arrive cut in two.
    oscTail = (oscTail + d).right(4096);
    QString announced = announcedFolder(oscTail);
    if (!announced.isNull()) {
        shellFolder = announced;
        oscTail.clear();
    }
    if (hiding) {
        hidden += d;
        qsizetype i = hidden.indexOf(MARK);
        if (i < 0) return;
        // The cursor is still on the prompt line, where the echo would have appeared: the shell's new prompt takes its place.
        d = "\r\x1b[K" + hidden.mid(i + MARK.size());
        hiding = false;
        hidden.clear();
    }
    if (onFolder) {
        reply += d;
        qsizetype i = reply.indexOf(DIR);
        qsizetype j = i < 0 ? -1 : reply.indexOf(QChar(7), i);
        if (i >= 0 && j < 0) return;  // the reply is cut in half: wait for the rest
        d = reply;
        reply.clear();
        if (i >= 0) {
            QString folder = d.mid(i + DIR.size(), j - i - DIR.size());
            d = d.left(i) + d.mid(j + 1);
            auto r = std::move(onFolder);
            onFolder = nullptr;
            // Afterwards: the receiver may open a window, and meanwhile the terminal must finish writing.
            QTimer::singleShot(0, this, [r, folder] { r(folder); });
        }
    }
    feed(d);
}

void TerminalView::feed(const QString &text) {
    // Scrolled back, the view stays on the lines being read while new ones come in below. Not under a full screen
    // program, which is all on the screen.
    const bool reading = scrolled > 0 && !altScreen;
    const qint64 gone = dropped, top = dropped + firstShownLine();
    const VTermPos was = cursor;
    toScreen(text.toUtf8());
    vterm_screen_flush_damage(screen);
    follow(dropped - gone);
    const int sb = int(scrollback.size());
    scrolled = reading && !altScreen ? int(std::clamp<qint64>(dropped + sb - top, 0, sb)) : 0;
    unseen = scrolled > 0;
    if (hasFocus() && (was.row != cursor.row || was.col != cursor.col)) updateMicroFocus();
    hover = NameHit{};
    linkHover = LinkHit{};
    linkReady = false;
    if (searching()) searchAgain->start();
}

// ── libvterm callbacks ──

int TerminalView::onDamage(VTermRect rect, void *self) {
    auto *t = static_cast<TerminalView *>(self);
    // The first row erased (clear): what comes there does not go on from the scrollback's last line.
    if (rect.start_row == 0 && !t->altScreen && !t->filling && !t->scrollback.empty() && t->scrollback.back().wraps
        && vterm_screen_is_eol(t->screen, VTermPos{0, 0})) t->scrollback.back().wraps = false;
    t->update();
    return 1;
}

int TerminalView::onMoveCursor(VTermPos pos, VTermPos, int visible, void *self) {
    auto *t = static_cast<TerminalView *>(self);
    t->cursor = pos;
    t->cursorShown = visible;
    t->update();
    return 1;
}

int TerminalView::onProp(VTermProp prop, VTermValue *value, void *self) {
    auto *t = static_cast<TerminalView *>(self);
    if (prop == VTERM_PROP_CURSORVISIBLE) t->cursorShown = value->boolean;
    else if (prop == VTERM_PROP_ALTSCREEN) t->altScreen = value->boolean;
    else if (prop == VTERM_PROP_MOUSE) t->mouseMode = value->number;
    else if (prop == VTERM_PROP_CURSORSHAPE) {
        t->cursorShape = value->number;
        t->update();
    }
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 2
    else if (prop == VTERM_PROP_TITLE) t->setWindowTitle(QString::fromUtf8(piece(value->string)));
#else
    else if (prop == VTERM_PROP_TITLE) t->setWindowTitle(QString::fromUtf8(value->string));
#endif
    return 1;
}

int TerminalView::onPushLine(int columns, const VTermScreenCell *cells, void *self) {
    auto *t = static_cast<TerminalView *>(self);
    if (t->filling || t->holding) return 1;
    // Kept without the blank cells at its end (most lines are much shorter than the terminal): a long scrollback
    // then takes a fraction of the memory. A blank cell with a colour of its own (a coloured bar) is kept.
    int used = columns;
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 2
    while (used > 0 && cells[used - 1].chars[0] == 0 && VTERM_COLOR_IS_DEFAULT_BG(&cells[used - 1].bg) && !cells[used - 1].attrs.reverse) used--;
#endif
    t->scrollback.emplace_back(cells, cells + used);
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 3
    // libvterm has already moved up what it knows of the rows: the first one is now the one under this line. (A wide
    // character that did not fit leaves the last cell blank.)
    t->scrollback.back().wraps = used >= columns - 1 && vterm_state_get_lineinfo(vterm_obtain_state(t->vt), 0)->continuation;
#endif
    t->trimScrollback();
    return 1;
}

void TerminalView::trimScrollback() {
    bool trimmed = false;
    while (int(scrollback.size()) > maxScrollback) {
        scrollback.pop_front();
        dropped++;
        trimmed = true;
    }
    if (trimmed) scrolled = std::min(scrolled, int(scrollback.size()));
}

void TerminalView::follow(qint64 gone) {
    if (gone <= 0) return;
    for (Point *p : {&selStart, &selEnd}) *p = p->line < gone ? Point{} : Point{int(p->line - gone), p->col};
    if (matches.empty()) return;
    auto kept = std::find_if(matches.begin(), matches.end(), [gone](const Match &m) { return m.line >= gone; });
    current = std::max(-1, current - int(kept - matches.begin()));
    matches.erase(matches.begin(), kept);
    for (Match &m : matches) m.line -= int(gone);
}

void TerminalView::setScrollback(int lines) {
    maxScrollback = std::clamp(lines, MIN_SCROLLBACK, MAX_SCROLLBACK);
    for (TerminalView *t : std::as_const(terminals)) {
        const qint64 gone = t->dropped;
        t->trimScrollback();
        t->follow(t->dropped - gone);
        t->update();
    }
}

int TerminalView::onPopLine(int columns, VTermScreenCell *cells, void *self) {
    auto *t = static_cast<TerminalView *>(self);
    if (t->holding) return 0;
    if (t->filling ? t->pops >= int(t->filling->size()) : t->scrollback.empty()) return 0;
    const Line &l = t->filling ? (*t->filling)[t->filling->size() - 1 - size_t(t->pops)] : t->scrollback.back();
    // Past what was kept of it: blank cells in the default colours.
    VTermColor fg, bg;
    vterm_state_get_default_colors(vterm_obtain_state(t->vt), &fg, &bg);
    for (int i = 0; i < columns; i++) {
        if (i < int(l.size())) {
            cells[i] = l[size_t(i)];
            // A coloured blank (a bar) as a space: libvterm drops the blank ones at the end of a line in a resize.
            if (cells[i].chars[0] == 0 && (!VTERM_COLOR_IS_DEFAULT_BG(&cells[i].bg) || cells[i].attrs.reverse)) cells[i].chars[0] = ' ';
        } else {
            cells[i] = VTermScreenCell{};
            cells[i].width = 1;
            cells[i].fg = fg;
            cells[i].bg = bg;
        }
    }
    if (t->filling) {
        t->pops++;
        return 1;
    }
    t->scrollback.pop_back();
    // A taller screen takes lines back from the scrollback: the view must not stay scrolled past its new top.
    t->scrolled = std::min(t->scrolled, int(t->scrollback.size()));
    return 1;
}

void TerminalView::onOutput(const char *s, size_t len, void *self) {
    auto *t = static_cast<TerminalView *>(self);
    QByteArray bytes(s, qsizetype(len));
    if (t->toThisShell) emit t->command(bytes);
    else emit t->input(bytes);
}

// ── Drawing ──

VTermScreenCell TerminalView::cellAt(int line, int col) const {
    int sb = int(scrollback.size());
    if (line < sb) {
        // A line before the first one (never expected) reads as blank instead of outside the scrollback.
        if (line >= 0 && col < int(scrollback[size_t(line)].size())) return scrollback[size_t(line)][size_t(col)];
        VTermScreenCell empty{};
        empty.width = 1;
        vterm_color_rgb(&empty.fg, FOREGROUND.red(), FOREGROUND.green(), FOREGROUND.blue());
        vterm_color_rgb(&empty.bg, BACKGROUND.red(), BACKGROUND.green(), BACKGROUND.blue());
        empty.fg.type |= VTERM_COLOR_DEFAULT_FG;
        empty.bg.type |= VTERM_COLOR_DEFAULT_BG;
        return empty;
    }
    VTermScreenCell c{};
    vterm_screen_get_cell(screen, VTermPos{line - sb, col}, &c);
    return c;
}

QColor TerminalView::colour(VTermColor c, bool foreground) const {
    if (foreground ? VTERM_COLOR_IS_DEFAULT_FG(&c) : VTERM_COLOR_IS_DEFAULT_BG(&c)) return foreground ? FOREGROUND : BACKGROUND;
    vterm_screen_convert_color_to_rgb(screen, &c);
    return QColor(c.rgb.red, c.rgb.green, c.rgb.blue);
}

void TerminalView::paintEvent(QPaintEvent *) {
    QPainter p(this);
    // In ghost mode the window behind has already painted its see-through black here.
    if (!ghost) p.fillRect(rect(), BACKGROUND);
    p.setFont(font);
    Point a = std::min(selStart, selEnd), b = std::max(selStart, selEnd);
    bool anySelection = !(a == b);
    int top = firstShownLine();
    // The line being typed on, as in a code editor: a faint band across, in the terminal with the keyboard only.
    // Not in full-screen programs (vim, htop...), which draw their own.
    int cursorRow = int(scrollback.size()) + cursor.row - top;
    if (currentLine && hasFocus() && cursorShown && !altScreen && cursorRow >= 0 && cursorRow < rows) {
        QColor band = FOREGROUND;
        band.setAlpha(Theme::light() ? 34 : 28);
        p.fillRect(QRect(0, PAD_Y + cursorRow * cellH, width() - SCROLL_BAR, cellH), band);
    }

    for (int r = 0; r < rows; r++) {
        int line = top + r;
        int y = PAD_Y + r * cellH;
        // Runs of cells with the same look are drawn as one string: far fewer calls than one per cell.
        int col = 0;
        while (col < cols) {
            VTermScreenCell cell = cellAt(line, col);
            bool reverse = cell.attrs.reverse;
            Point here{line, col};
            bool selected = anySelection && !(here < a) && here < b;
            QColor fg = colour(cell.fg, true), bg = colour(cell.bg, false);
            if (reverse) std::swap(fg, bg);
            if (selected) bg = SELECTION;
            int lit = matches.empty() ? 0 : matchAt(line, col);
            if (lit) {
                bg = matchColour(lit == 2, false);
                fg = matchColour(lit == 2, true);
            }
            bool bold = cell.attrs.bold, italic = cell.attrs.italic, underline = cell.attrs.underline, strike = cell.attrs.strike;

            QString text;
            int start = col;
            while (col < cols) {
                VTermScreenCell c = cellAt(line, col);
                Point pt{line, col};
                bool sel = anySelection && !(pt < a) && pt < b;
                QColor f = colour(c.fg, true), g = colour(c.bg, false);
                if (c.attrs.reverse) std::swap(f, g);
                if (sel) g = SELECTION;
                int l = matches.empty() ? 0 : matchAt(line, col);
                if (l) {
                    g = matchColour(l == 2, false);
                    f = matchColour(l == 2, true);
                }
                if (col > start && (f != fg || g != bg || bool(c.attrs.bold) != bold || bool(c.attrs.italic) != italic
                        || bool(c.attrs.underline) != underline || bool(c.attrs.strike) != strike || c.width > 1)) break;
                if (c.chars[0] == 0) text += QLatin1Char(' ');
                else for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && c.chars[i]; i++) text += QString::fromUcs4(reinterpret_cast<const char32_t *>(&c.chars[i]), 1);
                col += std::max(1, int(c.width));
                if (c.width > 1) break;
            }
            int x = PAD_X + start * cellW, w = (col - start) * cellW;
            if (bg != BACKGROUND) p.fillRect(x, y, w, cellH, bg);
            QFont f = font;
            f.setBold(bold);
            f.setItalic(italic);
            f.setUnderline(underline);
            f.setStrikeOut(strike);
            p.setFont(f);
            p.setPen(fg);
            p.drawText(x, y + ascent, text);
        }
    }

    // The cursor: a block, hollow when another window has the keyboard; a bar or an underline when the program asks
    // (vim in insert mode, DECSCUSR).
    if (cursorShown && cursorRow >= 0 && cursorRow < rows) {
        QRect c(PAD_X + cursor.col * cellW, PAD_Y + cursorRow * cellH, cellW, cellH);
        int thin = std::max(2, cellH / 8);
        if (cursorShape == VTERM_PROP_CURSORSHAPE_BAR_LEFT) {
            p.fillRect(QRect(c.left(), c.top(), thin, c.height()), FOREGROUND);
        } else if (cursorShape == VTERM_PROP_CURSORSHAPE_UNDERLINE) {
            p.fillRect(QRect(c.left(), c.bottom() - thin + 1, c.width(), thin), FOREGROUND);
        } else if (hasFocus()) {
            p.fillRect(c, FOREGROUND);
            VTermScreenCell under = cellAt(int(scrollback.size()) + cursor.row, cursor.col);
            if (under.chars[0]) {
                p.setFont(font);
                p.setPen(BACKGROUND);
                p.drawText(c.x(), c.y() + ascent, QString::fromUcs4(reinterpret_cast<const char32_t *>(&under.chars[0]), 1));
            }
        } else {
            p.setPen(FOREGROUND);
            p.drawRect(c.adjusted(0, 0, -1, -1));
        }
    }
    // The link under the mouse with Ctrl held, underlined, line by line.
    if (!linkHover.url.isEmpty()) {
        for (int line = std::max(linkHover.from.line, top); line <= std::min(linkHover.to.line, top + rows - 1); line++) {
            int from = line == linkHover.from.line ? linkHover.from.col : 0, to = line == linkHover.to.line ? linkHover.to.col : cols;
            int y = PAD_Y + (line - top) * cellH + ascent + 2;
            p.fillRect(QRect(PAD_X + from * cellW, y, (to - from) * cellW, 1), FOREGROUND);
        }
    }
    // The name of an ls under the mouse, underlined.
    if (hover.line >= top && hover.line < top + rows) {
        int y = PAD_Y + (hover.line - top) * cellH + ascent + 2;
        p.fillRect(QRect(PAD_X + hover.from * cellW, y, (hover.to - hover.from) * cellW, 1), FOREGROUND);
    }
    paintComposing(p);
    paintScrollBar(p);
    paintBottom(p);
    paintStall(p);
    paintEnded(p);
}

namespace {
qint64 nowMs() {
    static QElapsedTimer clock = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    return clock.elapsed() + 1;  // never 0, which means "not set"
}
constexpr int STALL_FADE_MS = 260, STALL_BACK_MS = 2600;
}  // namespace

void TerminalView::setStalled(bool on, int ms, bool quietly) {
    if (on) {
        if (!stalledSince) stalledSince = nowMs() - std::max(ms, 0);
        backSince = 0;
    } else {
        if (!stalledSince && !backSince) return;
        stalledSince = 0;
        backSince = quietly ? 0 : nowMs();
    }
    if (!stallTick) {
        stallTick = new QTimer(this);
        // Smooth enough for a slow breath and a fade, and only the note is drawn again.
        stallTick->setInterval(40);
        connect(stallTick, &QTimer::timeout, this, [this] {
            QRect before = stallRect();
            qint64 now = nowMs();
            bool shown = stalledSince || (backSince && now - backSince < STALL_BACK_MS);
            double step = 40.0 / STALL_FADE_MS;
            stallOpacity = shown ? std::min(1.0, stallOpacity + step) : std::max(0.0, stallOpacity - step);
            if (backSince && now - backSince >= STALL_BACK_MS + STALL_FADE_MS) backSince = 0;
            update(before.united(stallRect()).adjusted(-2, -2, 2, 2));
            if (!shown && stallOpacity <= 0) stallTick->stop();
        });
    }
    stallTick->start();
}

QRect TerminalView::stallRect() const {
    if (stallOpacity <= 0 && !stalledSince && !backSince) return {};
    // A band across the foot of the terminal, over its last line while it shows.
    constexpr int h = 26;
    return QRect(0, height() - h, width(), h);
}

void TerminalView::paintStall(QPainter &p) {
    QRect r = stallRect();
    if (r.isEmpty() || stallOpacity <= 0) return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setOpacity(stallOpacity);
    QColor fill = Theme::tip;
    fill.setAlpha(242);
    p.fillRect(r, fill);

    qint64 now = nowMs();
    bool back = backSince && !stalledSince;
    // Amber while waiting, breathing slowly (the line along the top and the dot); green and still once it is back.
    QColor tone = back ? Theme::ok : Theme::amber;
    if (!back) tone.setAlphaF(0.45 + 0.55 * (0.5 + 0.5 * std::cos(double(now % 1800) / 1800.0 * 2 * 3.14159265358979)));
    QColor hairline = tone;
    hairline.setAlphaF(tone.alphaF() * 0.7);
    p.fillRect(QRect(r.left(), r.top(), r.width(), 1), hairline);
    p.setPen(Qt::NoPen);
    p.setBrush(tone);
    p.drawEllipse(QPointF(r.left() + PAD_X + 6, r.center().y() + 0.5), 3.5, 3.5);

    QFont f = QApplication::font();
    f.setPixelSize(12);
    QFontMetrics m(f);
    p.setFont(f);
    p.setPen(Theme::tipText);
    int x = r.left() + PAD_X + 18;
    QRect text(x, r.top() + 1, r.right() - x - 10, r.height() - 1);
    if (back) {
        p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, T("terminal.stall.back"));
    } else {
        qint64 s = std::max<qint64>(0, (now - stalledSince) / 1000);
        QString time = QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
        QString title = T("terminal.stall.title", time);
        p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, title);
        // The explanation after it, fainter, where there is room; its place fixed, so it does not move as the seconds go by.
        int at = m.horizontalAdvance(T("terminal.stall.title", "00:00")) + 18;
        if (at < text.width()) {
            QRect note = text.adjusted(at, 0, 0, 0);
            p.setPen(Theme::faint);
            p.drawText(note, Qt::AlignLeft | Qt::AlignVCenter, m.elidedText(T("terminal.stall.note"), Qt::ElideRight, note.width()));
        }
    }
    p.restore();
}

void TerminalView::setEnded(const QString &title, const QString &note) {
    if (title == endedTitle && note == endedNote) return;
    endedTitle = title;
    endedNote = note;
    update();
}

void TerminalView::resetModes() {
    QString reset = altScreen ? "\x1b[?1049l" : QString();
    reset += "\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?1006l\x1b[?2004l\x1b[?1l\x1b[?25h\x1b[0 q\x1b[0m";
    feed(reset);
}

QRect TerminalView::endedRect() const {
    if (endedTitle.isEmpty()) return {};
    constexpr int h = 26;
    return QRect(0, height() - h, width(), h);
}

void TerminalView::paintEnded(QPainter &p) {
    QRect r = endedRect();
    if (r.isEmpty()) return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    QColor fill = Theme::tip;
    fill.setAlpha(242);
    p.fillRect(r, fill);
    QColor tone = Theme::failure;
    QColor hairline = tone;
    hairline.setAlphaF(0.7);
    p.fillRect(QRect(r.left(), r.top(), r.width(), 1), hairline);
    p.setPen(Qt::NoPen);
    p.setBrush(tone);
    p.drawEllipse(QPointF(r.left() + PAD_X + 6, r.center().y() + 0.5), 3.5, 3.5);
    QFont f = QApplication::font();
    f.setPixelSize(12);
    QFontMetrics m(f);
    p.setFont(f);
    p.setPen(Theme::tipText);
    int x = r.left() + PAD_X + 18;
    QRect text(x, r.top() + 1, r.right() - x - 10, r.height() - 1);
    p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, m.elidedText(endedTitle, Qt::ElideRight, text.width()));
    int at = m.horizontalAdvance(endedTitle) + 18;
    if (!endedNote.isEmpty() && at < text.width()) {
        QRect note = text.adjusted(at, 0, 0, 0);
        p.setPen(Theme::faint);
        p.drawText(note, Qt::AlignLeft | Qt::AlignVCenter, m.elidedText(endedNote, Qt::ElideRight, note.width()));
    }
    p.restore();
}

QRect TerminalView::bottomRect() const {
    if (!unseen || scrolled == 0) return {};
    QFont f = QApplication::font();
    f.setPixelSize(12);
    constexpr int h = 24, band = 26;
    const int w = QFontMetrics(f).horizontalAdvance(T("terminal.newOutput")) + 24;
    // Above the band of a server that does not answer, or of a lost connection.
    return QRect((width() - SCROLL_BAR - w) / 2, height() - band - h - 6, w, h);
}

void TerminalView::paintBottom(QPainter &p) {
    if (scrolled == 0) unseen = false;
    const QRect r = bottomRect();
    if (r.isEmpty()) return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Theme::ok, 1));
    p.setBrush(Theme::tip);
    p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    QFont f = QApplication::font();
    f.setPixelSize(12);
    p.setFont(f);
    p.setPen(Theme::tipText);
    p.drawText(r, Qt::AlignCenter, T("terminal.newOutput"));
    p.restore();
}

// ── Input methods ──

QRect TerminalView::cursorRect() const {
    const int row = cursor.row + scrolled;
    return QRect(PAD_X + cursor.col * cellW, PAD_Y + row * cellH, cellW, cellH);
}

void TerminalView::focusOutEvent(QFocusEvent *e) {
    QWidget::focusOutEvent(e);
    composing.clear();
    update();
}

void TerminalView::inputMethodEvent(QInputMethodEvent *e) {
    e->accept();
    composing = ended() ? QString() : e->preeditString();
    if (!ended() && !e->commitString().isEmpty()) {
        scrolled = 0;
        for (char32_t c : e->commitString().toUcs4())
            if (c >= 0x20 && !(c >= 0x7f && c < 0xa0)) vterm_keyboard_unichar(vt, uint32_t(c), VTERM_MOD_NONE);
    }
    if (!composing.isEmpty()) scrolled = 0;
    update();
}

QVariant TerminalView::inputMethodQuery(Qt::InputMethodQuery query) const {
    // Where the candidates open; and no guessing: what is typed here are commands.
    if (query == Qt::ImCursorRectangle) return cursorRect();
    if (query == Qt::ImHints) return int(Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    return QWidget::inputMethodQuery(query);
}

void TerminalView::paintComposing(QPainter &p) {
    if (composing.isEmpty()) return;
    p.setFont(font);
    const int w = std::max(cellW, QFontMetrics(font).horizontalAdvance(composing));
    QRect r = cursorRect();
    // Whole in view, even with the cursor near the right edge.
    r.moveLeft(std::max(PAD_X, std::min(r.left(), width() - SCROLL_BAR - w)));
    r.setWidth(w);
    p.fillRect(r, BACKGROUND);
    p.setPen(FOREGROUND);
    p.drawText(r.left(), r.top() + ascent, composing);
    p.fillRect(QRect(r.left(), r.top() + ascent + 2, w, 1), FOREGROUND);
}

QRectF TerminalView::thumb() const {
    QRectF track = scrollTrack();
    double total = double(scrollback.size()) + rows;
    double h = std::max(24.0, track.height() * rows / total);
    double top = track.top() + (track.height() - h) * (scrollback.empty() ? 1.0 : 1.0 - double(scrolled) / double(scrollback.size()));
    return QRectF(track.left(), top, track.width(), h);
}

void TerminalView::paintScrollBar(QPainter &p) {
    // Part of the terminal: nothing while there is nothing to scroll back to; otherwise a rounded bar at the right
    // edge, always as wide and bright as when it is grabbed.
    if (scrollback.empty()) return;
    QRectF whole = thumb();
    constexpr double w = 7;
    QRectF t(whole.right() - 2 - w, whole.top() + 2, w, whole.height() - 4);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QColor thumb = FOREGROUND;
    thumb.setAlpha(80);
    p.setBrush(thumb);
    p.drawRoundedRect(t, w / 2, w / 2);
}

QRectF TerminalView::scrollTrack() const {
    return QRectF(width() - SCROLL_BAR + 1, scrollTop, SCROLL_BAR - 1, height() - scrollTop);
}

void TerminalView::scrollTo(double y) {
    QRectF track = scrollTrack(), t = thumb();
    double room = track.height() - t.height();
    if (room <= 0 || scrollback.empty()) return;
    double f = std::clamp((y - track.top() - dragOffset) / room, 0.0, 1.0);
    scrolled = int(std::lround((1.0 - f) * double(scrollback.size())));
    update();
}

void TerminalView::resizeEvent(QResizeEvent *) {
    fit();
    placeSearch();
}

void TerminalView::fit() {
    int c = std::max(2, (width() - PAD_X - SCROLL_BAR) / cellW);
    int r = std::max(1, (height() - PAD_Y - PAD_BOTTOM) / cellH);
    if (c == cols && r == rows) return;
    changeSize(c, r);
    vterm_screen_flush_damage(screen);
    hover = NameHit{};
    linkHover = LinkHit{};
    linkReady = false;
    // The matches are on lines that may have moved: found again, once the size is still.
    matches.clear();
    current = -1;
    if (searching()) searchAgain->start();
    emit resized(cols, rows);
    update();
}

// ── Keyboard ──

bool TerminalView::zoomKey(QKeyEvent *e) {
    // Ctrl (Cmd on a Mac), with or without Shift: "+" is Shift+= on many keyboards, a key of its own on others.
    // Ctrl+_ (Shift with the minus) is left to the shell: it is undo in bash.
    Qt::KeyboardModifiers m = e->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier);
    if (m != Qt::ControlModifier) return false;
    int px = std::clamp(lookPx + zoom, MIN_PX, MAX_PX), was = zoom;
    switch (e->key()) {
        case Qt::Key_Plus: case Qt::Key_Equal: zoom = std::min(MAX_PX, px + 1) - lookPx; break;
        case Qt::Key_Minus: zoom = std::max(MIN_PX, px - 1) - lookPx; break;
        case Qt::Key_0: zoom = 0; break;
        default: return false;
    }
    if (zoom != was) {
        applyFont();
        fit();
        update();
    }
    return true;
}

void TerminalView::keyPressEvent(QKeyEvent *e) {
    if (e->key() == Qt::Key_Control || e->key() == Qt::Key_Meta) {
        // Ctrl alone: the link under the mouse lights up; nothing goes to the shell.
        hoverLink(mapFromGlobal(QCursor::pos()), e->modifiers());
        return;
    }
    if (zoomKey(e)) return;
    Qt::KeyboardModifiers m = e->modifiers();
#ifdef Q_OS_MACOS
    if (m & Qt::ControlModifier) {
        if (e->key() == Qt::Key_F) openSearch();
        else if (e->key() == Qt::Key_C) copy(true);
        else if (e->key() == Qt::Key_V) paste(QApplication::clipboard()->text(QClipboard::Clipboard));
        else e->ignore();  // the app's shortcuts
        return;
    }
#else
    bool ctrlShift = (m & Qt::ControlModifier) && (m & Qt::ShiftModifier);
    // Copy and paste as in the Linux terminals; Ctrl+C stays the interrupt.
    if (ctrlShift && e->key() == Qt::Key_C) { copy(true); return; }
    if (ctrlShift && e->key() == Qt::Key_F) { openSearch(); return; }
    if ((ctrlShift && e->key() == Qt::Key_V) || ((m & Qt::ShiftModifier) && e->key() == Qt::Key_Insert)) {
        paste(QApplication::clipboard()->text(QClipboard::Clipboard));
        return;
    }
#endif
    if ((m & Qt::ShiftModifier) && (e->key() == Qt::Key_PageUp || e->key() == Qt::Key_PageDown)) {
        int step = e->key() == Qt::Key_PageUp ? rows - 1 : -(rows - 1);
        scrolled = std::clamp(scrolled + step, 0, int(scrollback.size()));
        update();
        return;
    }

    if (ended()) {
        // Nothing typed goes anywhere: Enter connects again.
        if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
            scrolled = 0;
            emit reconnectRequested();
        }
        return;
    }
    VTermModifier mod = modifiers(m);
    VTermKey key = VTERM_KEY_NONE;
    switch (e->key()) {
        case Qt::Key_Return: case Qt::Key_Enter: key = VTERM_KEY_ENTER; break;
        case Qt::Key_Tab: key = VTERM_KEY_TAB; break;
        case Qt::Key_Backtab: key = VTERM_KEY_TAB; mod = VTermModifier(mod | VTERM_MOD_SHIFT); break;
        case Qt::Key_Backspace: key = VTERM_KEY_BACKSPACE; break;
        case Qt::Key_Escape: key = VTERM_KEY_ESCAPE; break;
        case Qt::Key_Up: key = VTERM_KEY_UP; break;
        case Qt::Key_Down: key = VTERM_KEY_DOWN; break;
        case Qt::Key_Left: key = VTERM_KEY_LEFT; break;
        case Qt::Key_Right: key = VTERM_KEY_RIGHT; break;
        case Qt::Key_Insert: key = VTERM_KEY_INS; break;
        case Qt::Key_Delete: key = VTERM_KEY_DEL; break;
        case Qt::Key_Home: key = VTERM_KEY_HOME; break;
        case Qt::Key_End: key = VTERM_KEY_END; break;
        case Qt::Key_PageUp: key = VTERM_KEY_PAGEUP; break;
        case Qt::Key_PageDown: key = VTERM_KEY_PAGEDOWN; break;
        default:
            if (e->key() >= Qt::Key_F1 && e->key() <= Qt::Key_F12) key = VTermKey(VTERM_KEY_FUNCTION(e->key() - Qt::Key_F1 + 1));
    }
    scrolled = 0;
    if (key != VTERM_KEY_NONE) {
        vterm_keyboard_key(vt, key, mod);
        return;
    }
    // Ctrl+letter: libvterm turns the letter into its control code (Ctrl+C is 0x03).
    if ((m & CONTROL) && e->key() >= Qt::Key_A && e->key() <= Qt::Key_Z) {
        vterm_keyboard_unichar(vt, uint32_t('a' + (e->key() - Qt::Key_A)), VTermModifier(mod & ~VTERM_MOD_SHIFT));
        return;
    }
    QString text = e->text();
    if (text.isEmpty()) return;
    // Shift is already in the character itself.
    VTermModifier charMod = VTermModifier(mod & ~VTERM_MOD_SHIFT);
#ifdef Q_OS_MACOS
    // Option types characters on a Mac (@ # [ ] { } on many layouts): what it typed goes as it is, not as Esc + it.
    charMod = VTermModifier(charMod & ~VTERM_MOD_ALT);
#endif
    for (char32_t c : text.toUcs4()) {
        if (c < 0x20 && !(m & CONTROL)) continue;
        vterm_keyboard_unichar(vt, uint32_t(c), charMod);
    }
}

// ── Mouse for the programs that ask for it ──

bool TerminalView::mouseForProgram(const QMouseEvent *e) const {
    if (mouseMode == VTERM_PROP_MOUSE_NONE || (e->modifiers() & Qt::ShiftModifier)) return false;
    return e->position().x() < width() - SCROLL_BAR || e->position().y() < scrollTop;
}

VTermPos TerminalView::cellUnder(const QPointF &p) const {
    int row = std::clamp(int(std::floor((p.y() - PAD_Y) / cellH)), 0, rows - 1);
    int col = std::clamp(int(std::floor((p.x() - PAD_X) / cellW)), 0, cols - 1);
    return VTermPos{row, col};
}

QPoint TerminalView::pixelOf(int row, int col) const {
    return QPoint(PAD_X + col * cellW + cellW / 2, PAD_Y + row * cellH + cellH / 2);
}

void TerminalView::toProgram(const std::function<void()> &make) {
    // Mouse reports and the wheel's arrows are about this terminal's screen: never to the other parts of a synced tab.
    toThisShell = true;
    make();
    toThisShell = false;
}

void TerminalView::programButton(QMouseEvent *e, bool pressed) {
    int button = e->button() == Qt::LeftButton ? 1 : e->button() == Qt::MiddleButton ? 2 : e->button() == Qt::RightButton ? 3 : 0;
    if (!button) return;
    if (pressed) programHeld |= e->button();
    else programHeld &= ~e->button();
    VTermPos at = cellUnder(e->position());
    VTermModifier mod = modifiers(e->modifiers());
    scrolled = 0;
    toProgram([&] {
        // The position first: libvterm reports a button where the mouse last was.
        vterm_mouse_move(vt, at.row, at.col, mod);
        vterm_mouse_button(vt, button, pressed, mod);
    });
}

// ── Mouse: scrolling back, selecting, the middle button pastes ──

void TerminalView::wheelEvent(QWheelEvent *e) {
    // To the program: as buttons 4 and 5 if it asked for the mouse; as arrows on the alternate screen (less, man,
    // vim), where there is no scrollback to go through. Shift keeps the wheel on the scrollback.
    bool shift = e->modifiers() & Qt::ShiftModifier;
    int delta = e->angleDelta().y() ? e->angleDelta().y() : e->angleDelta().x();
    if (!shift && (mouseMode != VTERM_PROP_MOUSE_NONE || altScreen)) {
        wheelRest += delta;
        int notches = wheelRest / 120;
        wheelRest -= notches * 120;
        if (!notches) return;
        bool up = notches > 0;
        VTermPos at = cellUnder(e->position());
        VTermModifier mod = modifiers(e->modifiers());
        scrolled = 0;
        toProgram([&] {
            if (mouseMode != VTERM_PROP_MOUSE_NONE) {
                vterm_mouse_move(vt, at.row, at.col, mod);
                for (int i = 0; i < std::abs(notches); i++) vterm_mouse_button(vt, up ? 4 : 5, true, mod);
            } else {
                for (int i = 0; i < 3 * std::abs(notches); i++) vterm_keyboard_key(vt, up ? VTERM_KEY_UP : VTERM_KEY_DOWN, VTERM_MOD_NONE);
            }
        });
        return;
    }
    int steps = delta / 40;
    scrolled = std::clamp(scrolled + steps, 0, int(scrollback.size()));
    update();
}

TerminalView::Point TerminalView::pointAt(const QPoint &p) const {
    int r = std::clamp((p.y() - PAD_Y) / cellH, 0, rows - 1);
    int c = std::clamp((p.x() - PAD_X + cellW / 2) / cellW, 0, cols);
    return {firstShownLine() + r, c};
}

void TerminalView::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton && endedRect().contains(e->pos())) {
        emit reconnectRequested();
        return;
    }
    if (e->button() == Qt::LeftButton && bottomRect().contains(e->pos())) {
        scrolled = 0;
        update();
        return;
    }
    pressedLink.clear();
    if (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ControlModifier)) {
        LinkHit h = linkAt(pointAt(e->pos()));
        QUrl url(h.url);
        if (opens(url)) {
            QDesktopServices::openUrl(url);
            return;
        }
    }
    // A plain click on a link opens it once the button is let go without dragging: a drag from it still selects.
    if (e->button() == Qt::LeftButton && !(e->modifiers() & Qt::ShiftModifier) && mouseMode == VTERM_PROP_MOUSE_NONE
        && e->pos().x() < width() - SCROLL_BAR) {
        LinkHit h = linkAt(pointAt(e->pos()));
        if (opens(QUrl(h.url))) pressedLink = h.url;
    }
    if (mouseForProgram(e)) {
        programButton(e, true);
        return;
    }
    if (e->button() == Qt::MiddleButton) {
        paste(QApplication::clipboard()->text(QClipboard::Selection));
        return;
    }
    if (e->button() != Qt::LeftButton) return;
    if (e->pos().x() >= width() - SCROLL_BAR && e->pos().y() >= scrollTop) {
        QRectF t = thumb();
        dragging = true;
        dragOffset = t.contains(e->pos()) ? e->pos().y() - t.top() : t.height() / 2;
        scrollTo(e->pos().y());
        return;
    }
    Point at = pointAt(e->pos());
    // A third click soon after a double click on the same line: the whole line.
    if (lastDouble.isValid() && lastDouble.elapsed() < QApplication::doubleClickInterval() && at.line == doubleLine) {
        lastDouble.invalidate();
        selStart = {at.line, 0};
        selEnd = {at.line, cols};
        copy(false);
        update();
        return;
    }
    selecting = true;
    selStart = selEnd = at;
    update();
}

void TerminalView::mouseMoveEvent(QMouseEvent *e) {
    if (dragging) { scrollTo(e->pos().y()); return; }
    if (!e->buttons()) {
        hoverLink(e->pos(), e->modifiers());
        // Ready to open: the motion is not the program's. Only underlined: it still is.
        if (linkReady) return;
    }
    if (programHeld || (!selecting && mouseForProgram(e))) {
        // An arrow, as over any program's window: no text to select here without Shift.
        if (QWidget::cursor().shape() != Qt::ArrowCursor) setCursor(Qt::ArrowCursor);
        if (hover.line >= 0) {
            hover = NameHit{};
            update();
        }
        VTermPos at = cellUnder(e->position());
        VTermModifier mod = modifiers(e->modifiers());
        // libvterm sends it only if the program wants moves (or drags, with a button down), once per cell.
        toProgram([&] { vterm_mouse_move(vt, at.row, at.col, mod); });
        return;
    }
    if (!(e->buttons() & Qt::LeftButton)) {
        // The names of an ls are underlined under the mouse, with a hand: a double click opens them.
        // On the scroll bar the hand too: it is clicked and dragged, not selected.
        bool onBar = e->pos().x() >= width() - SCROLL_BAR && e->pos().y() >= scrollTop;
        NameHit h = typesCommands && e->pos().x() < width() - SCROLL_BAR ? nameAt(pointAt(e->pos())) : NameHit{};
        if (h.line >= 0 && !shellReady(h.line)) h = NameHit{};
        if (h.line != hover.line || h.from != hover.from) {
            hover = h;
            update();
        }
        Qt::CursorShape shape = onBar || h.line >= 0 || bottomRect().contains(e->pos()) ? Qt::PointingHandCursor : Qt::IBeamCursor;
        if (QWidget::cursor().shape() != shape) setCursor(shape);
    }
    if (!selecting) return;
    selEnd = pointAt(e->pos());
    update();
}

void TerminalView::mouseReleaseEvent(QMouseEvent *e) {
    if (programHeld & e->button()) {
        programButton(e, false);
        return;
    }
    if (dragging) { dragging = false; update(); return; }
    if (e->button() != Qt::LeftButton || !selecting) return;
    selecting = false;
    selEnd = pointAt(e->pos());
    if (!pressedLink.isEmpty()) {
        QString url;
        url.swap(pressedLink);
        if (selStart == selEnd && linkAt(selEnd).url == url) {
            QDesktopServices::openUrl(QUrl(url));
            update();
            return;
        }
    }
    // Selected text becomes the primary selection, as in every Linux terminal.
    if (!(selStart == selEnd)) copy(false);
    update();
}

void TerminalView::mouseDoubleClickEvent(QMouseEvent *e) {
    // The second press of a double click: the program counts the clicks itself.
    if (mouseForProgram(e)) {
        programButton(e, true);
        return;
    }
    Point p = pointAt(e->pos());
    if (typesCommands && e->button() == Qt::LeftButton) {
        NameHit h = nameAt(p);
        if (h.line >= 0 && shellReady(h.line)) {
            selStart = selEnd;
            emit nameDoubleClicked(h.name, h.command, e->globalPosition().toPoint());
            return;
        }
        // On the empty space at the prompt: the shell lists its folder.
        if (scrolled == 0 && p.line >= int(scrollback.size()) + cursor.row && shellReady()) {
            typeCommand("ls");
            return;
        }
    }
    lastDouble.start();
    doubleLine = p.line;
    // A word: the run of non-blank characters under the mouse.
    auto blank = [&](int col) {
        VTermScreenCell c = cellAt(p.line, col);
        return c.chars[0] == 0 || c.chars[0] == ' ';
    };
    int col = std::min(p.col, cols - 1);
    if (blank(col)) return;
    int from = col, to = col;
    while (from > 0 && !blank(from - 1)) from--;
    while (to < cols - 1 && !blank(to + 1)) to++;
    selStart = {p.line, from};
    selEnd = {p.line, to + 1};
    copy(false);
    update();
}

QString TerminalView::textBetween(Point a, Point b) const {
    if (b < a) std::swap(a, b);
    QString out;
    for (int line = a.line; line <= b.line; line++) {
        int from = line == a.line ? a.col : 0, to = line == b.line ? b.col : cols;
        QString l;
        for (int col = from; col < to; col++) {
            VTermScreenCell c = cellAt(line, col);
            if (c.chars[0] == 0) l += QLatin1Char(' ');
            else for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && c.chars[i]; i++) l += QString::fromUcs4(reinterpret_cast<const char32_t *>(&c.chars[i]), 1);
            if (c.width > 1) col += c.width - 1;
        }
        while (l.endsWith(QLatin1Char(' '))) l.chop(1);
        out += l;
        if (line < b.line) out += QLatin1Char('\n');
    }
    return out;
}

void TerminalView::copy(bool clipboard) {
    QString t = textBetween(selStart, selEnd);
    if (t.isEmpty()) return;
    QApplication::clipboard()->setText(t, QClipboard::Selection);
    if (clipboard) QApplication::clipboard()->setText(t, QClipboard::Clipboard);
}

void TerminalView::paste(QString text) {
    if (text.isEmpty()) return;
    if (mayPaste && (text.contains('\n') || text.contains('\r'))) {
        // A dialog may be open for long: the terminal can be gone when it closes.
        QPointer<TerminalView> alive(this);
        if (!mayPaste(text) || !alive) return;
    }
    // No control characters from the clipboard (an ESC could end bracketed paste and type commands); new lines as Enter.
    QString clean;
    for (QChar c : text) {
        ushort u = c.unicode();
        if (u == '\n') clean += QLatin1Char('\r');
        else if (u == '\t' || u == '\r' || (u >= 0x20 && u != 0x7f && !(u >= 0x80 && u < 0xa0))) clean += c;
    }
    scrolled = 0;
    // libvterm adds the bracketed paste marks when the shell asked for them.
    vterm_keyboard_start_paste(vt);
    for (char32_t c : clean.toUcs4()) vterm_keyboard_unichar(vt, uint32_t(c), VTERM_MOD_NONE);
    vterm_keyboard_end_paste(vt);
}

void TerminalView::insertLine(const QString &text) {
    QString line;
    for (QChar c : text)
        if (c.category() != QChar::Other_Control) line += c;
    paste(line);
}

void TerminalView::pasteClipboard() {
    paste(QApplication::clipboard()->text(QClipboard::Clipboard));
}

QPoint TerminalView::whereIs(const QString &text) const {
    for (int r = rows - 1; r >= 0; r--) {
        qsizetype x = lineText(firstShownLine() + r).indexOf(text);
        if (x >= 0) return {PAD_X + int((x + text.size() / 2.0) * cellW), PAD_Y + r * cellH + cellH / 2};
    }
    return {-1, -1};
}

QString TerminalView::lineText(int line) const {
    return textBetween({line, 0}, {line, cols});
}

/** Is line y in the output of an ls? Walk back up to the prompt that produced it. */
bool TerminalView::inLsOutput(int y) const {
    if (PROMPT.match(lineText(y)).hasMatch()) return false;
    for (int i = y - 1, n = 0; i >= 0 && n < 300; i--, n++) {
        auto m = PROMPT.match(lineText(i));
        if (m.hasMatch()) {
            QString command = m.captured(1).trimmed();
            command.remove(CD_THEN);
            return command.isEmpty() || LS.match(command).hasMatch();
        }
    }
    return false;
}

/** The command whose output line y is in: the one on the prompt above it. */
QString TerminalView::commandOf(int y) const {
    for (int i = y - 1, n = 0; i >= 0 && n < 300; i--, n++) {
        auto m = PROMPT.match(lineText(i));
        if (m.hasMatch()) return m.captured(1).trimmed();
    }
    return QString();
}

/**
 * The shell waits for a command: the cursor line is a prompt with nothing typed after it, and no full-screen
 * program runs. With `y` (the line of a clicked name) the name must come from the last command, or from an
 * older ls at the same prompt as the current one (same user, host and folder).
 */
bool TerminalView::shellReady(int y) const {
    if (altScreen) return false;
    int cursorLine = int(scrollback.size()) + cursor.row;
    QString now = lineText(cursorLine);
    auto m = PROMPT.match(now);
    if (!m.hasMatch() || !m.captured(1).trimmed().isEmpty()) return false;
    if (y < 0) return true;
    if (y >= cursorLine) return false;
    bool last = true;
    for (int j = y + 1; j < cursorLine && last; j++)
        if (PROMPT.match(lineText(j)).hasMatch()) last = false;
    if (last) return true;
    auto promptOf = [](const QString &line, const QRegularExpressionMatch &x) { return line.left(line.size() - x.captured(1).size()).trimmed(); };
    for (int i = y - 1, n = 0; i >= 0 && n < 300; i--, n++) {
        QString t = lineText(i);
        auto p = PROMPT.match(t);
        if (p.hasMatch()) return promptOf(t, p) == promptOf(now, m);
    }
    return false;
}

TerminalView::NameHit TerminalView::nameAt(Point p) const {
    NameHit hit;
    if (altScreen || p.line >= int(scrollback.size()) + rows || !inLsOutput(p.line)) return hit;
    QString t = lineText(p.line);
    auto found = [&](const QString &name, int from) {
        if (name.isEmpty() || from < 0 || p.col < from || p.col >= from + name.size()) return false;
        // xterm puts in the word the ':' of "ls -R" and the marks of "ls -F"; ls quotes names with special characters.
        QString n = name;
        n.remove(QRegularExpression("[:*@=|]+$"));
        if (n.size() > 1 && (n[0] == '\'' || n[0] == '"') && n.back() == n[0]) n = n.mid(1, n.size() - 2);
        if (n.endsWith('/') && n.size() > 1) n.chop(1);
        for (QChar c : n)
            if (c.category() == QChar::Other_Control) return false;
        hit = {p.line, from, from + int(name.size()), n, commandOf(p.line)};
        return !n.isEmpty();
    };
    // ls -l: permissions, links, user, group, size, date... the name is the last part ("name -> target" for links).
    static const QRegularExpression longFormat(R"(^[-dlcbps][-rwxsStT]{9}[.+@]?\s+\d+\s+\S+\s+\S+\s+[\d,]+\s+\S+\s+\S+\s+\S+\s+(.+)$)");
    auto l = longFormat.match(t);
    if (l.hasMatch()) {
        QString name = l.captured(1).split(" -> ").first();
        found(name, int(l.capturedStart(1)));
        return hit;
    }
    if (QRegularExpression(R"(^totale?\s+\d)").match(t).hasMatch()) return hit;
    static const QRegularExpression word(R"('[^']*'|"[^"]*"|\S+)");
    for (auto it = word.globalMatch(t); it.hasNext();) {
        auto w = it.next();
        if (found(w.captured(0), int(w.capturedStart()))) return hit;
    }
    return NameHit{};
}

QString TerminalView::lsFolder(const QString &command) {
    QString c = command.trimmed();
    c.remove(CD_THEN);
    static const QRegularExpression words(R"('[^']*'|"[^"]*"|\S+)");
    QString only;
    bool first = true;
    for (auto it = words.globalMatch(c); it.hasNext(); first = false) {
        QString w = it.next().captured(0);
        if (first || w.startsWith('-')) continue;
        if (!only.isEmpty()) return QString();
        only = w;
    }
    if (only.size() > 1 && (only[0] == '\'' || only[0] == '"') && only.back() == only[0]) only = only.mid(1, only.size() - 2);
    return only;
}

bool TerminalView::typeCommand(const QString &c) {
    if (!typesCommands || !shellReady()) return false;
    emit command((" " + c + "\r").toUtf8());
    return true;
}

void TerminalView::hint(const QString &text, const QPoint &global) {
    QToolTip::showText(global + QPoint(12, 12), text, this, QRect(), 4000);
}

void TerminalView::currentFolder(std::function<void(const QString &)> then) {
    // Announced by the shell since the last command: nothing to type.
    if (!shellFolder.isNull() && shellReady()) {
        QString f = shellFolder;
        QTimer::singleShot(0, this, [then, f] { then(f); });
        return;
    }
    if (!typesCommands || onFolder || hiding || !shellReady()) {
        then(QString());
        return;
    }
    onFolder = then;
    reply.clear();
    hiding = true;
    hidden.clear();
    emit command(QByteArray(" printf '\\033]777;lemuri\\007'; printf '\\033]777;lemuri-pwd;%s\\007' \"$PWD\"\r"));
    // No mark within 2 seconds: everything is shown, so nothing is lost.
    QTimer::singleShot(2000, this, [this] {
        if (!hiding) return;
        hiding = false;
        QString all = hidden;
        hidden.clear();
        feed(all);
    });
    QTimer::singleShot(3000, this, [this] {
        if (!onFolder) return;
        auto r = std::move(onFolder);
        onFolder = nullptr;
        QString rest = reply;
        reply.clear();
        if (!rest.isEmpty()) feed(rest);
        r(QString());
    });
}

void TerminalView::contextMenuEvent(QContextMenuEvent *e) {
    // The right button went to the program that asked for the mouse; Shift+right click still opens the menu.
    if (e->reason() == QContextMenuEvent::Mouse && mouseMode != VTERM_PROP_MOUSE_NONE && !(e->modifiers() & Qt::ShiftModifier)
        && (e->pos().x() < width() - SCROLL_BAR || e->pos().y() < scrollTop))
        return;
    menuHit = nameAt(pointAt(e->pos()));
    if (menuHit.line >= 0 && !shellReady(menuHit.line)) menuHit = NameHit{};
    emit menuRequested(e->globalPos());
}

void TerminalView::dragEnterEvent(QDragEnterEvent *e) {
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void TerminalView::dropEvent(QDropEvent *e) {
    QStringList paths;
    for (const QUrl &u : e->mimeData()->urls())
        if (u.isLocalFile()) paths << u.toLocalFile();
    if (paths.isEmpty()) return;
    e->acceptProposedAction();
    // After the drop: the confirmation must not open during the drag.
    QTimer::singleShot(0, this, [this, paths] { emit filesDropped(paths); });
}

void TerminalView::setScrollTop(int px) {
    if (scrollTop == px) return;
    scrollTop = px;
    placeSearch();
    update();
}

void TerminalView::setGhost(bool on) {
    if (ghost == on) return;
    ghost = on;
    setAttribute(Qt::WA_OpaquePaintEvent, !on);
    update();
}

// ── Search ──
