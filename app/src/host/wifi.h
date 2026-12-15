// Wi-Fi on this computer, through Windows' Native Wifi (wlanapi): the networks around, joining one with its password,
// leaving, forgetting. A djay Wave box has no taskbar, so this is how it gets online (streaming, updates).
#pragma once

#include "core/wifi.h"

#include <memory>

namespace wave::host::wifi {

// Windows' Wi-Fi, or nullptr where there is none to drive (not Windows).
std::shared_ptr<wave::wifi::Backend> system();

}  // namespace wave::host::wifi
