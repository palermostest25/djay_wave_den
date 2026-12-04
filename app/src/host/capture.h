// A picture of djay's own window, so Wave can show djay's waveform exactly as djay draws it (Windows).
#pragma once

#include <QImage>
#include <QString>

namespace wave::host {

// The whole of djay's main window, or a null image (with ``why``) when djay isn't running or can't be pictured.
QImage grabDjayWindow(QString *why = nullptr);

}  // namespace wave::host
