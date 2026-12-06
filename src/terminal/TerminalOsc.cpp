#include "terminal/TerminalView.h"
#include "terminal/TerminalParts.h"
#include "app/tools/Texts.h"

#include <QApplication>
#include <QClipboard>
#include <QRegularExpression>

// What programs ask of the terminal past the screen: the bell, the clipboard (OSC 52), notifications (OSC 9, 777).

namespace {
/** Whether programs on the server may write the clipboard (OSC 52), from the settings. */
bool programsCopy = true;
}  // namespace

void TerminalView::setProgramsCopy(bool on) {
    programsCopy = on;
}

#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 2
int TerminalView::onOsc(int command, VTermStringFragment frag, void *self) {
    // 8: links; 52: text for the clipboard; 9 and 777: a notification.
    if (command != 8 && command != 52 && command != 9 && command != 777) return 0;
    auto *t = static_cast<TerminalView *>(self);
    if (frag.initial) t->oscPiece.clear();
    // A link of a few kB at most; what is copied, up to a few MB (base64).
    qsizetype most = command == 52 ? 8 * 1024 * 1024 : 8192;
    if (t->oscPiece.size() < most) t->oscPiece.append(frag.str, qsizetype(frag.len));
    if (!frag.final) return 1;
    if (command == 8) t->osc8(t->oscPiece);
    else if (command == 52) t->osc52(t->oscPiece);
    else t->oscNotify(command, t->oscPiece);
    return 1;
}
#endif

int TerminalView::onBell(void *self) {
    emit static_cast<TerminalView *>(self)->bell();
    return 1;
}

#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 3
int TerminalView::onSelection(VTermSelectionMask mask, VTermStringFragment frag, void *self) {
    auto *t = static_cast<TerminalView *>(self);
    if (frag.initial) t->clipPiece.clear();
    if (t->clipPiece.size() < 6 * 1024 * 1024) t->clipPiece.append(frag.str, qsizetype(frag.len));
    if (frag.final) t->copyFromProgram(QString::fromUtf8(t->clipPiece), mask & (VTERM_SELECTION_CLIPBOARD | VTERM_SELECTION_SELECT),
                                       mask & VTERM_SELECTION_PRIMARY);
    return 1;
}
#endif

void TerminalView::copyFromProgram(const QString &text, bool clipboard, bool primary) {
    // Nothing (what was sent was not base64): the clipboard keeps what it had. Turned off in the settings, or a
    // terminal out of sight (another tab, the window behind others): a program there does not change what is about
    // to be pasted elsewhere. A copy in tmux or vim is made in the terminal in use.
    if (text.isEmpty() || !programsCopy) return;
    if (!isVisible() || !window()->isActiveWindow()) return;
    if (clipboard) QApplication::clipboard()->setText(text, QClipboard::Clipboard);
    if (primary && QApplication::clipboard()->supportsSelection()) QApplication::clipboard()->setText(text, QClipboard::Selection);
    // Said near the cursor: a copy in tmux or vim is otherwise silent.
    hint(T("terminal.copiedByProgram"), mapToGlobal(pixelOf(cursor.row, cursor.col)));
}

void TerminalView::osc52(const QByteArray &body) {
    // "targets;base64": c the clipboard, p the primary selection (several may be given); "?" asks to read it,
    // which is never answered: what is in the clipboard is not the server's business.
    qsizetype semi = body.indexOf(';');
    if (semi < 0) return;
    QByteArray targets = body.left(semi), data = body.mid(semi + 1);
    if (data == "?" || data.size() >= 8 * 1024 * 1024) return;
    auto decoded = QByteArray::fromBase64Encoding(data, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) return;
    // As libvterm 0.3 does it: no target is the clipboard.
    copyFromProgram(QString::fromUtf8(*decoded), targets.isEmpty() || targets.contains('c') || targets.contains('s'), targets.contains('p'));
}

void TerminalView::oscNotify(int command, const QByteArray &body) {
    QString text = QString::fromUtf8(body), title, message;
    if (command == 777) {
        // rxvt's "notify;title;body".
        QStringList parts = text.split(';');
        if (parts.size() < 2 || parts[0] != "notify") return;
        title = parts.value(1);
        message = parts.mid(2).join(';');
    } else {
        // "9;text" (iTerm2, Windows Terminal); "9;4;..." is ConEmu's progress, not a message.
        if (QRegularExpression("^\\d+;").match(text).hasMatch()) return;
        message = text;
    }
    auto clean = [](QString s) {
        s.remove(QRegularExpression("[\\x00-\\x1f\\x7f]"));
        return s.trimmed().left(300);
    };
    title = clean(title);
    message = clean(message);
    if (title.isEmpty() && message.isEmpty()) return;
    emit notified(title, message);
}
