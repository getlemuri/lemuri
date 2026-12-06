#include "terminal/TerminalView.h"
#include "terminal/TerminalParts.h"
#include "app/tools/Texts.h"
#include "widgets/look/Icons.h"
#include "widgets/look/Theme.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QTimer>
#include <QToolButton>

using TerminalParts::SCROLL_BAR;

// The search in the scrollback: its bar over the terminal, the matches, the steps between them.

namespace {
/** Enter, Shift+Enter, the arrows and Esc in the search field. */
class SearchKeys : public QObject {
public:
    SearchKeys(QObject *parent, std::function<void(int)> step, std::function<void()> close)
        : QObject(parent), step(std::move(step)), close(std::move(close)) {}

protected:
    bool eventFilter(QObject *, QEvent *e) override {
        if (e->type() != QEvent::KeyPress) return false;
        auto *k = static_cast<QKeyEvent *>(e);
        bool shift = k->modifiers() & Qt::ShiftModifier;
        switch (k->key()) {
            case Qt::Key_Return: case Qt::Key_Enter: step(shift ? -1 : 1); return true;
            case Qt::Key_F3: step(shift ? -1 : 1); return true;
            case Qt::Key_Up: step(1); return true;
            case Qt::Key_Down: step(-1); return true;
            case Qt::Key_Escape: close(); return true;
            default: return false;
        }
    }

private:
    std::function<void(int)> step;
    std::function<void()> close;
};
}  // namespace

bool TerminalView::searching() const {
    return searchBox && searchBox->isVisible();
}

void TerminalView::openSearch() {
    if (!searchBox) {
        searchBox = new QWidget(this);
        searchBox->setObjectName("termSearch");
        searchBox->setAttribute(Qt::WA_StyledBackground);
        Theme::style(searchBox, "#termSearch { background: @headPanel; border: 1px solid @edge; border-radius: 6px; }"
                                "QLineEdit { background: @control; color: @text; border: 1px solid @edge; border-radius: 4px; padding: 2px 6px; }"
                                "QLineEdit:focus { border-color: #3fbf8a; }"
                                "QLabel { color: @faint; background: transparent; }"
                                "QToolButton { color: @faint; background: transparent; border: 1px solid transparent; border-radius: 4px;"
                                " min-width: 22px; min-height: 22px; padding: 0; }"
                                "QToolButton:hover { background: @hover; color: @topText; }"
                                "QToolButton:checked { color: @topText; background: rgba(63, 191, 138, 0.22); border-color: #3fbf8a; }");
        auto *row = new QHBoxLayout(searchBox);
        row->setContentsMargins(6, 4, 4, 4);
        row->setSpacing(3);
        searchField = new QLineEdit;
        searchField->setPlaceholderText(T("terminal.search.placeholder"));
        searchField->setClearButtonEnabled(false);
        row->addWidget(searchField, 1);
        searchCount = new QLabel;
        searchCount->setMinimumWidth(52);
        searchCount->setAlignment(Qt::AlignCenter);
        row->addWidget(searchCount);
        auto button = [&](const QString &text, const QString &icon, const QString &tip, bool checkable) {
            auto *b = new QToolButton;
            if (icon.isEmpty()) b->setText(text);
            else b->setIcon(Icons::icon(icon, 13, Theme::faint));
            b->setToolTip(tip);
            b->setCheckable(checkable);
            b->setFocusPolicy(Qt::NoFocus);
            b->setCursor(Qt::PointingHandCursor);
            row->addWidget(b);
            return b;
        };
        matchCase = button("Aa", {}, T("terminal.search.case"), true);
        useRegex = button(".*", {}, T("terminal.search.regex"), true);
        QToolButton *up = button({}, "up", T("terminal.search.previous"), false);
        QToolButton *down = button({}, "down", T("terminal.search.next"), false);
        QToolButton *close = button({}, "close", T("terminal.search.close"), false);
        connect(searchField, &QLineEdit::textChanged, this, [this] { search(false); });
        connect(matchCase, &QToolButton::toggled, this, [this] { search(false); });
        connect(useRegex, &QToolButton::toggled, this, [this] { search(false); });
        connect(up, &QToolButton::clicked, this, [this] { step(1); });
        connect(down, &QToolButton::clicked, this, [this] { step(-1); });
        connect(close, &QToolButton::clicked, this, [this] { closeSearch(); });
        searchField->installEventFilter(new SearchKeys(searchField, [this](int by) { step(by); }, [this] { closeSearch(); }));
        // New output: the matches again, a moment after it stops pouring in.
        searchAgain = new QTimer(this);
        searchAgain->setSingleShot(true);
        searchAgain->setInterval(150);
        connect(searchAgain, &QTimer::timeout, this, [this] {
            if (searching()) search(true);
        });
    }
    // A selection on one line is what to look for.
    if (hasSelection() && selStart.line == selEnd.line) {
        QString picked = textBetween(selStart, selEnd).trimmed();
        if (!picked.isEmpty()) {
            if (useRegex->isChecked()) picked = QRegularExpression::escape(picked);
            searchField->setText(picked);
        }
    }
    bool wasOpen = searching();
    searchBox->show();
    searchBox->raise();
    placeSearch();
    searchField->setFocus();
    searchField->selectAll();
    if (!wasOpen) search(false);
}

void TerminalView::toggleSearch() {
    if (searching()) closeSearch();
    else openSearch();
}

void TerminalView::closeSearch() {
    if (!searchBox) return;
    searchBox->hide();
    matches.clear();
    current = -1;
    scrolled = 0;
    setFocus();
    update();
}

void TerminalView::placeSearch() {
    if (!searchBox) return;
    int w = std::min(400, width() - SCROLL_BAR - 16);
    int h = searchBox->sizeHint().height();
    // At the top right, under anything laid over the top of the terminal: the prompt at the foot stays in sight.
    searchBox->setGeometry(width() - SCROLL_BAR - 8 - w, scrollTop + 6, w, h);
}

void TerminalView::search(bool keep) {
    qint64 oldAt = current >= 0 ? matches[size_t(current)].line + dropped : -1;
    int oldFrom = current >= 0 ? matches[size_t(current)].from : 0;
    matches.clear();
    current = -1;
    QString what = searchField->text();
    bool exact = matchCase->isChecked();
    QRegularExpression re;
    bool valid = true;
    if (useRegex->isChecked() && !what.isEmpty()) {
        re = QRegularExpression(what, exact ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
        valid = re.isValid();
    }
    if (!what.isEmpty() && valid) {
        int total = int(scrollback.size()) + rows;
        std::vector<int> colOf;  // the column of each character of the line, and the end
        for (int line = 0; line < total; line++) {
            QString text = lineColumns(line, colOf);
            auto add = [&](qsizetype from, qsizetype length) {
                int end = from + length < qsizetype(colOf.size()) ? colOf[size_t(from + length)] : cols;
                // The last character's cell, wide or not, is in the match.
                if (end <= colOf[size_t(from)]) end = colOf[size_t(from)] + 1;
                matches.push_back({line, colOf[size_t(from)], end});
            };
            if (useRegex->isChecked()) {
                auto it = re.globalMatch(text);
                while (it.hasNext()) {
                    auto m = it.next();
                    if (m.capturedLength() > 0) add(m.capturedStart(), m.capturedLength());
                }
            } else {
                Qt::CaseSensitivity cs = exact ? Qt::CaseSensitive : Qt::CaseInsensitive;
                for (qsizetype at = text.indexOf(what, 0, cs); at >= 0; at = text.indexOf(what, at + what.size(), cs)) add(at, what.size());
            }
        }
    }
    if (!matches.empty()) {
        if (keep && oldAt >= 0) {
            // The same match, if it is still there; otherwise the first one after where it was.
            current = int(matches.size()) - 1;
            for (size_t i = 0; i < matches.size(); i++) {
                qint64 at = matches[i].line + dropped;
                if (at > oldAt || (at == oldAt && matches[i].from >= oldFrom)) {
                    current = int(i);
                    break;
                }
            }
        } else {
            // The last one at or above the bottom of the view: the newest the user can see, or the newest above it.
            int bottom = firstShownLine() + rows;
            current = 0;
            for (size_t i = 0; i < matches.size(); i++)
                if (matches[i].line < bottom) current = int(i);
        }
    }
    if (what.isEmpty()) searchCount->setText(QString());
    else if (!valid) searchCount->setText(T("terminal.search.invalid"));
    else if (matches.empty()) searchCount->setText(T("terminal.search.none"));
    else searchCount->setText(QString("%1/%2").arg(current + 1).arg(matches.size()));
    if (!keep) showCurrent();
    update();
}

void TerminalView::step(int by) {
    if (matches.empty()) return;
    int n = int(matches.size());
    // Up is older: towards the start of the list.
    current = ((current - by) % n + n) % n;
    searchCount->setText(QString("%1/%2").arg(current + 1).arg(n));
    showCurrent();
    update();
}

void TerminalView::showCurrent() {
    if (current < 0) return;
    int line = matches[size_t(current)].line, sb = int(scrollback.size());
    int first = firstShownLine();
    if (line >= first && line < first + rows) return;
    // In the middle of the view, if there is room.
    scrolled = std::clamp(sb - (line - rows / 2), 0, sb);
}

QString TerminalView::lineColumns(int line, std::vector<int> &colOf) const {
    QString text;
    colOf.clear();
    for (int col = 0; col < cols;) {
        VTermScreenCell c = cellAt(line, col);
        int w = std::max(1, int(c.width));
        if (c.chars[0] == 0) {
            text += QLatin1Char(' ');
            colOf.push_back(col);
        } else {
            for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && c.chars[i]; i++) {
                QString one = QString::fromUcs4(reinterpret_cast<const char32_t *>(&c.chars[i]), 1);
                text += one;
                for (int k = 0; k < one.size(); k++) colOf.push_back(col);
            }
        }
        col += w;
    }
    colOf.push_back(cols);
    return text;
}

int TerminalView::matchAt(int line, int col) const {
    auto it = std::lower_bound(matches.begin(), matches.end(), line, [](const Match &m, int l) { return m.line < l; });
    for (; it != matches.end() && it->line == line; ++it)
        if (col >= it->from && col < it->to) return int(it - matches.begin()) == current ? 2 : 1;
    return 0;
}

// ── Links ──
