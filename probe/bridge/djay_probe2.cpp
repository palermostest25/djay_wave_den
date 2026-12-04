// A test bridge, step two, inside djayApp.exe: does djay's Objective-C API do what its names say? Loads a track on a
// chosen deck, plays it, seeks, pauses, and reads djay's own analysis of the loaded track from memory. Every step is
// guarded (an access violation is logged, not fatal) and logged to DJW_OUT\bridge-log.txt.
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

using Id = void *;
using Sel = void *;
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
Id g_track = nullptr;

void objects(void *) {
    Id controller = send<Id>(cls("ARAudioController"), "sharedInstance");
    say("ARAudioController %p (%s)", controller, nameOf(controller));
    const char *getters[4] = {"turntable1", "turntable2", "turntable3", "turntable4"};
    for (int i = 0; i < 4; ++i) {
        Id audio = send<Id>(controller, getters[i]);
        Id t = audio ? send<Id>(audio, "turntable") : nullptr;
        g_turntable[i] = t;
        say("deck %d: audio %p (%s) turntable %p (%s) number %d playing %d loading %d duration %.2f bpm %.2f", i + 1, audio, nameOf(audio), t,
            nameOf(t), t ? send<int>(t, "turntableNumber") : -1, t ? send<int>(t, "isPlaying") : -1, t ? send<int>(t, "loading") : -1,
            t ? double(send<float>(t, "songDuration")) : -1.0, t ? double(send<float>(t, "displayBPM")) : -1.0);
        if (t) {
            Id song = send<Id>(t, "songTrack");
            say("   songTrack %p (%s) name '%s' artist '%s'", song, nameOf(song), song ? utf8(send<Id>(song, "name")) : "", song ? utf8(send<Id>(song, "artist")) : "");
        }
    }
}

void readState(const char *label, Id t) {
    say("%s: playing %d audiblePlaying %d needle %.3f startPosition %.3f positionOffset %.3f precise %.3f duration %.2f bpm %.2f loading %d", label,
        send<int>(t, "isPlaying"), send<int>(t, "isAudibleAndPlaying"), double(send<float>(t, "needlePosition")), double(send<float>(t, "startPosition")),
        double(send<float>(t, "positionOffset")), double(send<float>(t, "positionOffsetPrecise")), double(send<float>(t, "songDuration")),
        double(send<float>(t, "displayBPM")), send<int>(t, "loading"));
}

void load(void *path) {
    Id t = g_turntable[1];
    if (!t) { say("load: no deck 2"); return; }
    Id url = send<Id>(cls("NSURL"), "fileURLWithPath:", str(static_cast<const char *>(path)));
    say("load: url %p %s", url, utf8(send<Id>(url, "absoluteString")));
    Id track = send<Id>(send<Id>(cls("ARFileTrack"), "alloc"), "initWithURL:", url);
    say("load: track %p (%s) name '%s'", track, nameOf(track), utf8(send<Id>(track, "name")));
    Id loader = send<Id>(cls("ARSongLoader"), "sharedInstance");
    say("load: loader %p (%s)", loader, nameOf(loader));
    const int ok = send<int>(loader, "loadTrack:onTurntable:undoable:userInfo:", track, t, 0, static_cast<Id>(nullptr));
    say("load: loadTrack returned %d", ok);
    for (int i = 0; i < 40; ++i) {
        Sleep(500);
        if (!send<int>(t, "loading") && send<float>(t, "songDuration") > 1) break;
    }
    readState("loaded", t);
    g_track = send<Id>(t, "songTrack");
    say("load: songTrack %p name '%s'", g_track, g_track ? utf8(send<Id>(g_track, "name")) : "");
}

void play(void *) {
    Id t = g_turntable[1];
    send<void>(t, "setIsPlaying:", 1);
    Sleep(1500);
    readState("1.5 s after play", t);
    Sleep(1500);
    readState("3 s after play", t);
    say("PLAYING-NOW");
    Sleep(4000);
}

void seek(void *) {
    Id t = g_turntable[1];
    send<void>(t, "setStartPosition:", 60.0f);
    Sleep(1000);
    readState("after seek to 60 (playing)", t);
    send<void>(t, "setIsPlaying:", 0);
    Sleep(800);
    readState("paused", t);
    send<void>(t, "setStartPosition:", 20.0f);
    Sleep(800);
    readState("paused, seek to 20", t);
}

void analysis(void *) {
    if (!g_track) { say("analysis: no track"); return; }
    Id data = send<Id>(g_track, "mediaObjectAnalysisData");
    say("analysis: %p (%s)", data, nameOf(data));
    if (!data) return;
    Id keys = send<Id>(data, "allKeys");
    const unsigned long n = send<unsigned long>(keys, "count");
    say("analysis: %lu top-level keys", n);
    for (unsigned long i = 0; i < n; ++i) {
        Id k = send<Id>(keys, "objectAtIndex:", i);
        Id v = send<Id>(data, "objectForKey:", k);
        say("  %s -> %s", utf8(k), nameOf(v));
        if (std::strcmp(nameOf(v), "NSMutableDictionary") == 0 || std::strstr(nameOf(v), "Dictionary")) {
            Id ks = send<Id>(v, "allKeys");
            const unsigned long m = send<unsigned long>(ks, "count");
            for (unsigned long j = 0; j < m; ++j) {
                Id kk = send<Id>(ks, "objectAtIndex:", j);
                Id vv = send<Id>(v, "objectForKey:", kk);
                if (std::strstr(nameOf(vv), "Data"))
                    say("      %s -> %s %lu bytes", utf8(kk), nameOf(vv), send<unsigned long>(vv, "length"));
                else
                    say("      %s -> %s", utf8(kk), nameOf(vv));
            }
        }
    }
}

void hotcue(void *) {
    // What the cue pads hold, and one jump to one.
    Id t = g_turntable[1];
    for (int pad = 1; pad <= 3; ++pad) {
        Id cue = send<Id>(t, "cuePointForPad:", long(pad));
        say("cue pad %d: %p (%s) set %d", pad, cue, nameOf(cue), send<int>(t, "cuePointPadIsSet:", long(pad)));
    }
    say("sync mode %d master %d looping %d loopStart %.3f loopEnd %.3f", send<int>(t, "syncMode"), send<int>(t, "isSyncMaster"), send<int>(t, "looping"),
        double(send<float>(t, "loopStart")), double(send<float>(t, "loopEnd")));
}

bool guarded(const char *what, void (*fn)(void *), void *ctx) {
    __try {
        fn(ctx);
        say("step %s ok", what);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        say("step %s: exception %08lx", what, GetExceptionCode());
        return false;
    }
}

DWORD WINAPI worker(void *) {
    wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"DJW_OUT", buf, MAX_PATH);
    std::wstring out = n && n < MAX_PATH ? std::wstring(buf) : std::wstring(L"C:\\djw\\out");
    _wfopen_s(&g_log, (out + L"\\bridge-log.txt").c_str(), L"w");
    if (!g_log) return 1;
    HMODULE objc = GetModuleHandleW(L"objc.dll");
    if (!objc) { say("no objc.dll"); return 2; }
    g_msgSend = reinterpret_cast<void *>(GetProcAddress(objc, "objc_msgSend"));
    g_getClass = reinterpret_cast<Id (*)(const char *)>(GetProcAddress(objc, "objc_getClass"));
    g_selRegister = reinterpret_cast<Sel (*)(const char *)>(GetProcAddress(objc, "sel_registerName"));
    g_className = reinterpret_cast<const char *(*)(void *)>(GetProcAddress(objc, "class_getName"));
    g_objectGetClass = reinterpret_cast<void *(*)(Id)>(GetProcAddress(objc, "object_getClass"));
    say("pid %lu msgSend %p getClass %p sel %p", GetCurrentProcessId(), g_msgSend, reinterpret_cast<void *>(g_getClass), reinterpret_cast<void *>(g_selRegister));
    if (!g_msgSend || !g_getClass || !g_selRegister) return 3;
    Sleep(3000);
    if (!guarded("objects", objects, nullptr)) { say("done"); return 4; }
    char path[MAX_PATH];
    GetEnvironmentVariableA("DJW_TRACK", path, MAX_PATH);
    guarded("load", load, path);
    guarded("play", play, nullptr);
    guarded("seek", seek, nullptr);
    guarded("analysis", analysis, nullptr);
    guarded("hotcue", hotcue, nullptr);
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
