// A test bridge, step two, inside djayApp.exe: does djay's Objective-C API do what its names say? Loads a track on a
// chosen deck, plays it, seeks, pauses, and reads djay's own analysis of the loaded track from memory. Every step is
// guarded (an access violation is logged, not fatal) and logged to DJW_OUT\bridge-log.txt.
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <share.h>
#include <cstring>
#include <string>

namespace {

using Id = void *;
using Sel = void *;
struct Ex { };
FILE *g_log = nullptr;
void *g_msgSend = nullptr;
Id (*g_getClass)(const char *) = nullptr;
Sel (*g_selRegister)(const char *) = nullptr;
const char *(*g_className)(void *) = nullptr;
void *(*g_objectGetClass)(Id) = nullptr;

void say(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vfprintf(g_log, fmt, a);
    va_end(a);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}

template <class R, class... A> R send(Id self, const char *sel, A... args) {
    return reinterpret_cast<R (*)(Id, Sel, A...)>(g_msgSend)(self, g_selRegister(sel), args...);
}
Id cls(const char *name) { return g_getClass(name); }
Id str(const char *utf8) { return send<Id>(cls("NSString"), "stringWithUTF8String:", utf8); }
const char *utf8(Id s) { return s ? send<const char *>(s, "UTF8String") : "(nil)"; }
const char *nameOf(Id o) { return o && g_objectGetClass && g_className ? g_className(g_objectGetClass(o)) : "(nil)"; }

Id g_turntable[4] = {};
Id g_midi[4] = {};
Id g_model = nullptr;
HWND g_main = nullptr;
WNDPROC g_oldProc = nullptr;
DWORD g_mainThread = 0;
constexpr UINT kRun = WM_APP + 0x234;

bool can(Id o, const char *sel) { return o && send<int>(o, "respondsToSelector:", g_selRegister(sel)); }

// What an Objective-C exception says: libobjc2 throws through MSVC's C++ machinery; the thrown object is behind
// ExceptionInformation[1].
void explain(void *record) {
    auto *r = static_cast<EXCEPTION_RECORD *>(record);
    __try {
        say("   exception params: n=%lu [0]=%p [1]=%p [2]=%p [3]=%p", r->NumberParameters, reinterpret_cast<void *>(r->ExceptionInformation[0]),
            reinterpret_cast<void *>(r->ExceptionInformation[1]), reinterpret_cast<void *>(r->ExceptionInformation[2]), reinterpret_cast<void *>(r->ExceptionInformation[3]));
        for (int level = 0; level < 2; ++level) {
            void *p = reinterpret_cast<void *>(r->ExceptionInformation[1]);
            Id obj = level == 0 ? *static_cast<Id *>(p) : static_cast<Id>(p);
            const char *cn = nameOf(obj);
            if (can(obj, "reason")) say("   exception (level %d) %s: name '%s' reason '%s'", level, cn, utf8(send<Id>(obj, "name")), utf8(send<Id>(obj, "reason")));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { say("   (could not read the exception object)"); }
}

int filter(EXCEPTION_POINTERS *ep) {
    if (ep->ExceptionRecord->ExceptionCode == 0xE06D7363) explain(ep->ExceptionRecord);
    return EXCEPTION_EXECUTE_HANDLER;
}

bool guarded(const char *what, void (*fn)(void *), void *ctx) {
    __try {
        fn(ctx);
        say("step %s ok", what);
        return true;
    } __except (filter(GetExceptionInformation())) {
        say("step %s: exception", what);
        return false;
    }
}

LRESULT CALLBACK subclass(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == kRun) {
        auto fn = reinterpret_cast<void (*)(void *)>(w);
        guarded("on main thread", fn, reinterpret_cast<void *>(l));
        return 1;
    }
    return CallWindowProcW(g_oldProc, h, m, w, l);
}

BOOL CALLBACK pick(HWND h, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    wchar_t title[200] = L"", klass[100] = L"";
    GetWindowTextW(h, title, 200);
    GetClassNameW(h, klass, 100);
    RECT r{};
    GetWindowRect(h, &r);
    say("window %p class '%ls' title '%ls' %ldx%ld", static_cast<void *>(h), klass, title, r.right - r.left, r.bottom - r.top);
    if (!g_main && r.right - r.left > 300) g_main = h;
    return TRUE;
}

// Runs fn on djay's own main thread (the thread of its main window) and waits.
bool onMain(void (*fn)(void *), void *ctx = nullptr) {
    if (!g_main) return false;
    return SendMessageTimeoutW(g_main, kRun, reinterpret_cast<WPARAM>(fn), reinterpret_cast<LPARAM>(ctx), SMTO_ABORTIFHUNG, 15000, nullptr) != 0;
}

void audioObjects(void *) {
    Id controller = send<Id>(cls("ARAudioController"), "sharedInstance");
    const char *getters[4] = {"turntable1", "turntable2", "turntable3", "turntable4"};
    for (int i = 0; i < 4; ++i) {
        Id audio = send<Id>(controller, getters[i]);
        g_turntable[i] = audio ? send<Id>(audio, "turntable") : nullptr;
    }
    Id binder = send<Id>(cls("ARMidiModelBinder"), "defaultBinder");
    g_model = send<Id>(binder, "midiModel");
    for (int i = 0; i < 4; ++i) g_midi[i] = send<Id>(g_model, getters[i]);
    say("decks: %p %p %p %p; midi model %p (%s)", g_turntable[0], g_turntable[1], g_turntable[2], g_turntable[3], g_model, nameOf(g_model));
}

void state(const char *label, Id t) {
    say("%s: playing %d time %.3f rate %.3f start %.3f dur %.2f display %.2f loop %d [%.3f..%.3f] sync %d master %d", label, send<int>(t, "isPlaying"),
        double(send<float>(t, "currentAudioTime")), double(send<float>(t, "currentAudioRate")), double(send<float>(t, "startPosition")),
        double(send<float>(t, "songDuration")), double(send<float>(t, "displayBPM")), send<int>(t, "looping"), double(send<float>(t, "loopStart")),
        double(send<float>(t, "loopEnd")), send<int>(t, "syncMode"), send<int>(t, "isSyncMaster"));
}

void dumpClass(const char *name, const char *filter) {
    Id c = cls(name);
    if (!c) { say("class %s: not found", name); return; }
    using Fn = void *(*)(void *, unsigned *);
    HMODULE objc = GetModuleHandleW(L"objc.dll");
    auto copyMethods = reinterpret_cast<void **(*)(void *, unsigned *)>(GetProcAddress(objc, "class_copyMethodList"));
    auto methodName = reinterpret_cast<Sel (*)(void *)>(GetProcAddress(objc, "method_getName"));
    auto selName = reinterpret_cast<const char *(*)(Sel)>(GetProcAddress(objc, "sel_getName"));
    auto types = reinterpret_cast<const char *(*)(void *)>(GetProcAddress(objc, "method_getTypeEncoding"));
    for (int meta = 0; meta < 2; ++meta) {
        unsigned n = 0;
        void **list = copyMethods(meta ? g_objectGetClass(c) : c, &n);
        say("class %s%s: %u methods", name, meta ? " (class methods)" : "", n);
        for (unsigned i = 0; list && i < n; ++i) {
            const char *sel = selName(methodName(list[i]));
            if (!filter || !*filter || std::strstr(sel, filter)) say("    %s%s  %s", meta ? "+" : "-", sel, types(list[i]));
        }
    }
}

void dumps(void *) {
    dumpClass("TimeMarker", "");
    dumpClass("CMWMediaLibrary", "ediaObject");
    dumpClass("ALCMediaLibrary", "ediaObject");
    dumpClass("DJMediaObjectTrack", "");
}

void cues(void *) {
    Id t = g_turntable[1];
    for (long long pad = 1; pad <= 3; ++pad) {
        Id cue = send<Id>(t, "cuePointForPad:", pad);
        say("cue pad %lld: (%s)", pad, nameOf(cue));
        for (const char *p : {"time", "startTime", "position", "startPosition", "timeValue", "endTime", "number", "name", "color", "colorIndex"})
            if (can(cue, p)) say("    responds %s", p);
    }
    Id beats = send<Id>(t, "beatsArray");
    say("beatsArray count %llu", send<unsigned long long>(beats, "count"));
}

void press(Id m, const char *sel) {
    send<void>(m, sel, 1);
    Sleep(120);
    send<void>(m, sel, 0);
}

// The button actions, where djay calls them (its main thread).
void buttons(void *) {
    Id t = g_turntable[1], m = g_midi[1];
    say("buttons run on thread %lu (main thread %lu)", GetCurrentThreadId(), g_mainThread);
    state("start", t);
    press(m, "setPlayPause:"); Sleep(700); state("after PLAY/PAUSE (main)", t);
    press(m, "setPlayPause:"); Sleep(700); state("after PLAY/PAUSE again (main)", t);
    press(m, "setCueOrJumpIfAlreadySet1:"); Sleep(700); state("after HOT CUE 1 (main)", t);
    press(m, "setStartPoint:"); Sleep(700); state("after START POINT (main)", t);
    press(m, "setAutoLoopOnOff:"); Sleep(1200); state("after AUTO LOOP (main)", t);
    press(m, "setAutoLoopOnOff:"); Sleep(700); state("after AUTO LOOP off (main)", t);
    press(m, "setBpmSync:"); Sleep(700); state("after SYNC (main)", t);
    press(m, "setSkipForward8Beats:"); Sleep(700); state("after SKIP 8 BEATS (main)", t);
}

void library(void *) {
    Id lib = send<Id>(cls("ALCMediaLibrary"), "sharedLibrary");
    say("library %p (%s) on thread %lu", lib, nameOf(lib), GetCurrentThreadId());
    const char *uris[] = {"file:///C:%5CUsers%5Crunneradmin%5CMusic%5CWave%20Probe%20128.wav", "file:///C:%5CUsers%5Crunneradmin%5CMusic%5CWave%20Probe%20124.wav"};
    for (const char *u : uris) {
        Id media = send<Id>(lib, "mediaObjectForURI:", str(u));
        say("mediaObjectForURI(string %s) -> %p (%s)", u, media, nameOf(media));
        if (media) {
            say("    title '%s' artist '%s' class %s", can(media, "title") ? utf8(send<Id>(media, "title")) : "?", can(media, "artist") ? utf8(send<Id>(media, "artist")) : "?", nameOf(media));
            Id t = g_turntable[2];
            Id loader = send<Id>(cls("ARSongLoader"), "sharedInstance");
            say("    loadMediaObject -> %d", send<int>(loader, "loadMediaObject:onTurntable:showingErrors:", media, t, 1));
            for (int i = 0; i < 30; ++i) { Sleep(500); if (!send<int>(t, "loading") && send<float>(t, "songDuration") > 1) break; }
            Id track = send<Id>(t, "songTrack");
            say("    deck 3 now: %s name '%s' artist '%s' dur %.2f", nameOf(track), track ? utf8(send<Id>(track, "name")) : "", track ? utf8(send<Id>(track, "artist")) : "",
                double(send<float>(t, "songDuration")));
            break;
        }
    }
}

void tryFileTrack(void *) {
    // The other way: a track from a file, with the library asked to describe it afterwards.
    Id t = g_turntable[3];
    Id url = send<Id>(cls("NSURL"), "fileURLWithPath:", str("C:\\Users\\runneradmin\\Music\\Wave Probe 128.wav"));
    Id track = send<Id>(send<Id>(cls("ARFileTrack"), "alloc"), "initWithURL:", url);
    Id loader = send<Id>(cls("ARSongLoader"), "sharedInstance");
    say("ARFileTrack load (main thread) -> %d", send<int>(loader, "loadTrack:onTurntable:undoable:userInfo:", track, t, 0, static_cast<Id>(nullptr)));
    for (int i = 0; i < 30; ++i) { Sleep(500); if (!send<int>(t, "loading") && send<float>(t, "songDuration") > 1) break; }
    Id st = send<Id>(t, "songTrack");
    say("    deck 4 now: %s name '%s' artist '%s' dur %.2f", nameOf(st), st ? utf8(send<Id>(st, "name")) : "", st ? utf8(send<Id>(st, "artist")) : "", double(send<float>(t, "songDuration")));
}

DWORD WINAPI worker(void *) {
    wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"DJW_OUT", buf, MAX_PATH);
    std::wstring out = n && n < MAX_PATH ? std::wstring(buf) : std::wstring(L"C:\\djw\\out");
    g_log = _wfsopen((out + L"\\bridge-log.txt").c_str(), L"w", _SH_DENYNO);
    if (!g_log) return 1;
    HMODULE objc = GetModuleHandleW(L"objc.dll");
    if (!objc) { say("no objc.dll"); return 2; }
    g_msgSend = reinterpret_cast<void *>(GetProcAddress(objc, "objc_msgSend"));
    g_getClass = reinterpret_cast<Id (*)(const char *)>(GetProcAddress(objc, "objc_getClass"));
    g_selRegister = reinterpret_cast<Sel (*)(const char *)>(GetProcAddress(objc, "sel_registerName"));
    g_className = reinterpret_cast<const char *(*)(void *)>(GetProcAddress(objc, "class_getName"));
    g_objectGetClass = reinterpret_cast<void *(*)(Id)>(GetProcAddress(objc, "object_getClass"));
    say("pid %lu worker thread %lu", GetCurrentProcessId(), GetCurrentThreadId());
    if (!g_msgSend || !g_getClass || !g_selRegister) return 3;
    Sleep(3000);
    guarded("audioObjects", audioObjects, nullptr);
    if (!g_turntable[1]) { say("done"); return 4; }
    // djay's main window: subclassed, so work can be handed to its own thread
    EnumWindows(pick, 0);
    if (g_main) {
        g_mainThread = GetWindowThreadProcessId(g_main, nullptr);
        g_oldProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_main, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(subclass)));
        say("main window %p thread %lu subclassed (old proc %p, error %lu)", static_cast<void *>(g_main), g_mainThread, reinterpret_cast<void *>(g_oldProc), GetLastError());
    }
    guarded("dumps", dumps, nullptr);
    guarded("cues", cues, nullptr);
    say("PLAYING-NOW");
    say("-- buttons from the worker thread");
    guarded("buttons (worker)", buttons, nullptr);
    say("-- buttons on the main thread");
    say("posted: %d", onMain(buttons));
    say("-- the media library on the main thread");
    say("posted: %d", onMain(library));
    say("-- the media library on the worker thread");
    guarded("library (worker)", library, nullptr);
    say("-- a file track on the main thread");
    say("posted: %d", onMain(tryFileTrack));
    Sleep(2000);
    say("done");
    std::fclose(g_log);
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (HANDLE t = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
