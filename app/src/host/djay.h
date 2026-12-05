// djay Pro on this computer: whether it runs, starting it, and handing it a track to load. On Windows djay is a
// Microsoft Store app (package 59BEBC1A.djay): Wave starts it as Windows does, through its app ID, and passing a
// file loads that file on a deck djay isn't playing (measured on the Windows probe: a running djay put the file on
// its stopped deck). On macOS "open -a" does the same (for testing).
#pragma once

#include <QString>

#include <cstdint>

namespace wave::host {

constexpr const char *kDjayPackageFamily = "59BEBC1A.djay_e3tqh12mt5rj6";

uint32_t djayPid();           // the running djay, 0 if none
bool processRunning(const char *exe);   // by its file name, "rekordbox.exe"
bool djayInstalled();         // for this account (Store apps are installed per account)
bool closeDjay();             // asks djay's window to close, as its own X does; false if there is none
QString djayVersion();        // as Windows lists the package, "" when unknown
// Starts djay (or brings it forward); with ``file``, djay loads it. "" when asked, else why not.
QString openInDjay(const QString &file = {});
// Gives the foreground back to ``window`` after djay took it (Windows lets an app that just had it take it back).
void reclaimForeground(quintptr window);

}  // namespace wave::host
