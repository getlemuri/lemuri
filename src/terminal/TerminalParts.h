#pragma once

#include <QColor>

// What the parts of TerminalView (TerminalView.cpp, TerminalSearch.cpp, TerminalLinks.cpp, TerminalOsc.cpp) share.
namespace TerminalParts {
/** The scroll bar's width on the right, in pixels: no text, no links there. */
inline constexpr int SCROLL_BAR = 12;
}  // namespace TerminalParts
