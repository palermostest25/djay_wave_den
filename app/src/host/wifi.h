// Whether this computer is on Wi-Fi, for the icon in Wave's top bar (Windows' Native Wifi). Nothing is changed here.
#pragma once

#include "core/wifi.h"

namespace wave::host::wifi {

wave::wifi::Status status();   // available false where there is no Wi-Fi to ask (not Windows, no adapter)

}  // namespace wave::host::wifi
