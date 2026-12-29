// The terminal: whatever a server, or a file shown with cat, writes to it, cut in pieces, with changes of size, the
// wheel and drawing in between.
#include "terminal/TerminalView.h"

#include <QApplication>
#include <QResizeEvent>
#include <QWheelEvent>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static int argc = 1;
    static char name[] = "FuzzTerminal", *argv[] = {name, nullptr};
    static QApplication *app = [] {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        auto *a = new QApplication(argc, argv);
        // The smallest scrollback, so that inputs this short reach its end too.
        TerminalView::setScrollback(TerminalView::MIN_SCROLLBACK);
        return a;
    }();
    TerminalView t;
    auto resize = [&t](int w, int h) {
        t.resize(w, h);
        QResizeEvent e(t.size(), t.size());
        QCoreApplication::sendEvent(&t, &e);
    };
    resize(400, 200);
    QByteArray piece;
    auto flush = [&] {
        if (!piece.isEmpty()) t.write(QString::fromUtf8(piece));
        piece.clear();
    };
    // Bytes that are never in UTF-8 are what the user does meanwhile.
    for (size_t i = 0; i < size; i++) {
        const uint8_t c = data[i];
        if (c < 0xf8) {
            piece += char(c);
            continue;
        }
        flush();
        if (c == 0xf8 && i + 2 < size) {
            resize(20 + data[i + 1] * 4, 10 + data[i + 2] * 2);
            i += 2;
        } else if (c == 0xf9 || c == 0xfa) {
            QWheelEvent e(QPointF(20, 20), QPointF(20, 20), {}, QPoint(0, c == 0xf9 ? 480 : -480), Qt::NoButton, Qt::ShiftModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(&t, &e);
        } else if (c == 0xfb) {
            t.grab();
        } else if (c == 0xfc) {
            t.resetModes();
        }
    }
    flush();
    t.grab();
    app->processEvents();
    return 0;
}
