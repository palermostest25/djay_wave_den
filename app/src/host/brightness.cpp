#include "host/brightness.h"

#include <QProcess>
#include <QtConcurrent>

#include <atomic>
#include <cmath>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#endif

namespace wave::host::brightness {

#ifdef Q_OS_WIN
namespace {
enum Way { Unknown, Panel, Monitor };
std::atomic<int> way{Unknown};   // what the first read found: a panel through WMI, or a monitor through DDC/CI

QString powershell(const QString &script) {
    QProcess p;
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= CREATE_NO_WINDOW; });
    p.start(QStringLiteral("powershell.exe"), {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-ExecutionPolicy"),
                                              QStringLiteral("Bypass"), QStringLiteral("-Command"), script});
    if (!p.waitForFinished(10000)) {
        p.kill();
        return {};
    }
    return QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
}

// The monitor Wave is on, over DDC/CI. ``set`` below 0 reads; the answer is a percentage, or -1.
int ddc(quintptr window, int set) {
    const HMONITOR monitor = MonitorFromWindow(reinterpret_cast<HWND>(window), MONITOR_DEFAULTTONEAREST);
    DWORD count = 0;
    if (!monitor || !GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || !count) return -1;
    std::vector<PHYSICAL_MONITOR> monitors(count);
    if (!GetPhysicalMonitorsFromHMONITOR(monitor, count, monitors.data())) return -1;
    int result = -1;
    for (const PHYSICAL_MONITOR &m : monitors) {
        DWORD lo = 0, now = 0, hi = 0;
        if (!GetMonitorBrightness(m.hPhysicalMonitor, &lo, &now, &hi) || hi <= lo) continue;
        if (set < 0) result = int(std::lround(100.0 * (now - lo) / (hi - lo)));
        else if (SetMonitorBrightness(m.hPhysicalMonitor, lo + DWORD(std::lround((hi - lo) * set / 100.0)))) result = set;
        break;
    }
    DestroyPhysicalMonitors(count, monitors.data());
    return result;
}
}  // namespace

QFuture<int> read(quintptr window) {
    return QtConcurrent::run([window] {
        const QString panel = powershell(QStringLiteral(
            "$b = Get-CimInstance -Namespace root/wmi -ClassName WmiMonitorBrightness -ErrorAction SilentlyContinue | Select-Object -First 1; "
            "if ($b) { $b.CurrentBrightness } else { 'none' }"));
        bool number = false;
        const int percent = panel.toInt(&number);
        if (number) {
            way = Panel;
            return percent;
        }
        const int outside = ddc(window, -1);
        way = outside >= 0 ? Monitor : Unknown;
        return outside;
    });
}

QFuture<bool> write(quintptr window, int percent) {
    percent = std::clamp(percent, 0, 100);
    return QtConcurrent::run([window, percent] {
        if (way == Monitor) return ddc(window, percent) >= 0;
        const QString done = powershell(QStringLiteral(
            "try { Get-CimInstance -Namespace root/wmi -ClassName WmiMonitorBrightnessMethods -ErrorAction Stop | "
            "Invoke-CimMethod -MethodName WmiSetBrightness -Arguments @{Timeout=[uint32]0; Brightness=[byte]%1} -ErrorAction Stop | Out-Null; 'ok' } catch { 'fail' }")
                                            .arg(percent));
        return done == QLatin1String("ok");
    });
}
#else
QFuture<int> read(quintptr) { return QtConcurrent::run([] { return -1; }); }
QFuture<bool> write(quintptr, int) { return QtConcurrent::run([] { return false; }); }
#endif

}  // namespace wave::host::brightness
