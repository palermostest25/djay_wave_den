#include "host/power.h"

#include <QProcess>

#ifdef Q_OS_WIN
#include <windows.h>
#include <powrprof.h>
#endif

namespace wave::host::power {

#ifdef Q_OS_WIN
namespace {
// Sleep, restart and shut down need the shutdown privilege switched on for this process (a standard account has it).
bool shutdownPrivilege() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
    TOKEN_PRIVILEGES p{};
    p.PrivilegeCount = 1;
    p.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &p.Privileges[0].Luid);
    AdjustTokenPrivileges(token, FALSE, &p, 0, nullptr, nullptr);
    const DWORD adjusted = GetLastError();
    CloseHandle(token);
    return adjusted == ERROR_SUCCESS;
}

QString exitWindows(UINT how) {
    if (!shutdownPrivilege()) return QStringLiteral("This account may not restart or shut down the computer");
    // Apps are asked to close as for any restart; one that hangs is closed anyway.
    if (!ExitWindowsEx(how | EWX_FORCEIFHUNG, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED))
        return QStringLiteral("Windows refused (error %1)").arg(GetLastError());
    return {};
}
}  // namespace

uint32_t lastInput() {
    LASTINPUTINFO info{sizeof info, 0};
    return GetLastInputInfo(&info) ? info.dwTime : 0;
}

QString sleep() {
    shutdownPrivilege();   // without it Windows refuses, and only the screen would go off
    if (SetSuspendState(FALSE, FALSE, FALSE)) return {};
    // Modern Standby computers (Surface and most recent laptops) have no S3 sleep to ask for: the screen off is the
    // way in, as the power button does.
    qInfo("Sleep: Windows has none to ask for here (error %lu), turning the screen off", GetLastError());
    SendMessageTimeoutW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, 2, SMTO_ABORTIFHUNG, 2000, nullptr);
    return {};
}

QString restart() { return exitWindows(EWX_REBOOT); }
QString shutDown() { return exitWindows(EWX_SHUTDOWN | EWX_POWEROFF); }

QString signOut() {
    if (ExitWindowsEx(EWX_LOGOFF | EWX_FORCEIFHUNG, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED)) return {};
    return QStringLiteral("Windows refused (error %1)").arg(GetLastError());
}

bool desktopRunning() { return FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr; }

QString desktop() {
    // A second explorer.exe would open a folder window instead.
    if (desktopRunning()) return {};
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    const QString explorer = QString::fromWCharArray(windows) + QStringLiteral("\\explorer.exe");
    return QProcess::startDetached(explorer, {}) ? QString() : QStringLiteral("Explorer did not start");
}
#else
QString sleep() { return QStringLiteral("Only on Windows"); }
QString restart() { return QStringLiteral("Only on Windows"); }
QString shutDown() { return QStringLiteral("Only on Windows"); }
QString desktop() { return QStringLiteral("Only on Windows"); }
bool desktopRunning() { return true; }
QString signOut() { return QStringLiteral("Only on Windows"); }
uint32_t lastInput() { return 0; }
#endif

}  // namespace wave::host::power
