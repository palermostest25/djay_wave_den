// A test bridge, step two, inside djayApp.exe: does djay's Objective-C API do what its names say? Loads a track on a
// chosen deck, plays it, seeks, pauses, and reads djay's own analysis of the loaded track from memory. Every step is
// guarded (an access violation is logged, not fatal) and logged to DJW_OUT\bridge-log.txt.
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#pragma warning(disable : 4505)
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

void dumpsUnused(void *) {
    dumpClass("TimeMarker", "");
    dumpClass("CMWMediaLibrary", "ediaObject");
    dumpClass("ALCMediaLibrary", "ediaObject");
    dumpClass("DJMediaObjectTrack", "");
}

void cuesUnused(void *) {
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

void pads(const char *label, Id t) {
    char line[200];
    int n = 0;
    for (long long pad = 1; pad <= 4; ++pad) {
        Id cue = send<Id>(t, "cuePointForPad:", pad);
        n += std::snprintf(line + n, sizeof line - n, " pad%lld:%d@%.2f", pad, send<int>(t, "cuePointPadIsSet:", pad), cue ? double(send<float>(cue, "startTime")) : -1.0);
    }
    say("%s:%s | playing %d time %.2f loop %d [%.2f..%.2f] sync %d master %d", label, line, send<int>(t, "isPlaying"), double(send<float>(t, "currentAudioTime")),
        send<int>(t, "looping"), double(send<float>(t, "loopStart")), double(send<float>(t, "loopEnd")), send<int>(t, "syncMode"), send<int>(t, "isSyncMaster"));
}

// One action, as a key goes down and as it comes up, looking after each.
void action(const char *sel) {
    Id t = g_turntable[1], m = g_midi[1];
    say("-- %s: responds %d", sel, can(m, sel));
    if (!can(m, sel)) return;
    pads("   before", t);
    send<void>(m, sel, 1);
    Sleep(400);
    pads("   key down", t);
    send<void>(m, sel, 0);
    Sleep(600);
    pads("   key up", t);
}

void buttons(void *) {
    say("on thread %lu (main thread %lu)", GetCurrentThreadId(), g_mainThread);
    action("setPlayPause:");
    action("setPlayPause:");
    action("setCueOrJumpIfAlreadySet1:");
    action("setCueOrJumpIfAlreadySet2:");
    action("setCuePoint:keyDownValue:");
    action("setStartPoint:");
    action("setAutoLoopOnOff:");
    action("setAutoLoopOnOff:");
    action("setBpmSync:");
    action("setReloop:");
}

void buttonsViaTurntable(void *) {
    // The real model's own button-state properties, which djay's UI sets.
    Id t = g_turntable[1];
    say("-- Turntable button-state properties on thread %lu", GetCurrentThreadId());
    for (const char *sel : {"setIsPlayingButtonPressed:", "setLoopInOrMoveInPointButtonState:", "setLoopOutOrMoveOutPointButtonState:", "setIsGatedCueEnabled:"})
        say("   Turntable responds %s: %d", sel, can(t, sel));
    pads("   before", t);
    send<void>(t, "setIsPlayingButtonPressed:", 1);
    Sleep(400);
    pads("   play button down", t);
    send<void>(t, "setIsPlayingButtonPressed:", 0);
    Sleep(600);
    pads("   play button up", t);
}

void library(void *) {
    Id lib = send<Id>(cls("ALCMediaLibrary"), "sharedLibrary");
    say("library %p (%s) on thread %lu", lib, nameOf(lib), GetCurrentThreadId());
    const char *uris[] = {"file:///C:%5CUsers%5Crunneradmin%5CMusic%5CWave%20Probe%20128.wav", "file:///C:/Users/runneradmin/Music/Wave%20Probe%20128.wav"};
    for (const char *u : uris) {
        Id url = send<Id>(cls("NSURL"), "URLWithString:", str(u));
        Id media = send<Id>(lib, "mediaObjectForURI:", url);
        say("mediaObjectForURI(NSURL %s) -> %p (%s)", u, media, nameOf(media));
        if (!media) { media = send<Id>(lib, "cachedMediaObjectForURI:", url); say("cachedMediaObjectForURI -> %p (%s)", media, nameOf(media)); }
        if (!media) continue;
        for (const char *p : {"title", "artist", "name", "titleID", "duration", "BPM", "persistentID", "nativeID"})
            if (can(media, p)) say("    media %s", p);
        Id track = send<Id>(send<Id>(cls("DJMediaObjectTrack"), "alloc"), "initWithMediaObject:", media);
        say("    DJMediaObjectTrack %p name '%s' artist '%s'", track, utf8(send<Id>(track, "name")), utf8(send<Id>(track, "artist")));
        Id t = g_turntable[2];
        Id loader = send<Id>(cls("ARSongLoader"), "sharedInstance");
        say("    loadTrack -> %d", send<int>(loader, "loadTrack:onTurntable:undoable:userInfo:", track, t, 0, static_cast<Id>(nullptr)));
        break;
    }
}

void libraryResult(void *) {
    Id t = g_turntable[2];
    Id track = send<Id>(t, "songTrack");
    say("deck 3 now: %s name '%s' artist '%s' dur %.2f loading %d", nameOf(track), track ? utf8(send<Id>(track, "name")) : "", track ? utf8(send<Id>(track, "artist")) : "",
        double(send<float>(t, "songDuration")), send<int>(t, "loading"));
    Id data = track ? send<Id>(track, "mediaObjectAnalysisData") : nullptr;
    say("    analysis data %p (%s)", data, nameOf(data));
}


void direct(void *) {
    Id t = g_turntable[1];
    say("-- direct Turntable calls on thread %lu", GetCurrentThreadId());
    pads("   start", t);
    send<void>(t, "setIsPlaying:", 0); Sleep(700); pads("   setIsPlaying:0", t);
    send<void>(t, "setIsPlaying:", 1); Sleep(700); pads("   setIsPlaying:1", t);
    send<void>(t, "setStartPosition:tripsMuteUntilCue:", 5.0f, 0); Sleep(700); pads("   setStartPosition 5.0", t);
    send<void>(t, "setSyncMode:", 1); Sleep(700); pads("   setSyncMode:1", t);
    send<void>(t, "setSyncMode:", 0); Sleep(700); pads("   setSyncMode:0", t);
    for (float beats : {4.0f, 1.0f}) {
        Id bi = send<Id>(cls("BeatInterval"), "withFloat:", beats);
        say("   BeatInterval %p (%s)", bi, nameOf(bi));
        send<void>(t, "setAutoLoopBeatInterval:", bi); Sleep(900); pads("   setAutoLoopBeatInterval", t);
        send<void>(t, "setLooping:", 1); Sleep(900); pads("   setLooping:1", t);
        send<void>(t, "setLooping:", 0); Sleep(900); pads("   setLooping:0", t);
        send<void>(t, "setAutoLoopBeatInterval:", send<Id>(cls("BeatInterval"), "none")); Sleep(500);
    }
    for (long long b = 1; b <= 2; ++b) {
        send<void>(t, "setPitchPlayButton:pressed:", b, 1); Sleep(300); pads("   pitchPlay down", t);
        send<void>(t, "setPitchPlayButton:pressed:", b, 0); Sleep(500); pads("   pitchPlay up", t);
    }
    send<void>(t, "setIsPlaying:", 1);
    Id track = send<Id>(t, "songTrack");
    say("   deck 2 track %p (%s) name '%s'", track, nameOf(track), track ? utf8(send<Id>(track, "name")) : "");
    for (const char *p : {"URL", "fileURL", "path", "mediaObjectAnalysisDataURL", "mediaObjectAnalysisData", "analysisURL"}) {
        say("   track responds %s: %d", p, can(track, p));
        if (can(track, p)) { Id v = send<Id>(track, p); say("      -> %p (%s) %s", v, nameOf(v), v && can(v, "description") ? utf8(send<Id>(v, "description")) : ""); }
    }
}

void promise(void *) {
    Id lib = send<Id>(cls("ALCMediaLibrary"), "sharedLibrary");
    Id url = send<Id>(cls("NSURL"), "URLWithString:", str("file:///C:%5CUsers%5Crunneradmin%5CMusic%5CWave%20Probe%20128.wav"));
    Id p = send<Id>(lib, "mediaObjectForURI:", url);
    say("promise %p (%s)", p, nameOf(p));
    dumpClass("PMKPromise", "");
    for (const char *s : {"value", "result", "isFulfilled", "isPending", "isResolved", "isRejected", "error"}) say("   promise responds %s: %d", s, can(p, s));
    Sleep(1500);
    Id v = can(p, "value") ? send<Id>(p, "value") : nullptr;
    say("   value %p (%s)", v, nameOf(v));
    Id r = can(p, "result") ? send<Id>(p, "result") : nullptr;
    say("   result %p (%s)", r, nameOf(r));
}

void trackForUrl(void *) {
    Id url = send<Id>(cls("NSURL"), "fileURLWithPath:", str("C:\\Users\\runneradmin\\Music\\Wave Probe 128.wav"));
    say("file url %p %s", url, utf8(send<Id>(url, "absoluteString")));
    for (const char *k : {"ARTrack", "ARFileTrack"}) {
        Id c = cls(k);
        say("%s class %p responds trackForURL: %d", k, c, can(c, "trackForURL:"));
        if (!can(c, "trackForURL:")) continue;
        Id track = send<Id>(c, "trackForURL:", url);
        say("   track %p (%s) name '%s'", track, nameOf(track), track ? utf8(send<Id>(track, "name")) : "");
        if (!track) continue;
        Id loader = send<Id>(cls("ARSongLoader"), "sharedInstance");
        say("   loadTrack -> %d", send<int>(loader, "loadTrack:onTurntable:undoable:userInfo:", track, g_turntable[2], 0, static_cast<Id>(nullptr)));
        break;
    }
}

void analysisFiles(void *) {
    Id t = g_turntable[1];
    Id track = send<Id>(t, "songTrack");
    Id url = track && can(track, "URL") ? send<Id>(track, "URL") : nullptr;
    Id path = url ? send<Id>(url, "path") : nullptr;
    say("analysis for path '%s'", utf8(path));
    Id mgr = nullptr;
    for (const char *s : {"sharedInstance", "sharedManager", "defaultManager", "shared"}) {
        Id c = cls("ATCAnalysisFileManager");
        say("   ATCAnalysisFileManager responds %s: %d", s, can(c, s));
        if (can(c, s)) { mgr = send<Id>(c, s); break; }
    }
    if (!mgr) { mgr = send<Id>(send<Id>(cls("ATCAnalysisFileManager"), "alloc"), "init"); say("   alloc/init %p", mgr); }
    say("   manager %p base dir '%s'", mgr, utf8(send<Id>(mgr, "baseAnalysisDirectory")));
    if (!path) return;
    Id err = nullptr;
    Id folder = send<Id>(mgr, "analysisFolderPathForTrackPath:error:", path, &err);
    say("   folder '%s'", utf8(folder));
    Id a = send<Id>(mgr, "loadAnalysisForTrackPath:error:", path, &err);
    say("   loaded %p (%s)", a, nameOf(a));
    if (a) dumpClass(nameOf(a), "");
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
    say("PLAYING-NOW");
    guarded("direct (worker)", direct, nullptr);
    onMain(direct);
    Sleep(3000);
    onMain(promise);
    Sleep(2000);
    onMain(trackForUrl);
    Sleep(6000);
    guarded("library result", libraryResult, nullptr);
    guarded("analysis files", analysisFiles, nullptr);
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
