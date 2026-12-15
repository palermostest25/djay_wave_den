#pragma once
// The screen's own brightness: a built-in panel (a Surface, a laptop) through Windows' WMI, an external monitor through
// its DDC/CI. Both run on one worker thread of their own, which keeps its WMI connection open: a drag on the slider is
// followed as fast as the screen takes it, the newest value always winning over ones not yet sent.

#include <QFuture>

namespace wave::host::brightness {

// 0-100, or -1 when this screen has no brightness to set. ``window`` is Wave's (a native window handle).
QFuture<int> read(quintptr window);
// Sets it soon, without waiting. Values sent faster than the screen takes them are skipped to the newest.
void write(quintptr window, int percent);

}  // namespace wave::host::brightness
