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

bool can(Id o, const char *sel) { return o && send<int>(o, "respondsToSelector:", g_selRegister(sel)); }

bool guarded(const char *what, void (*fn)(void *), void *ctx);

void audioObjects(void *) {
    Id controller = send<Id>(cls("ARAudioController"), "sharedInstance");
    const char *getters[4] = {"turntable1", "turntable2", "turntable3", "turntable4"};
    for (int i = 0; i < 4; ++i) {
        Id audio = send<Id>(controller, getters[i]);
        g_turntable[i] = audio ? send<Id>(audio, "turntable") : nullptr;
        say("deck %d: Turntable %p (%s)", i + 1, g_turntable[i], nameOf(g_turntable[i]));
    }
}

Id g_model = nullptr;

void midiViaBinder(void *) {
    Id binder = send<Id>(cls("ARMidiModelBinder"), "defaultBinder");
    say("defaultBinder %p (%s) responds midiModel: %d", binder, nameOf(binder), can(binder, "midiModel"));
    g_model = can(binder, "midiModel") ? send<Id>(binder, "midiModel") : nullptr;
    say("binder.midiModel %p (%s)", g_model, nameOf(g_model));
}

void midiViaApplication(void *) {
    Id c = cls("ARMidiModelComponent");
    say("applicationMidiModel: class responds %d", can(c, "applicationMidiModel"));
    if (can(c, "applicationMidiModel")) {
        g_model = send<Id>(c, "applicationMidiModel");
        say("applicationMidiModel %p (%s)", g_model, nameOf(g_model));
    }
}

void midiTurntables(void *) {
    const char *getters[4] = {"turntable1", "turntable2", "turntable3", "turntable4"};
    for (int i = 0; i < 4; ++i) {
        say("model responds %s: %d", getters[i], can(g_model, getters[i]));
        g_midi[i] = can(g_model, getters[i]) ? send<Id>(g_model, getters[i]) : nullptr;
        say("deck %d: ARMidiTurntable %p (%s) its Turntable %p (same %d)", i + 1, g_midi[i], nameOf(g_midi[i]),
            can(g_midi[i], "turntable") ? send<Id>(g_midi[i], "turntable") : nullptr,
            can(g_midi[i], "turntable") && send<Id>(g_midi[i], "turntable") == g_turntable[i]);
    }
}

void objects(void *) {
    guarded("audioObjects", audioObjects, nullptr);
    guarded("midiViaBinder", midiViaBinder, nullptr);
    if (!g_model) guarded("midiViaApplication", midiViaApplication, nullptr);
    if (g_model) guarded("midiTurntables", midiTurntables, nullptr);
}

void describe(const char *label, Id t) {
    Id song = send<Id>(t, "songTrack");
    say("%s: songTrack %p (%s) name '%s' artist '%s' album '%s' url '%s' duration %.2f titleID '%s'", label, song, nameOf(song), song ? utf8(send<Id>(song, "name")) : "",
        song ? utf8(send<Id>(song, "artist")) : "", song ? utf8(send<Id>(song, "album")) : "", song ? utf8(send<Id>(send<Id>(song, "URL"), "absoluteString")) : "",
        song ? double(send<float>(song, "duration")) : 0.0, song ? utf8(send<Id>(song, "titleID")) : "");
}

void step(const char *what) { say("-- %s", what); }

void state(const char *label, Id t) {
    say("%s: playing %d time %.3f cont %.3f rate %.3f phase %.3f barbeat %lld seg %llu start %.3f dur %.2f bpm %.2f display %.2f key %lld loop %d [%.3f..%.3f] sync %d master %d",
        label, send<int>(t, "isPlaying"), double(send<float>(t, "currentAudioTime")), double(send<float>(t, "currentContinuousAudioTime")),
        double(send<float>(t, "currentAudioRate")), double(send<float>(t, "currentAudioPhase")), send<long long>(t, "currentBarBeatCount"),
        send<unsigned long long>(t, "currentSegmentType"), double(send<float>(t, "startPosition")), double(send<float>(t, "songDuration")),
        double(send<float>(t, "bpm")), double(send<float>(t, "displayBPM")), send<long long>(t, "displayKeyIndex"), send<int>(t, "looping"),
        double(send<float>(t, "loopStart")), double(send<float>(t, "loopEnd")), send<int>(t, "syncMode"), send<int>(t, "isSyncMaster"));
}

void dictionary(Id data, int depth) {
    Id keys = send<Id>(data, "allKeys");
    const unsigned long long n = send<unsigned long long>(keys, "count");
    for (unsigned long long i = 0; i < n; ++i) {
        Id k = send<Id>(keys, "objectAtIndex:", i);
        Id v = send<Id>(data, "objectForKey:", k);
        if (std::strstr(nameOf(v), "Data")) say("%*s%s -> %s %llu bytes", depth * 2, "", utf8(k), nameOf(v), send<unsigned long long>(v, "length"));
        else say("%*s%s -> %s", depth * 2, "", utf8(k), nameOf(v));
        if (depth < 2 && std::strstr(nameOf(v), "Dictionary")) dictionary(v, depth + 1);
    }
}

void analysis(void *) {
    Id t = g_turntable[1];
    describe("preloaded deck 2", t);
    Id track = send<Id>(t, "songTrack");
    Id data = track ? send<Id>(track, "mediaObjectAnalysisData") : nullptr;
    say("analysis: %p (%s)", data, nameOf(data));
    if (data) dictionary(data, 1);
    Id beats = send<Id>(t, "beatsArray");
    say("beatsArray %p (%s) count %llu", beats, nameOf(beats), beats ? send<unsigned long long>(beats, "count") : 0ull);
    if (beats && send<unsigned long long>(beats, "count") > 3)
        for (unsigned long long i = 0; i < 3; ++i) {
            Id e = send<Id>(beats, "objectAtIndex:", i);
            say("  beat %llu: %s %.4f", i, nameOf(e), double(send<float>(e, "floatValue")));
        }
    for (long long pad = 1; pad <= 4; ++pad) {
        Id cue = send<Id>(t, "cuePointForPad:", pad);
        say("cue pad %lld: set %d (%s) time %.3f", pad, send<int>(t, "cuePointPadIsSet:", pad), nameOf(cue), cue ? double(send<float>(cue, "time")) : -1.0);
    }
    state("deck 2 now", t);
}

void position(void *) {
    Id t = g_turntable[1];
    for (int i = 0; i < 100; ++i) {
        if (i < 5 || i % 20 == 0)
            say("t+%3d ms: currentAudioTime %.4f rate %.3f phase %.3f", i * 20, double(send<float>(t, "currentAudioTime")),
                double(send<float>(t, "currentAudioRate")), double(send<float>(t, "currentAudioPhase")));
        Sleep(20);
    }
}

void press(Id m, const char *sel) {
    send<void>(m, sel, 1);
    Sleep(150);
    send<void>(m, sel, 0);
}

void control(void *) {
    Id t = g_turntable[1], m = g_midi[1];
    if (!m) { say("control: no midi turntable"); return; }
    state("before", t);
    press(m, "setPlayPause:"); Sleep(900); state("after PLAY/PAUSE press", t);
    press(m, "setPlayPause:"); Sleep(900); state("after PLAY/PAUSE press 2", t);
    press(m, "setCueOrJumpIfAlreadySet1:"); Sleep(900); state("after HOT CUE 1", t);
    press(m, "setStartPoint:"); Sleep(900); state("after START POINT", t);
    press(m, "setAutoLoopOnOff:"); Sleep(1500); state("after AUTO LOOP", t);
    press(m, "setAutoLoopOnOff:"); Sleep(900); state("after AUTO LOOP again", t);
    press(m, "setBpmSync:"); Sleep(900); state("after SYNC", t);
    send<void>(m, "setSpeed:", 1.05f); Sleep(600); state("after SPEED 1.05", t);
    press(m, "setSkipForward8Beats:"); Sleep(900); state("after SKIP FORWARD 8 BEATS", t);
    send<void>(t, "setStartPosition:", 100.0f); Sleep(600); state("after Turntable setStartPosition 100", t);
}

void loadByLibrary(void *path) {
    Id library = send<Id>(cls("ALCMediaLibrary"), "sharedLibrary");
    say("ALCMediaLibrary %p (%s)", library, nameOf(library));
    std::string uri = "file:///C:%5CUsers%5Crunneradmin%5CMusic%5CWave%20Probe%20128.wav";
    Id media = send<Id>(library, "mediaObjectForURI:", str(uri.c_str()));
    say("mediaObjectForURI(%s) -> %p (%s)", uri.c_str(), media, nameOf(media));
    if (!media) {
        uri = std::string("file:///") + static_cast<const char *>(path);
        for (char &c : uri) if (c == '\\') c = '/';
        media = send<Id>(library, "mediaObjectForURI:", str(uri.c_str()));
        say("mediaObjectForURI(%s) -> %p (%s)", uri.c_str(), media, nameOf(media));
    }
    if (!media) return;
    Id t = g_turntable[2];  // deck 3
    Id loader = send<Id>(cls("ARSongLoader"), "sharedInstance");
    const int ok = send<int>(loader, "loadMediaObject:onTurntable:showingErrors:", media, t, 1);
    say("loadMediaObject returned %d", ok);
    for (int i = 0; i < 40; ++i) { Sleep(500); if (!send<int>(t, "loading") && send<float>(t, "songDuration") > 1) break; }
    describe("deck 3 after library load", t);
    state("deck 3", t);
    Id track = send<Id>(t, "songTrack");
    Id data = track ? send<Id>(track, "mediaObjectAnalysisData") : nullptr;
    say("deck 3 analysis data %p (%s)", data, nameOf(data));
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
    g_log = _wfsopen((out + L"\\bridge-log.txt").c_str(), L"w", _SH_DENYNO);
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
    objects(nullptr);
    if (!g_turntable[1]) { say("done"); return 4; }
    char path[MAX_PATH];
    GetEnvironmentVariableA("DJW_TRACK", path, MAX_PATH);
    guarded("analysis", analysis, nullptr);
    guarded("position", position, nullptr);
    say("PLAYING-NOW");
    guarded("control", control, nullptr);
    guarded("loadByLibrary", loadByLibrary, path);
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
