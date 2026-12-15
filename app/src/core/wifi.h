// The Wi-Fi icon in Wave's top bar: whether this computer is on Wi-Fi, and how strong it is. Joining a network is
// Windows' own (its Wi-Fi settings, shown inside Wave: ui/windows_page); host/wifi asks Windows' Native Wifi.
#pragma once

#include <QString>

namespace wave::wifi {

struct Status {
    bool available = false;   // a Wi-Fi adapter Windows can use
    bool online = false;      // connected to a network
    QString connected;        // its name, "" when Windows won't say (Windows 11 tells it only to apps allowed location)
    int signal = 0;           // 0-100, 0 when unknown
};

int bars(int signal);         // 0-4, as the icon shows them

}  // namespace wave::wifi
