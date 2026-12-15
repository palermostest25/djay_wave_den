#include "core/wifi.h"

namespace wave::wifi {

int bars(int signal) {
    if (signal <= 0) return 0;
    if (signal < 30) return 1;
    if (signal < 55) return 2;
    if (signal < 80) return 3;
    return 4;
}

}  // namespace wave::wifi
