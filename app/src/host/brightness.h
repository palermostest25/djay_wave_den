#pragma once
// The screen's own brightness: a built-in panel (a Surface, a laptop) through Windows' WMI, an external monitor through
// its DDC/CI. Both read and write may take a moment: they run off the screen's thread.

#include <QFuture>

namespace wave::host::brightness {

// 0-100, or -1 when this screen has no brightness to set. ``window`` is Wave's (a native window handle).
QFuture<int> read(quintptr window);
QFuture<bool> write(quintptr window, int percent);

}  // namespace wave::host::brightness
