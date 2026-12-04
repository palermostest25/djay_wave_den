// Pictures djay's window the two ways Wave can (PrintWindow, then a copy of the screen), saves each as a bitmap and says
// how much of it is black, so the probe shows which works on this machine.
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <vector>

struct Find { DWORD pid; HWND best = nullptr; long area = 0; };
static BOOL CALLBACK pick(HWND h, LPARAM p) {
    auto *f = reinterpret_cast<Find *>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r{};
    GetClientRect(h, &r);
    long a = (r.right - r.left) * (r.bottom - r.top);
    if (a > f->area) { f->area = a; f->best = h; }
    return TRUE;
}

static void save(const char *name, const std::vector<unsigned char> &px, int w, int h) {
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof ih; ih.biWidth = w; ih.biHeight = -h; ih.biPlanes = 1; ih.biBitCount = 32; ih.biCompression = BI_RGB;
    fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + DWORD(px.size());
    FILE *f = std::fopen(name, "wb");
    if (!f) return;
    std::fwrite(&fh, sizeof fh, 1, f); std::fwrite(&ih, sizeof ih, 1, f); std::fwrite(px.data(), 1, px.size(), f);
    std::fclose(f);
}

static double blackShare(const std::vector<unsigned char> &px) {
    size_t dark = 0, total = 0;
    for (size_t i = 0; i + 3 < px.size(); i += 64, ++total) if (px[i] + px[i + 1] + px[i + 2] < 6) ++dark;
    return total ? 100.0 * dark / total : 100;
}

int main(int argc, char **argv) {
    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{sizeof e};
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
        if (!_wcsicmp(e.szExeFile, L"djayApp.exe")) pid = e.th32ProcessID;
    CloseHandle(snap);
    Find f{pid};
    EnumWindows(pick, reinterpret_cast<LPARAM>(&f));
    if (!f.best) { std::printf("no djay window (pid %lu)\n", pid); return 1; }
    RECT c{};
    GetClientRect(f.best, &c);
    const int w = c.right, h = c.bottom;
    std::printf("djay window %p client %dx%d iconic %d\n", static_cast<void *>(f.best), w, h, IsIconic(f.best));
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    SelectObject(dc, bmp);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    std::vector<unsigned char> px(size_t(w) * h * 4);
    const char *prefix = argc > 1 ? argv[1] : "grab";
    for (int method = 0; method < 3; ++method) {
        BOOL ok = FALSE;
        if (method == 0) ok = PrintWindow(f.best, dc, PW_CLIENTONLY | 2);
        else if (method == 1) ok = PrintWindow(f.best, dc, PW_CLIENTONLY);
        else { POINT o{0, 0}; ClientToScreen(f.best, &o); ok = BitBlt(dc, 0, 0, w, h, screen, o.x, o.y, SRCCOPY | CAPTUREBLT); }
        GetDIBits(dc, bmp, 0, h, px.data(), &bi, DIB_RGB_COLORS);
        char name[200];
        std::snprintf(name, sizeof name, "%s-%d.bmp", prefix, method);
        save(name, px, w, h);
        std::printf("method %d (%s): ok %d, black %.1f%% -> %s\n", method, method == 0 ? "PrintWindow full content" : method == 1 ? "PrintWindow" : "screen copy", ok, blackShare(px), name);
    }
    return 0;
}
