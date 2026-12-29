#include "terminal/TerminalView.h"

#include <QTimer>

#include <algorithm>

// A new size: the lines the terminal had broken at its edge are joined and broken again at the new one, on the screen
// and in the scrollback. libvterm alone cuts them, for good; its own reflow leaves the scrollback as it is, and can
// abort the app (a long line in a short terminal) or read outside its buffer.

namespace {

/**
 * The scrolling region and the side margins are let go at a new size, as in xterm: libvterm keeps them past the edge
 * of a smaller screen, and then writes outside its memory. Programs set them again.
 */
const QByteArray NO_REGION = "\x1b[?69l\x1b[r";

}  // namespace

#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 3

namespace {

/** A cell kept as blank by libvterm: one with no text; the second half of a wide character is not. */
bool blank(const VTermScreenCell &c) { return c.chars[0] == 0; }

}  // namespace

void TerminalView::trimBlank(Line &l) {
    while (!l.empty() && blank(l.back()) && VTERM_COLOR_IS_DEFAULT_BG(&l.back().bg) && !l.back().attrs.reverse) l.pop_back();
}

TerminalView::Screenful TerminalView::takeScreen() {
    Screenful s;
    VTermState *state = vterm_obtain_state(vt);
    vterm_state_get_cursorpos(state, &s.cursor);
    s.cols = cols;
    s.rows = rows;
    s.lines.resize(size_t(rows));
    for (int row = 0; row < rows; row++) {
        Line &l = s.lines[size_t(row)];
        l.resize(size_t(cols));
        for (int col = 0; col < cols; col++) vterm_screen_get_cell(screen, VTermPos{row, col}, &l[size_t(col)]);
        trimBlank(l);
        l.wraps = row + 1 < rows && vterm_state_get_lineinfo(state, row + 1)->continuation;
    }
    s.joined = !scrollback.empty() && scrollback.back().wraps && vterm_state_get_lineinfo(state, 0)->continuation;
    // The links whose text was written over are gone: after the reflow it could not be told any more.
    for (const Link &l : links) {
        Point from{int(l.fromLine - dropped), l.fromCol}, to{int(l.toLine - dropped), l.toCol};
        if (from.line >= 0 && textBetween(from, to) == l.text) s.links.push_back(l);
    }
    return s;
}

void TerminalView::fill(const std::vector<Line> &lines, VTermPos at) {
    VTermState *state = vterm_obtain_state(vt);
    auto put = [this](const QByteArray &b) { vterm_input_write(vt, b.constData(), size_t(b.size())); };
    auto go = [&](int row, int col) {
        QByteArray to = "\x1b[" + QByteArray::number(row + 1) + ";" + QByteArray::number(col + 1) + "H";
        put(to);
        VTermPos p;
        vterm_state_get_cursorpos(state, &p);
        if (p.row == row && p.col == col) return;
        put("\x1b[?6l" + to);  // a program had the cursor count from its scrolling region
    };
    int before = 0, unused = 0;
    vterm_get_size(vt, &before, &unused);
    // libvterm writes whole cells in one way only: the lines it takes back from the scrollback when it grows. So it
    // grows by a whole screen, which comes in over the old one; the old one is erased, and the room it took goes.
    put("\x18");  // a sequence cut in half is dropped here, and resumed at the end
    pops = 0;
    filling = &lines;
    vterm_set_size(vt, before, cols);
    vterm_set_size(vt, before + rows, cols);
    put(NO_REGION);
    go(rows, 0);
    put("\x1b[J");
    go(at.row, at.col);
    vterm_set_size(vt, rows, cols);
    filling = nullptr;
    go(at.row, at.col);
    for (int row = 0; row < rows; row++) {
        // libvterm forgets at every resize which lines go on from the one above; it has no call to say it again.
        auto *info = const_cast<VTermLineInfo *>(vterm_state_get_lineinfo(state, row));
        info->continuation = row > 0 ? lines[size_t(row) - 1].wraps : !scrollback.empty() && scrollback.back().wraps;
    }
    resume();
}

void TerminalView::reflow(Screenful s) {
    std::vector<Line> old;
    old.reserve(scrollback.size() + s.lines.size());
    const int oldTop = int(scrollback.size());
    const int view = oldTop - scrolled;
    for (Line &l : scrollback) old.push_back(std::move(l));
    if (oldTop > 0) old.back().wraps = s.joined;
    for (Line &l : s.lines) old.push_back(std::move(l));

    // The blank rows under the text and the cursor are room, not lines.
    const int cursorLine = oldTop + s.cursor.row;
    int used = int(old.size());
    while (used - 1 > cursorLine && old[size_t(used) - 1].empty()) used--;
    const bool room = used < int(old.size());
    old.resize(size_t(used));
    old.back().wraps = false;

    // Where each old line starts in its whole line, and the first new line of that one; where each new line starts.
    std::vector<int> offset(old.size()), first(old.size()), starts;
    std::vector<Line> now;
    now.reserve(old.size());
    for (size_t i = 0; i < old.size();) {
        size_t end = i;
        int length = 0;
        const int head = int(now.size());
        for (;; end++) {
            offset[end] = length;
            first[end] = head;
            length += int(old[end].size());
            if (!old[end].wraps) break;
        }
        end++;
        if (end == i + 1 && length <= cols) {
            now.push_back(std::move(old[i]));  // most lines: as they are
            starts.push_back(0);
        } else {
            Line whole = std::move(old[i]);
            whole.reserve(size_t(length));
            for (size_t k = i + 1; k < end; k++) whole.insert(whole.end(), old[k].begin(), old[k].end());
            int at = 0;
            do {
                int to = std::min(at + cols, length);
                // A wide character is not cut in half: it goes whole on the next line.
                if (to < length && to - at > 1 && whole[size_t(to) - 1].width == 2) to--;
                Line part;
                part.assign(whole.begin() + at, whole.begin() + to);
                part.wraps = to < length;
                now.push_back(std::move(part));
                starts.push_back(at);
                at = to;
            } while (at < length);
        }
        // The cursor just after a text that fills its last line: at the start of the next one.
        if (cursorLine >= int(i) && cursorLine < int(end) && offset[size_t(cursorLine)] + s.cursor.col == length && length - starts.back() == cols) {
            now.back().wraps = true;
            now.push_back(Line{});
            starts.push_back(length);
        }
        i = end;
    }

    const int total = int(now.size());
    auto moved = [&](Point p) -> Point {
        if (p.line < 0) return p;
        if (p.line >= used) return {total + p.line - used, p.col};
        int at = offset[size_t(p.line)] + p.col, line = first[size_t(p.line)];
        while (line + 1 < total && starts[size_t(line) + 1] > 0 && starts[size_t(line) + 1] <= at) line++;
        return {line, at - starts[size_t(line)]};
    };

    Point cursorAt = moved({cursorLine, s.cursor.col});
    // With room under the text (after a clear) the screen starts where it did; otherwise its foot stays at the foot.
    int top = room ? moved({oldTop, 0}).line : total - rows;
    top = std::max({top, total - rows, 0});
    top = std::min(top, cursorAt.line);

    auto movedLink = [&](Link l) {
        Point from = moved({int(l.fromLine - dropped), l.fromCol}), to = moved({int(l.toLine - dropped), l.toCol});
        l.fromLine = from.line + dropped;
        l.fromCol = from.col;
        l.toLine = to.line + dropped;
        l.toCol = to.col;
        return l;
    };
    links.clear();
    for (const Link &l : s.links) links.push_back(movedLink(l));
    if (linkOpen) opening = movedLink(opening);
    selStart = moved(selStart);
    selEnd = moved(selEnd);
    int viewAt = moved({view, 0}).line;

    // Not trimmed to the setting here: a terminal narrow for a moment would lose its oldest lines.
    scrollback.assign(std::make_move_iterator(now.begin()), std::make_move_iterator(now.begin() + top));
    std::vector<Line> shown(std::make_move_iterator(now.begin() + top), std::make_move_iterator(now.begin() + std::min(total, top + rows)));
    shown.resize(size_t(rows));
    scrolled = scrolled > 0 ? std::clamp(top - viewAt, 0, top) : 0;
    fill(shown, VTermPos{cursorAt.line - top, std::clamp(cursorAt.col, 0, cols - 1)});

    for (Link &l : links) l.text = textBetween({int(l.fromLine - dropped), l.fromCol}, {int(l.toLine - dropped), l.toCol});
}

void TerminalView::changeSize(int newCols, int newRows) {
    if (altScreen) {
        // A full screen program draws itself again. The shell's screen, underneath, waits as it was (see feed()).
        cols = newCols;
        rows = newRows;
        holding = below.has_value();
        vterm_set_size(vt, rows, cols);
        holding = false;
        noRegion();
        return;
    }
    below.reset();
    Screenful s = takeScreen();
    // The cursor on the last column may be waiting to go to the next line: libvterm tells only when it gets wider.
    const std::vector<Line> none;
    filling = &none;
    vterm_set_size(vt, rows, cols + 1);
    filling = nullptr;
    VTermPos p;
    vterm_state_get_cursorpos(vterm_obtain_state(vt), &p);
    s.cursor.col = p.col;
    cols = newCols;
    rows = newRows;
    reflow(std::move(s));
}

#else

// libvterm 0.1 (Debian 12) does not say which lines go on from the one above: they stay as libvterm leaves them.
void TerminalView::changeSize(int newCols, int newRows) {
    const bool smaller = newCols < cols || newRows < rows;
    cols = newCols;
    rows = newRows;
    vterm_set_size(vt, rows, cols);
    // Only then may they be past the edge. Otherwise the cursor stays as it is, waiting at the end of a full line too.
    if (smaller) noRegion();
}

#endif

void TerminalView::noRegion() {
    VTermPos p;
    vterm_state_get_cursorpos(vterm_obtain_state(vt), &p);
    const QByteArray b = "\x18" + NO_REGION + "\x1b[" + QByteArray::number(p.row + 1) + ";" + QByteArray::number(p.col + 1) + "H";
    vterm_input_write(vt, b.constData(), size_t(b.size()));
    resume();
}

void TerminalView::resume() {
    vterm_input_write(vt, "\x18", 1);
    guard = SequenceGuard{};
    const std::vector<SequenceGuard::Found> found = guard.find(unfinished, 0);
    // Neither what the guard drops nor the control characters in the middle, which libvterm obeyed the first time.
    QByteArray again;
    size_t next = 0;
    for (qsizetype i = 0; i < unfinished.size(); i++) {
        while (next < found.size() && found[next].end <= i) next++;
        if (next < found.size() && found[next].at <= i) continue;
        const auto c = static_cast<unsigned char>(unfinished[i]);
        if ((c >= 0x20 && c != 0x7f) || c == 0x1b) again += char(c);
    }
    vterm_input_write(vt, again.constData(), size_t(again.size()));
}

bool TerminalView::SequenceGuard::sequence(unsigned char c) {
    if (in == In::Leader && c >= 0x3c && c <= 0x3f) {
        plain = false;
        return false;
    }
    if (in == In::Leader) in = In::Arguments;
    if (in == In::Arguments && c >= '0' && c <= '9') {
        if (arguments == 1) count = std::min(count * 10 + (c - '0'), 100000);
        return arguments > MAX_ARGUMENTS;
    }
    if (in == In::Arguments && (c == ';' || c == ':')) {
        arguments = std::min(arguments + 1, MAX_ARGUMENTS + 1);
        return arguments > MAX_ARGUMENTS;
    }
    if (c >= 0x20 && c <= 0x2f) {
        in = In::Intermediates;
        plain = false;
        return false;
    }
    in = In::Text;  // the final character, or one that does not belong here
    return false;
}

std::vector<TerminalView::SequenceGuard::Found> TerminalView::SequenceGuard::find(const QByteArray &b, qsizetype from) {
    std::vector<Found> found;
    if (in == In::Text || from == 0) start = -1;
    for (qsizetype i = from; i < b.size(); i++) {
        if (in == In::Text) {
            i = b.indexOf('\x1b', i);
            if (i < 0) break;
        }
        const auto c = static_cast<unsigned char>(b[i]);
        const bool string = in == In::String || in == In::StringEscape;
        // Between the ESC and the "\\" that end a string: libvterm would take one from a length of 0.
        if (in == In::StringEscape && (c < 0x20 || c == 0x7f) && c != '\a' && c != 0x18 && c != 0x1a && c != 0x1b) {
            found.push_back({i, i + 1, 0});
            continue;
        }
        if (c == 0x00 || c == 0x7f) continue;
        if (c == 0x18 || c == 0x1a) in = In::Text;
        else if (c == 0x1b) {
            // One inside a string goes with it, as long as it may still end it.
            if (!string) start = i;
            in = in == In::String || (string && !OLD_PARSER) ? In::StringEscape : In::Escape;
            intermediate = false;
        } else if (c < 0x20) {
            if (OLD_PARSER && in == In::StringEscape) continue;
            if (c == '\a' && in == In::StringEscape) {
                // The string is over, the ESC is not: what follows is read after it.
                in = In::Escape;
                start = b.lastIndexOf('\x1b', i);
            } else if (c == '\a' && string) in = In::Text;
        } else if (!OLD_PARSER && (in == In::StringEscape || (in == In::Escape && intermediate))) {
            // ESC \ ends a string; any other sequence drops it, and "[" does not start one there. It does after a
            // character that is not ASCII, which drops the string and leaves the ESC waiting.
            if (c <= 0x2f || c >= 0x80) {
                if (in == In::StringEscape) start = b.lastIndexOf('\x1b', i);
                in = In::Escape;
                if (c <= 0x2f) intermediate = true;
            } else {
                in = In::Text;
                if (c == '8') found.push_back({i + 1, i + 1, CURSOR_BACK});
            }
        } else if (in == In::Escape || in == In::StringEscape) {
            if (c == '[') {
                in = In::Leader;
                plain = true;
                arguments = 1;
                count = 0;
            } else if (c == 'P') in = OLD_PARSER ? In::String : In::DcsCommand;
            else if (c == ']' || (!OLD_PARSER && (c == 'X' || c == '^' || c == '_'))) in = In::String;
            else if (c <= 0x2f || c >= 0x80) {
                in = In::Escape;
                if (c <= 0x2f) intermediate = true;
            } else {
                in = In::Text;
                if (c == '8') found.push_back({i + 1, i + 1, CURSOR_BACK});
            }
        } else if (in == In::DcsCommand) {
            if (c >= 0x40 && c < 0x7f) in = In::String;
        } else if (in != In::String) {
            if (sequence(c)) {
                if (!found.empty() && found.back().count == 0 && found.back().end == i) found.back().end++;
                else found.push_back({i, i + 1, 0});
            } else if (in == In::Text && c == 'b' && plain) found.push_back({i, i + 1, std::max(count, 1)});
            else if (in == In::Text && c == 'l') found.push_back({i + 1, i + 1, CURSOR_BACK});
        }
    }
    return found;
}

void TerminalView::repeatLast(int count) {
    VTermPos p;
    vterm_state_get_cursorpos(vterm_obtain_state(vt), &p);
    if (p.row < 0 || p.row >= rows || p.col <= 0 || p.col >= cols) return;
    const int sb = int(scrollback.size());
    // On the last column with a character there: the line is full, nothing more fits.
    if (p.col == cols - 1 && cellAt(sb + p.row, p.col).chars[0]) return;
    // The character is the one before the cursor; a wide one takes two cells, the second marked with -1.
    VTermScreenCell c = cellAt(sb + p.row, p.col - 1);
    if (c.chars[0] == uint32_t(-1) && p.col > 1) c = cellAt(sb + p.row, p.col - 2);
    if (c.chars[0] < 0x20 || c.chars[0] == uint32_t(-1)) return;
    QString one;
    for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && c.chars[i]; i++) one += QString::fromUcs4(reinterpret_cast<const char32_t *>(&c.chars[i]), 1);
    const QByteArray text = one.repeated(std::min(count, (cols - p.col) / std::max(1, int(c.width)))).toUtf8();
    vterm_input_write(vt, text.constData(), size_t(text.size()));
}

void TerminalView::toScreen(const QByteArray &bytes) {
    const QByteArray all = unfinished + bytes;
    qsizetype done = unfinished.size();
    const std::vector<SequenceGuard::Found> found = guard.find(all, done);
    const SequenceGuard atEnd = guard;  // a reflow on the way starts it again
    size_t next = 0;
    // Up to there. A saved cursor put back (ESC 8, the end of vim) may be past the edge of a screen made smaller since:
    // libvterm would then write outside its memory, so it is brought back inside before anything else. The guard says
    // where: the same sequence can be written in many ways ("?01049l", a control character in its middle).
    auto put = [&](qsizetype upTo) {
        while (done < upTo) {
            qsizetype end = upTo;
            const bool stop = next < found.size() && found[next].at < end;
            if (stop) end = found[next].at;
            if (end > done) vterm_input_write(vt, all.constData() + done, size_t(end - done));
            done = end;
            if (stop) {
                if (found[next].count > 0) {
                    vterm_input_write(vt, "\x18", 1);  // the sequence without its end: dropped
                    repeatLast(found[next].count);
                }
                done = found[next++].end;
            }
            VTermPos p;
            vterm_state_get_cursorpos(vterm_obtain_state(vt), &p);
            cursor = p;  // libvterm does not always tell when it brings it back itself
            if (p.row < rows && p.col < cols) continue;
            QByteArray to = "\x1b[" + QByteArray::number(std::min(p.row, rows - 1) + 1) + ";" + QByteArray::number(std::min(p.col, cols - 1) + 1) + "H";
            vterm_input_write(vt, to.constData(), size_t(to.size()));
        }
    };
#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 3
    // A full screen program comes (vim, less, htop): the shell's screen is kept, for a change of size meanwhile. When it
    // goes, that screen comes back at the size of now, before the shell writes on it.
    static const QByteArray SWITCH = "\x1b[?104";
    for (qsizetype i = all.indexOf(SWITCH); i >= 0; i = all.indexOf(SWITCH, i + 1)) {
        const qsizetype end = i + SWITCH.size() + 2;
        if (end > all.size()) break;
        const char mode = all[end - 2], how = all[end - 1];
        if ((mode != '7' && mode != '9') || (how != 'h' && how != 'l')) continue;
        if (how == 'h') {
            put(i);
            if (!altScreen) below = takeScreen();
        }
        put(end);
        if (how == 'l' && !altScreen && below) {
            Screenful s = std::move(*below);
            below.reset();
            if (s.cols != cols || s.rows != rows) {
                unfinished.clear();
                selStart = selEnd = Point{};
                reflow(std::move(s));
            }
        }
    }
#endif
    put(all.size());
    guard = atEnd;
    unfinished = guard.unfinished(all);
    guard.start = 0;
    if (unfinished.size() > 65536) unfinished.clear();  // a picture or the like: not worth keeping
}
