#include "host/wifi.h"

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wlanapi.h>
#endif

namespace wave::host::wifi {

#ifdef Q_OS_WIN
wave::wifi::Status status() {
    wave::wifi::Status s;
    HANDLE handle = nullptr;
    DWORD version = 0;
    if (WlanOpenHandle(2, nullptr, &version, &handle) != ERROR_SUCCESS) return s;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(handle, nullptr, &list) == ERROR_SUCCESS && list && list->dwNumberOfItems > 0) {
        // the connected adapter if there is one, else the first
        DWORD pick = 0;
        for (DWORD i = 0; i < list->dwNumberOfItems; ++i)
            if (list->InterfaceInfo[i].isState == wlan_interface_state_connected) { pick = i; break; }
        const WLAN_INTERFACE_INFO &info = list->InterfaceInfo[pick];
        s.available = true;
        s.online = info.isState == wlan_interface_state_connected;
        DWORD size = 0;
        PWLAN_CONNECTION_ATTRIBUTES c = nullptr;
        if (s.online && WlanQueryInterface(handle, &info.InterfaceGuid, wlan_intf_opcode_current_connection, nullptr, &size,
                                           reinterpret_cast<PVOID *>(&c), nullptr) == ERROR_SUCCESS && c) {
            const DOT11_SSID &ssid = c->wlanAssociationAttributes.dot11Ssid;
            s.connected = QString::fromUtf8(reinterpret_cast<const char *>(ssid.ucSSID), int(std::min<ULONG>(ssid.uSSIDLength, 32)));
            s.signal = int(c->wlanAssociationAttributes.wlanSignalQuality);
            WlanFreeMemory(c);
        }
    }
    if (list) WlanFreeMemory(list);
    WlanCloseHandle(handle, nullptr);
    return s;
}
#else
wave::wifi::Status status() { return {}; }
#endif

}  // namespace wave::host::wifi
