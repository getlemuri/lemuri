#include "terminal/TerminalView.h"

#include <QRegularExpression>

// What programs ask of the terminal past the screen: the bell, notifications (OSC 9, 777). Never the clipboard:
// OSC 52 is left unanswered, so nothing on a server can change what is about to be pasted here.

#if VTERM_VERSION_MAJOR > 0 || VTERM_VERSION_MINOR >= 2
int TerminalView::onOsc(int command, VTermStringFragment frag, void *self) {
    // 8: links; 9 and 777: a notification.
    if (command != 8 && command != 9 && command != 777) return 0;
    auto *t = static_cast<TerminalView *>(self);
    if (frag.initial) t->oscPiece.clear();
    // A few kB at most: a longer one is cut, and opens or says nothing.
    if (t->oscPiece.size() < 8192) t->oscPiece.append(frag.str, qsizetype(frag.len));
    if (!frag.final) return 1;
    if (command == 8) t->osc8(t->oscPiece);
    else t->oscNotify(command, t->oscPiece);
    return 1;
}
#endif

int TerminalView::onBell(void *self) {
    emit static_cast<TerminalView *>(self)->bell();
    return 1;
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
