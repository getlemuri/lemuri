#include "terminal/TerminalView.h"
#include "terminal/TerminalParts.h"
#include "app/tools/Texts.h"

#include <QCursor>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QToolTip>
#include <QUrl>

using TerminalParts::SCROLL_BAR;

// Links: web addresses in the text and the ones programs mark (OSC 8), underlined under the mouse, opened by a click.

void TerminalView::osc8(const QByteArray &body) {
    // "params;URI": an empty URI closes the link opened before.
    qsizetype semi = body.indexOf(';');
    QString url = semi < 0 ? QString() : QString::fromUtf8(body.mid(semi + 1));
    VTermPos at;
    vterm_state_get_cursorpos(vterm_obtain_state(vt), &at);
    qint64 line = dropped + qint64(scrollback.size()) + at.row;
    if (linkOpen) {
        linkOpen = false;
        opening.toLine = line;
        opening.toCol = at.col;
        Point from{int(opening.fromLine - dropped), opening.fromCol}, to{int(line - dropped), at.col};
        opening.text = from < to ? textBetween(from, to) : QString();
        if (!opening.text.isEmpty()) {
            links.push_back(opening);
            if (links.size() > 2000) links.pop_front();
        }
    }
    if (url.isEmpty()) return;
    linkOpen = true;
    opening = Link{line, line, at.col, at.col, url, {}};
}

bool TerminalView::opens(const QUrl &url) {
    QString scheme = url.scheme().toLower();
    return url.isValid() && !url.host().isEmpty() && (scheme == "http" || scheme == "https" || scheme == "ftp");
}

TerminalView::LinkHit TerminalView::linkAt(Point p) const {
    // A link a program marked: the newest one there, if its text is still the one it was written on.
    for (auto it = links.rbegin(); it != links.rend(); ++it) {
        Point from{int(it->fromLine - dropped), it->fromCol}, to{int(it->toLine - dropped), it->toCol};
        if (from.line < 0 || p < from || !(p < to)) continue;
        if (textBetween(from, to) != it->text) continue;
        return {from, to, it->url};
    }
    // An address written in the text, on this line.
    static const QRegularExpression address(R"((?:https?|ftp)://[^\s<>"'`]+)", QRegularExpression::CaseInsensitiveOption);
    if (p.line < 0 || p.line >= int(scrollback.size()) + rows) return {};
    std::vector<int> colOf;
    QString text = lineColumns(p.line, colOf);
    for (auto it = address.globalMatch(text); it.hasNext();) {
        auto m = it.next();
        QString url = m.captured();
        // Not the punctuation after it, nor a bracket it sits in: "(see https://x.org/a)." is https://x.org/a.
        while (!url.isEmpty() && QString(".,;:!?'\"").contains(url.back())) url.chop(1);
        while (url.endsWith(')') && url.count('(') < url.count(')')) url.chop(1);
        while (url.endsWith(']') && url.count('[') < url.count(']')) url.chop(1);
        qsizetype start = m.capturedStart(), end = start + url.size();
        int from = colOf[size_t(start)], to = colOf[size_t(end)];
        if (to <= from) to = from + 1;
        if (p.col >= from && p.col < to) return {{p.line, from}, {p.line, to}, url};
    }
    return {};
}

void TerminalView::hoverLink(const QPoint &pos, Qt::KeyboardModifiers m) {
    // Under the mouse, a link is underlined at once; with Ctrl held it is ready to open (Ctrl+click), and the hand says so.
    LinkHit h;
    if (rect().contains(pos) && pos.x() < width() - SCROLL_BAR) {
        h = linkAt(pointAt(pos));
        if (!opens(QUrl(h.url))) h = LinkHit{};
    }
    // A click opens it, as in a browser; over a program that takes the mouse (htop, tmux) the click is the
    // program's, and Ctrl+click opens. With Shift, the mouse selects.
    bool plain = mouseMode == VTERM_PROP_MOUSE_NONE;
    bool ready = !h.url.isEmpty() && !(m & Qt::ShiftModifier) && (plain || (m & Qt::ControlModifier));
    if (h.url == linkHover.url && h.from == linkHover.from && ready == linkReady) return;
    bool moved = h.url != linkHover.url || h.from != linkHover.from;
    linkHover = h;
    linkReady = ready;
    setCursor(ready ? Qt::PointingHandCursor : mouseMode != VTERM_PROP_MOUSE_NONE ? Qt::ArrowCursor : Qt::IBeamCursor);
    if (h.url.isEmpty()) QToolTip::hideText();
    else if (moved) {
        // The address itself (what a program shows as the link's text may say something else), and how to open it.
#ifdef Q_OS_MACOS
        QString how = plain ? T("terminal.link.click") : T("terminal.link.openMac");
#else
        QString how = plain ? T("terminal.link.click") : T("terminal.link.open");
#endif
        QToolTip::showText(mapToGlobal(pos), h.url + "\n" + how, this);
    }
    update();
}

void TerminalView::keyReleaseEvent(QKeyEvent *e) {
    if (e->key() == Qt::Key_Control || e->key() == Qt::Key_Meta) hoverLink(mapFromGlobal(QCursor::pos()), e->modifiers());
    QWidget::keyReleaseEvent(e);
}

void TerminalView::leaveEvent(QEvent *e) {
    hoverLink(QPoint(-1, -1), Qt::NoModifier);
    QWidget::leaveEvent(e);
}
