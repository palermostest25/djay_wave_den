#include "host/capture.h"

#include "host/djay.h"

#ifdef Q_OS_WIN
#include <windows.h>

namespace wave::host {
namespace {

struct Find { DWORD pid; HWND best = nullptr; long area = 0; };

BOOL CALLBACK pick(HWND h, LPARAM param) {
    auto *f = reinterpret_cast<Find *>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r{};
    GetClientRect(h, &r);
    const long area = (r.right - r.left) * (r.bottom - r.top);
    if (area > f->area) { f->area = area; f->best = h; }
    return TRUE;
}

bool mostlyBlack(const QImage &image) {
    long dark = 0, total = 0;
    for (int y = 0; y < image.height(); y += 16)
        for (int x = 0; x < image.width(); x += 16, ++total) {
            const QRgb c = image.pixel(x, y);
            if (qRed(c) + qGreen(c) + qBlue(c) < 6) ++dark;
        }
    return total && dark * 100 / total > 97;
}

}  // namespace

QImage grabDjayWindow(QString *why) {
    const uint32_t pid = djayPid();
    if (!pid) { if (why) *why = QStringLiteral("djay isn't running"); return {}; }
    Find f{pid};
    EnumWindows(pick, reinterpret_cast<LPARAM>(&f));
    if (!f.best || IsIconic(f.best)) { if (why) *why = QStringLiteral("djay's window is minimised or hidden"); return {}; }
    RECT client{};
    GetClientRect(f.best, &client);
    const int w = client.right - client.left, h = client.bottom - client.top;
    if (w < 100 || h < 100) { if (why) *why = QStringLiteral("djay's window is too small"); return {}; }
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(dc, bitmap);
    // djay draws with the GPU: PrintWindow with the full-content flag asks Windows for what it composed, even covered.
    bool ok = PrintWindow(f.best, dc, PW_CLIENTONLY | 0x2 /* PW_RENDERFULLCONTENT */) != 0;
    QImage image;
    auto read = [&] {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        QImage out(w, h, QImage::Format_ARGB32);
        GetDIBits(dc, bitmap, 0, UINT(h), out.bits(), &bi, DIB_RGB_COLORS);
        return out.convertToFormat(QImage::Format_RGB32);
    };
    if (ok) image = read();
    if (!ok || mostlyBlack(image)) {
        // Windows gave a black picture: copy what is on the screen instead (djay must be in view then).
        POINT origin{0, 0};
        ClientToScreen(f.best, &origin);
        ok = BitBlt(dc, 0, 0, w, h, screen, origin.x, origin.y, SRCCOPY | CAPTUREBLT) != 0;
        if (ok) image = read();
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    if (image.isNull() && why) *why = QStringLiteral("Windows wouldn't give a picture of djay");
    return image;
}

}  // namespace wave::host
#else
namespace wave::host {
QImage grabDjayWindow(QString *why) {
    if (why) *why = QStringLiteral("Windows only");
    return {};
}
}  // namespace wave::host
#endif
