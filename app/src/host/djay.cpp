#include "host/djay.h"

#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QProcess>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <appmodel.h>
#endif

Q_LOGGING_CATEGORY(lcDjay, "wave.djay")

namespace wave::host {

uint32_t djayPid() {
#ifdef Q_OS_WIN
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    uint32_t pid = 0;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
        if (_wcsicmp(e.szExeFile, L"djayApp.exe") == 0) { pid = e.th32ProcessID; break; }
    CloseHandle(snap);
    return pid;
#elif defined(Q_OS_MACOS)
    QProcess p;
    p.start(QStringLiteral("/usr/bin/pgrep"), {QStringLiteral("-x"), QStringLiteral("djay Pro")});
    if (!p.waitForFinished(1000)) return 0;
    return p.readAllStandardOutput().trimmed().split('\n').value(0).toUInt();
#else
    return 0;
#endif
}

bool processRunning(const char *exe) {
#ifdef Q_OS_WIN
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    const std::wstring name = QString::fromLatin1(exe).toStdWString();
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &e); ok && !found; ok = Process32NextW(snap, &e)) found = _wcsicmp(e.szExeFile, name.c_str()) == 0;
    CloseHandle(snap);
    return found;
#else
    Q_UNUSED(exe);
    return false;
#endif
}

bool djayInstalled() {
#ifdef Q_OS_WIN
    const std::wstring family = QString::fromLatin1(kDjayPackageFamily).toStdWString();
    UINT32 count = 0, length = 0;
    const LONG answer = GetPackagesByPackageFamily(family.c_str(), &count, nullptr, &length, nullptr);
    return (answer == ERROR_INSUFFICIENT_BUFFER || answer == ERROR_SUCCESS) && count > 0;
#elif defined(Q_OS_MACOS)
    return QFileInfo(QStringLiteral("/Applications/djay Pro.app")).isDir();
#else
    return false;
#endif
}

QString djayVersion() {
#ifdef Q_OS_WIN
    // The package folder under WindowsApps is named <name>_<version>_<arch>__<publisher>; listing it needs no rights.
    const QString root = qEnvironmentVariable("ProgramFiles") + QStringLiteral("/WindowsApps");
    const QStringList found = QDir(root).entryList({QStringLiteral("59BEBC1A.djay_*_x64__*")}, QDir::Dirs, QDir::Name | QDir::Reversed);
    return found.isEmpty() ? QString() : found.front().section('_', 1, 1);
#else
    return {};
#endif
}

#ifdef Q_OS_WIN
namespace {
// djay's own window.
HWND djayWindow(uint32_t pid) {
    struct Find { DWORD pid; HWND window; } find{pid, nullptr};
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        auto *f = reinterpret_cast<Find *>(p);
        DWORD owner = 0;
        GetWindowThreadProcessId(h, &owner);
        if (owner != f->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER) || !GetWindowTextLengthW(h)) return TRUE;
        f->window = h;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&find));
    return find.window;
}

// Windows' app activation starts a stopped djay but does not bring a running one forward.
void bringForward(uint32_t pid) {
    const HWND window = djayWindow(pid);
    if (!window) return;
    if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    reclaimForeground(quintptr(window));
}
}  // namespace
#endif

bool closeDjay() {
#ifdef Q_OS_WIN
    const uint32_t pid = djayPid();
    const HWND window = pid ? djayWindow(pid) : nullptr;
    return window && PostMessageW(window, WM_CLOSE, 0, 0);
#else
    return false;
#endif
}

QString openInDjay(const QString &file) {
    if (!file.isEmpty() && !QFileInfo(file).isFile()) return QStringLiteral("The file isn't there: %1").arg(QDir::toNativeSeparators(file));
#ifdef Q_OS_WIN
    if (!djayInstalled()) return QStringLiteral("djay Pro isn't installed (Microsoft Store)");
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IApplicationActivationManager *manager = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&manager));
    QString error;
    if (SUCCEEDED(hr)) {
        const std::wstring app = (QString::fromLatin1(kDjayPackageFamily) + QStringLiteral("!App")).toStdWString();
        const std::wstring args = file.isEmpty() ? std::wstring() : (QChar('"') + QDir::toNativeSeparators(QFileInfo(file).absoluteFilePath()) + QChar('"')).toStdWString();
        DWORD pid = 0;
        hr = manager->ActivateApplication(app.c_str(), args.c_str(), AO_NONE, &pid);
        manager->Release();
        if (FAILED(hr)) error = QStringLiteral("Windows didn't start djay (0x%1)").arg(quint32(hr), 8, 16, QChar('0'));
        else qCInfo(lcDjay) << "djay asked to" << (file.isEmpty() ? QStringLiteral("start") : QStringLiteral("load %1").arg(file)) << "pid" << pid;
    } else {
        error = QStringLiteral("Windows' app activation isn't available (0x%1)").arg(quint32(hr), 8, 16, QChar('0'));
    }
    if (SUCCEEDED(co)) CoUninitialize();
    if (file.isEmpty())
        if (const uint32_t pid = djayPid()) bringForward(pid);
    return error;
#elif defined(Q_OS_MACOS)
    QStringList args{QStringLiteral("-a"), QStringLiteral("djay Pro")};
    if (!file.isEmpty()) args << file;
    QProcess p;
    p.start(QStringLiteral("/usr/bin/open"), args);
    if (!p.waitForFinished(5000) || p.exitCode()) return QStringLiteral("macOS didn't open djay Pro");
    return {};
#else
    Q_UNUSED(file);
    return QStringLiteral("djay Pro runs on Windows and macOS");
#endif
}

void reclaimForeground(quintptr window) {
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(window);
    if (!hwnd) return;
    // Windows lets a window take the foreground back when its thread attaches to the one that has it.
    const HWND fg = GetForegroundWindow();
    const DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0, own = GetCurrentThreadId();
    if (fgThread && fgThread != own) AttachThreadInput(own, fgThread, TRUE);
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd);
    if (fgThread && fgThread != own) AttachThreadInput(own, fgThread, FALSE);
#else
    Q_UNUSED(window);
#endif
}

}  // namespace wave::host
