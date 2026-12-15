#include "host/embed.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#endif

namespace wave::host::embed {

#ifdef Q_OS_WIN
namespace {

HWND h(quintptr w) { return reinterpret_cast<HWND>(w); }

// A Store app's frame stays "visible" while it is suspended or starting, but Windows doesn't draw it (cloaked): such a
// window is not on screen, and taking it would leave the page empty.
bool cloaked(HWND w) {
    DWORD value = 0;
    return SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &value, sizeof value)) && value != 0;
}

bool fromExe(HWND w, const wchar_t *exe) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    wchar_t path[MAX_PATH];
    DWORD size = MAX_PATH;
    bool match = false;
    if (QueryFullProcessImageNameW(p, 0, path, &size)) {
        const wchar_t *name = wcsrchr(path, L'\\');
        match = _wcsicmp(name ? name + 1 : path, exe) == 0;
    }
    CloseHandle(p);
    return match;
}

struct Search { HWND found = nullptr; };

BOOL CALLBACK child(HWND w, LPARAM with) {
    auto *s = reinterpret_cast<Search *>(with);
    if (fromExe(w, L"SystemSettings.exe")) { s->found = w; return FALSE; }
    return TRUE;
}

BOOL CALLBACK top(HWND w, LPARAM with) {
    auto *s = reinterpret_cast<Search *>(with);
    if (!IsWindowVisible(w) || cloaked(w)) return TRUE;
    wchar_t cls[64] = L"";
    GetClassNameW(w, cls, 64);
    // A Store app's window is ApplicationFrameHost's frame around the app's own (a child of it while it is on screen).
    if (!wcscmp(cls, L"ApplicationFrameWindow")) {
        Search inner;
        EnumChildWindows(w, child, LPARAM(&inner));
        if (inner.found) { s->found = w; return FALSE; }
    } else if (fromExe(w, L"SystemSettings.exe")) {
        s->found = w;
        return FALSE;
    }
    return TRUE;
}

constexpr LONG_PTR kFrame = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
constexpr LONG_PTR kFrameEx = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE | WS_EX_APPWINDOW | WS_EX_TOPMOST;

// Its own caption buttons (minimise, maximise, close) are cut away: only DONE in Wave's header closes it. A window
// with a region also loses Windows 11's rounded corners and shadow, so it sits square in the page.
void clip(HWND w, int width, int height) {
    const UINT dpi = GetDpiForWindow(w) ? GetDpiForWindow(w) : 96;
    const int buttons = MulDiv(3 * 46 + 8, int(dpi), 96), caption = MulDiv(48, int(dpi), 96);
    HRGN all = CreateRectRgn(0, 0, width, height);
    HRGN corner = CreateRectRgn(width - buttons, 0, width, caption);
    CombineRgn(all, all, corner, RGN_DIFF);
    DeleteObject(corner);
    SetWindowRgn(w, all, TRUE);   // Windows owns the region from here
}

// Just above Wave: in the always-on-top band when Wave is in it (a plain "top" would still be under Wave).
bool above(HWND w, HWND wave) {
    for (HWND x = GetWindow(w, GW_HWNDNEXT); x; x = GetWindow(x, GW_HWNDNEXT))
        if (x == wave) return true;
    return false;
}
void raiseOver(HWND w, HWND wave) {
    const bool top = (GetWindowLongPtrW(wave, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    SetWindowPos(w, top ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

RECT onScreen(HWND wave, const QRect &rect) {
    POINT origin{0, 0};
    ClientToScreen(wave, &origin);
    return RECT{origin.x + rect.left(), origin.y + rect.top(), origin.x + rect.left() + rect.width(), origin.y + rect.top() + rect.height()};
}

}  // namespace

quintptr settingsWindow() {
    Search s;
    EnumWindows(top, LPARAM(&s));
    return quintptr(s.found);
}

std::optional<Embedded> take(quintptr hwnd, quintptr wave, const QRect &rect) {
    HWND w = h(hwnd);
    if (!IsWindow(w)) return std::nullopt;
    Embedded e{hwnd, GetWindowLongPtrW(w, GWL_STYLE), GetWindowLongPtrW(w, GWL_EXSTYLE), GetWindowLongPtrW(w, GWLP_HWNDPARENT)};
    if (IsIconic(w) || IsZoomed(w)) ShowWindow(w, SW_RESTORE);   // they ignore a new rectangle
    SetWindowLongPtrW(w, GWLP_HWNDPARENT, LONG_PTR(wave));          // owned by Wave: just above it, and with it
    SetWindowLongPtrW(w, GWL_STYLE, e.style & ~kFrame);
    SetWindowLongPtrW(w, GWL_EXSTYLE, e.exStyle & ~kFrameEx);
    const RECT r = onScreen(h(wave), rect);
    SetWindowPos(w, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    clip(w, r.right - r.left, r.bottom - r.top);
    raiseOver(w, h(wave));
    SetForegroundWindow(w);
    return e;
}

void place(quintptr hwnd, quintptr wave, const QRect &rect) {
    HWND w = h(hwnd);
    if (!IsWindow(w)) return;
    if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
    if (!above(w, h(wave))) raiseOver(w, h(wave));   // Wave put back on top (setOnTop) would cover it
    const RECT want = onScreen(h(wave), rect);
    RECT now{};
    GetWindowRect(w, &now);
    if (EqualRect(&now, &want)) return;
    SetWindowPos(w, nullptr, want.left, want.top, want.right - want.left, want.bottom - want.top, SWP_NOZORDER | SWP_NOACTIVATE);
    if (now.right - now.left != want.right - want.left || now.bottom - now.top != want.bottom - want.top)
        clip(w, want.right - want.left, want.bottom - want.top);
}

bool alive(quintptr hwnd) { return IsWindow(h(hwnd)) && IsWindowVisible(h(hwnd)) && !cloaked(h(hwnd)); }

QString describe(quintptr hwnd) {
    HWND w = h(hwnd);
    if (!IsWindow(w)) return QStringLiteral("gone");
    wchar_t cls[64] = L"", title[128] = L"";
    GetClassNameW(w, cls, 64);
    GetWindowTextW(w, title, 128);
    RECT r{};
    GetWindowRect(w, &r);
    return QStringLiteral("%1 \"%2\" at %3,%4 %5x%6%7%8")
        .arg(QString::fromWCharArray(cls), QString::fromWCharArray(title))
        .arg(r.left).arg(r.top).arg(r.right - r.left).arg(r.bottom - r.top)
        .arg(IsWindowVisible(w) ? QString() : QStringLiteral(" hidden"), cloaked(w) ? QStringLiteral(" cloaked") : QString());
}

void giveBack(const Embedded &e) {
    HWND w = h(e.hwnd);
    if (!IsWindow(w)) return;
    SetWindowRgn(w, nullptr, FALSE);
    SetWindowLongPtrW(w, GWL_STYLE, LONG_PTR(e.style));
    SetWindowLongPtrW(w, GWL_EXSTYLE, LONG_PTR(e.exStyle));
    SetWindowLongPtrW(w, GWLP_HWNDPARENT, LONG_PTR(e.owner));
    SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void close(quintptr hwnd) {
    if (IsWindow(h(hwnd))) PostMessageW(h(hwnd), WM_CLOSE, 0, 0);
}
#else
quintptr settingsWindow() { return 0; }
std::optional<Embedded> take(quintptr, quintptr, const QRect &) { return std::nullopt; }
void place(quintptr, quintptr, const QRect &) {}
bool alive(quintptr) { return false; }
QString describe(quintptr) { return {}; }
void giveBack(const Embedded &) {}
void close(quintptr) {}
#endif

}  // namespace wave::host::embed
