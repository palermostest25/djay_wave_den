#include "host/brightness.h"

#include <QLoggingCategory>
#include <QPromise>
#include <QtConcurrent>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>
#endif

Q_LOGGING_CATEGORY(lcBright, "wave.brightness")

namespace wave::host::brightness {

#ifdef Q_OS_WIN
namespace {
enum Way { Unknown, Panel, Monitor };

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

// A built-in panel through WMI (root\WMI: WmiMonitorBrightness, WmiMonitorBrightnessMethods), in this process: a
// PowerShell per change took most of a second, so a drag arrived in jumps.
class Wmi {
public:
    ~Wmi() { clear(); }
    void retry() { if (!wmi_) tried_ = false; }
    int current() {
        IWbemClassObject *o = first(L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
        if (!o) o = first(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
        if (!o) return -1;
        VARIANT v;
        VariantInit(&v);
        int r = -1;
        if (SUCCEEDED(o->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) r = v.vt == VT_UI1 ? int(v.bVal) : v.vt == VT_I4 ? int(v.lVal) : -1;
        VariantClear(&v);
        o->Release();
        return r;
    }
    bool prepare() {
        if (in_) return true;
        if (!path_) {
            IWbemClassObject *o = first(L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
            if (!o) o = first(L"SELECT * FROM WmiMonitorBrightnessMethods");
            if (!o) return false;
            VARIANT v;
            VariantInit(&v);
            if (SUCCEEDED(o->Get(L"__PATH", 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR) path_ = SysAllocString(v.bstrVal);
            VariantClear(&v);
            o->Release();
            if (!path_) return false;
        }
        BSTR name = SysAllocString(L"WmiMonitorBrightnessMethods");
        IWbemClassObject *kind = nullptr;
        const HRESULT hr = wmi_->GetObject(name, 0, nullptr, &kind, nullptr);
        SysFreeString(name);
        if (FAILED(hr) || !kind) {
            qCWarning(lcBright) << "WMI GetObject failed:" << Qt::hex << unsigned(hr);
            return false;
        }
        const HRESULT got = kind->GetMethod(L"WmiSetBrightness", 0, &in_, nullptr);
        kind->Release();
        if (FAILED(got)) {
            qCWarning(lcBright) << "WMI GetMethod failed:" << Qt::hex << unsigned(got);
            in_ = nullptr;
        }
        return in_ != nullptr;
    }
    bool set(int percent) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!prepare()) return false;
            IWbemClassObject *args = nullptr;
            if (FAILED(in_->SpawnInstance(0, &args)) || !args) return false;
            VARIANT timeout, level;
            VariantInit(&timeout);
            VariantInit(&level);
            timeout.vt = VT_I4;
            timeout.lVal = 0;
            level.vt = VT_UI1;
            level.bVal = BYTE(std::clamp(percent, 0, 100));
            args->Put(L"Timeout", 0, &timeout, 0);
            args->Put(L"Brightness", 0, &level, 0);
            BSTR method = SysAllocString(L"WmiSetBrightness");
            const HRESULT hr = wmi_->ExecMethod(path_, method, 0, nullptr, args, nullptr, nullptr);
            SysFreeString(method);
            args->Release();
            if (SUCCEEDED(hr)) return true;
            // After sleep/wake or a display reset the panel's instance path or WMI proxy can go stale: reconnect once.
            qCWarning(lcBright) << "WMI WmiSetBrightness failed:" << Qt::hex << unsigned(hr) << "(attempt" << (attempt + 1) << ")";
            clear();
            tried_ = false;
        }
        return false;
    }

private:
    void clear() {
        if (in_) { in_->Release(); in_ = nullptr; }
        if (path_) { SysFreeString(path_); path_ = nullptr; }
        if (wmi_) { wmi_->Release(); wmi_ = nullptr; }
    }
    static void setBlanket(IUnknown *proxy) {
        CoSetProxyBlanket(proxy, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    }
    bool connect() {
        if (wmi_) return true;
        if (tried_) return false;
        tried_ = true;
        IWbemLocator *locator = nullptr;
        const HRESULT created = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, reinterpret_cast<void **>(&locator));
        if (FAILED(created)) {
            qCWarning(lcBright) << "WMI locator failed:" << Qt::hex << unsigned(created);
            return false;
        }
        BSTR space = SysAllocString(L"ROOT\\WMI");
        const HRESULT hr = locator->ConnectServer(space, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &wmi_);
        SysFreeString(space);
        locator->Release();
        if (FAILED(hr)) {
            qCWarning(lcBright) << "WMI ConnectServer failed:" << Qt::hex << unsigned(hr);
            wmi_ = nullptr;
            return false;
        }
        setBlanket(wmi_);
        return true;
    }
    IWbemClassObject *first(const wchar_t *query) {
        if (!connect()) return nullptr;
        BSTR language = SysAllocString(L"WQL"), text = SysAllocString(query);
        IEnumWbemClassObject *found = nullptr;
        const HRESULT hr = wmi_->ExecQuery(language, text, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &found);
        SysFreeString(language);
        SysFreeString(text);
        if (FAILED(hr) || !found) return nullptr;
        setBlanket(found);   // without CoInitializeSecurity, the enumerator proxy does not inherit wmi_'s impersonation
        IWbemClassObject *o = nullptr;
        ULONG n = 0;
        found->Next(5000, 1, &o, &n);
        found->Release();
        return n ? o : nullptr;
    }

    IWbemServices *wmi_ = nullptr;
    IWbemClassObject *in_ = nullptr;
    BSTR path_ = nullptr;
    bool tried_ = false;
};

// The one thread that talks to the screen. Reads queue; a write replaces any not yet done.
class Worker {
public:
    Worker() { std::thread([this] { run(); }).detach(); }   // lives as long as Wave: nothing to wait for at exit
    void post(std::function<void(Wmi &)> job) {
        { std::lock_guard<std::mutex> hold(lock_); jobs_.push_back(std::move(job)); }
        wake_.notify_one();
    }
    void set(quintptr window, int percent) {
        { std::lock_guard<std::mutex> hold(lock_); pending_ = percent; window_ = window; }
        wake_.notify_one();
    }
    std::atomic<int> way{Unknown};   // what the first read found: a panel through WMI, or a monitor through DDC/CI

private:
    void run() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Wmi wmi;
        for (;;) {
            std::function<void(Wmi &)> job;
            int percent = -1;
            quintptr window = 0;
            {
                std::unique_lock<std::mutex> hold(lock_);
                wake_.wait(hold, [this] { return !jobs_.empty() || pending_ >= 0; });
                if (!jobs_.empty()) { job = std::move(jobs_.front()); jobs_.pop_front(); }
                else { percent = pending_; window = window_; pending_ = -1; }
            }
            if (job) job(wmi);
            else if (way == Monitor) ddc(window, percent);
            else wmi.set(percent);
        }
    }
    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<std::function<void(Wmi &)>> jobs_;
    int pending_ = -1;
    quintptr window_ = 0;
};

Worker &worker() {
    static Worker *w = new Worker;   // never destroyed: its thread may be inside a call to the screen at exit
    return *w;
}
}  // namespace

QFuture<int> read(quintptr window) {
    auto promise = std::make_shared<QPromise<int>>();
    QFuture<int> future = promise->future();
    promise->start();
    worker().post([promise, window](Wmi &wmi) {
        wmi.retry();
        int percent = wmi.current();
        if (percent >= 0) {
            worker().way = Panel;
            wmi.prepare();   // find the panel's method now, so the first drag step has no pause
        } else {
            percent = ddc(window, -1);
            worker().way = percent >= 0 ? Monitor : Unknown;
        }
        promise->addResult(percent);
        promise->finish();
    });
    return future;
}

void write(quintptr window, int percent) { worker().set(window, std::clamp(percent, 0, 100)); }
#else
QFuture<int> read(quintptr) { return QtConcurrent::run([] { return -1; }); }
void write(quintptr, int) {}
#endif

}  // namespace wave::host::brightness
