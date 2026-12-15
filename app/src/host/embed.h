// A window of another program shown as part of Wave, as Rekordbox Wave shows Rekordbox's windows: owned by Wave (it
// stays just above Wave and moves with it), without its own frame, filling one of Wave's pages. Used for Windows' Wi-Fi
// settings, so the DJ never sees the desktop. Windows only; elsewhere nothing is found.
#pragma once

#include <QRect>
#include <QString>

#include <optional>

namespace wave::host::embed {

struct Embedded { quintptr hwnd = 0; qint64 style = 0, exStyle = 0, owner = 0; };

// Windows' Settings app's window (SystemSettings.exe, in its frame), 0 while there is none on screen.
quintptr settingsWindow();
// ``rect`` in physical pixels inside Wave's window (its client area).
std::optional<Embedded> take(quintptr hwnd, quintptr wave, const QRect &rect);
void place(quintptr hwnd, quintptr wave, const QRect &rect);
bool alive(quintptr hwnd);               // still there and drawn (not hidden, not cloaked)
QString describe(quintptr hwnd);          // for the log: class, title, where, hidden or cloaked
void giveBack(const Embedded &embedded); // its frame and owner as they were
void close(quintptr hwnd);               // as its own close button

}  // namespace wave::host::embed
