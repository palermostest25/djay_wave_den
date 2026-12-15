// djay Wave bridge: a small DLL Wave loads into djay Pro (Windows). It talks to djay's own Objective-C objects (djay on
// Windows runs on libobjc2) and offers Wave two named pipes: state out (one JSON line ~50 times a second) and commands
// in (one text line each). Every call into djay is guarded; a failure is logged, never fatal to djay.
//   \\.\pipe\djay_wave_state   -> {"v":1,"decks":[{"n":1,"loaded":true,"playing":true,"time":12.3,...}, ...]}
//   and once per song, "analysis" (sections, tempo, key) and "wave" (djay's own waveform and beat grid) lines
//   \\.\pipe\djay_wave_cmd     <- play N | pause N | seek N SECONDS | sync N 0|1 | set N WHAT VALUE | load N PATH | loop N A B | loopoff N | grab 0|1
#include <windows.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <share.h>

namespace {

using Id = void *;
using Sel = void *;
FILE *g_log = nullptr;
void *g_msgSend = nullptr;
Id (*g_getClass)(const char *) = nullptr;
Sel (*g_selRegister)(const char *) = nullptr;
const char *(*g_className)(void *) = nullptr;
void *(*g_objectGetClass)(Id) = nullptr;
void *(*g_instanceVariable)(void *, const char *) = nullptr;  // class_getInstanceVariable
ptrdiff_t (*g_ivarOffset)(void *) = nullptr;
void *(*g_poolPush)() = nullptr;
void (*g_poolPop)(void *) = nullptr;

void say(const char *fmt, ...) {
    if (!g_log) return;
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
Id nsString(const char *utf8) { return send<Id>(cls("NSString"), "stringWithUTF8String:", utf8); }
const char *utf8(Id s) { return s ? send<const char *>(s, "UTF8String") : ""; }
bool can(Id o, const char *sel) { return o && send<int>(o, "respondsToSelector:", g_selRegister(sel)); }

Id g_turntable[4] = {};
HWND g_main = nullptr;
WNDPROC g_oldProc = nullptr;
constexpr UINT kRun = WM_APP + 0x235;

// ---- loop emulation: djay's own loop needs a beat grid, so the bridge holds a region and jumps back itself
struct Loop { volatile LONG active; volatile float a, b; };
Loop g_loop[4] = {};

// ---- djay starts a track as soon as it is loaded from outside. A load from Wave must never start playing on its own
// (it may be heard by a room): a deck that was stopped is held stopped until the new song is in.
struct LoadGuard { volatile LONG active; ULONGLONG until, settled; Id songBefore; };
LoadGuard g_guard[4] = {};

void guardLoads() {
    for (int i = 0; i < 4; ++i) {
        LoadGuard &g = g_guard[i];
        if (!g.active) continue;
        __try {
            Id t = g_turntable[i];
            Id song = send<Id>(t, "song");
            const bool loading = send<int>(t, "loading") != 0;
            const bool fresh = song != g.songBefore;
            const ULONGLONG now = GetTickCount64();
            if (fresh && !loading && !g.settled) g.settled = now;
            if (send<int>(t, "isPlaying")) {
                if (fresh || loading) {
                    send<void>(t, "setIsPlaying:", 0);
                    say("deck %d: held stopped after the load", i + 1);
                } else g.active = 0;  // the old song was started meanwhile: that was the DJ
            }
            if ((g.settled && now - g.settled > 1000) || now > g.until) g.active = 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) { g.active = 0; }
    }
}

// ---- calls on djay's main thread (posted, never waited for)
struct Job { int deck; char text[1024]; };

void loadOnMain(Job *job) {
    Id t = g_turntable[job->deck];
    wchar_t wide[1024];
    MultiByteToWideChar(CP_UTF8, 0, job->text, -1, wide, 1024);
    char path[1024];
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof path, nullptr, nullptr);
    Id url = send<Id>(cls("NSURL"), "fileURLWithPath:", nsString(path));
    Id track = send<Id>(send<Id>(cls("ARFileTrack"), "alloc"), "initWithURL:", url);
    Id loader = send<Id>(cls("ARSongLoader"), "sharedInstance");
    if (track && loader) {
        int ok = send<int>(loader, "loadTrack:onTurntable:undoable:userInfo:", track, t, 0, static_cast<Id>(nullptr));
        say("load deck %d %s -> %d", job->deck + 1, path, ok);
    } else say("load deck %d failed: track %p loader %p", job->deck + 1, track, loader);
}

// Everything that touches djay's decks runs on djay's main thread: djay swaps a deck's song objects there, so reading or
// driving them from the bridge's own threads could catch one half freed and take djay down. The bridge's threads post
// the work and wait for it; only pipes and timing are theirs.
constexpr UINT kCall = WM_APP + 0x236;
struct Call { void (*work)(void *); void *with; HANDLE done; };

void doCall(Call *call) {
    void *pool = g_poolPush ? g_poolPush() : nullptr;
    __try {
        call->work(call->with);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        say("exception in a call on djay's main thread");
    }
    if (pool && g_poolPop) g_poolPop(pool);
}

void onDjay(void (*work)(void *), void *with) {
    static __declspec(thread) HANDLE done = nullptr;
    if (!done) done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Call call{work, with, done};
    if (!g_main || !done) { doCall(&call); return; }
    if (!PostMessageW(g_main, kCall, 0, reinterpret_cast<LPARAM>(&call))) return;
    // as long as it takes: ``call`` must outlive the message. A window that is gone takes its messages with it.
    while (WaitForSingleObject(done, 500) == WAIT_TIMEOUT)
        if (!IsWindow(g_main)) return;
}

LRESULT CALLBACK subclass(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == kCall) {
        Call *call = reinterpret_cast<Call *>(l);
        const HANDLE done = call->done;
        doCall(call);
        SetEvent(done);
        return 1;
    }
    if (m == kRun) {
        Job *job = reinterpret_cast<Job *>(l);
        __try {
            loadOnMain(job);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            say("exception in load on main thread");
        }
        HeapFree(GetProcessHeap(), 0, job);
        return 1;
    }
    return CallWindowProcW(g_oldProc, h, m, w, l);
}

BOOL CALLBACK pick(HWND h, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r{};
    GetWindowRect(h, &r);
    if (!g_main && r.right - r.left > 300) g_main = h;
    return TRUE;
}

bool findDecks() {
    __try {
        Id controller = send<Id>(cls("ARAudioController"), "sharedInstance");
        const char *getters[4] = {"turntable1", "turntable2", "turntable3", "turntable4"};
        for (int i = 0; i < 4; ++i) {
            Id audio = send<Id>(controller, getters[i]);
            g_turntable[i] = audio ? send<Id>(audio, "turntable") : nullptr;
        }
        return g_turntable[0] && g_turntable[1] && g_turntable[2] && g_turntable[3];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- the controller's browser controls. djay reads the controller itself (any controller it has a map for, with no
// sharing needed from Windows), so the bridge takes them from inside djay: its music library actions, which every map
// ends in, and the packets its processors are given. While grabbed (Wave is in front) they go to Wave instead of
// djay's hidden library, as {"v":1,"ctl":[...]} lines: djay's actions, each with the control that caused it, and the
// raw messages for what djay has no action for (the browse knob's push on some controllers).
void *(*g_instanceMethod)(void *, Sel) = nullptr;                    // class_getInstanceMethod
void *(*g_setImplementation)(void *, void *) = nullptr;              // method_setImplementation
volatile LONG g_grab = 0;
bool g_controlsHooked = false;
constexpr int kControls = 64, kControlSize = 160;
SRWLOCK g_ctlLock = SRWLOCK_INIT;
char g_ctl[kControls][kControlSize];
int g_ctlCount = 0;
__declspec(thread) int t_status = 0, t_data = 0;                     // the control whose action djay is carrying out

void pushControl(const char *entry) {
    AcquireSRWLockExclusive(&g_ctlLock);
    if (g_ctlCount < kControls) strncpy_s(g_ctl[g_ctlCount++], entry, _TRUNCATE);
    ReleaseSRWLockExclusive(&g_ctlLock);
}
void action(const char *name, double value) {
    char e[kControlSize];
    std::snprintf(e, sizeof e, "{\"a\":\"%s\",\"v\":%.3f,\"s\":%d,\"d\":%d}", name, value, t_status, t_data);
    pushControl(e);
}

// Each hooked action: while grabbed it goes to Wave alone, otherwise to djay as ever.
#define BUTTON(name)                                     \
    void (*old_##name)(Id, Sel, int) = nullptr;          \
    void hook_##name(Id self, Sel cmd, int v) {          \
        if (g_grab) action(#name, v);                    \
        else old_##name(self, cmd, v);                   \
    }
#define ROTARY(name)                                     \
    void (*old_##name)(Id, Sel, float) = nullptr;        \
    void hook_##name(Id self, Sel cmd, float v) {        \
        if (g_grab) action(#name, v);                    \
        else old_##name(self, cmd, v);                   \
    }                                                    \
    void (*oldOn_##name)(Id, Sel, float, Id) = nullptr;  \
    void hookOn_##name(Id self, Sel cmd, float v, Id d) {\
        if (g_grab) action(#name, v);                    \
        else oldOn_##name(self, cmd, v, d);              \
    }
ROTARY(libraryRotary) ROTARY(sectionRotary)
BUTTON(libraryUp) BUTTON(libraryDown) BUTTON(libraryBack) BUTTON(librarySelect) BUTTON(toggleLibrarySource)
BUTTON(toggleLibraryVisible) BUTTON(load1) BUTTON(load2) BUTTON(load3) BUTTON(load4) BUTTON(load1NoInstantDouble)
BUTTON(load2NoInstantDouble) BUTTON(load3NoInstantDouble) BUTTON(load4NoInstantDouble) BUTTON(loadSelection)
#undef BUTTON
#undef ROTARY

void (*old_modelValue)(Id, Sel, Id, Id, Id, Id, Id) = nullptr;
void hook_modelValue(Id self, Sel cmd, Id value, Id keyPath, Id target, Id mapping, Id metadata) {
    const int status = t_status, data = t_data;
    __try {
        if (mapping && can(mapping, "midiStatus")) {
            t_status = send<signed char>(mapping, "midiStatus") & 0xFF;
            t_data = send<signed char>(mapping, "midiData") & 0xFF;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    old_modelValue(self, cmd, value, keyPath, target, mapping, metadata);
    t_status = status;
    t_data = data;
}

// Which controller, for Wave to know its layout: the port's name and djay's class for it ("PioneerDDJFLX10Processor").
void controllerName(Id processor, char *out, size_t size) {
    out[0] = 0;
    char port[48] = "";
    __try {
        Id endpoint = can(processor, "endpoint") ? send<Id>(processor, "endpoint") : nullptr;
        Id name = endpoint && can(endpoint, "deviceName") ? send<Id>(endpoint, "deviceName") : nullptr;
        if (name && can(name, "UTF8String")) {
            size_t n = 0;
            for (const char *s = utf8(name); s && *s && n + 1 < sizeof port; ++s)
                if (static_cast<unsigned char>(*s) >= 0x20 && *s != '"' && *s != '\\') port[n++] = *s;
            port[n] = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try {
        const char *kind = g_className && g_objectGetClass ? g_className(g_objectGetClass(processor)) : nullptr;
        std::snprintf(out, size, "%s %s", port, kind ? kind : "");
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void (*old_packet)(Id, Sel, const unsigned char *, unsigned short, double) = nullptr;
void hook_packet(Id self, Sel cmd, const unsigned char *bytes, unsigned short length, double at) {
    // Presses, and the knobs of the browser section's channel (every knob at grab 2): never the jog wheels' stream,
    // system exclusive or the clock.
    if (g_grab && bytes && length >= 3 && length <= 12 &&
        (((bytes[0] & 0xF0) == 0x90 && bytes[2]) || bytes[0] == 0xB6 || (g_grab == 2 && (bytes[0] & 0xF0) == 0xB0))) {
        char name[96], hex[32], e[kControlSize];
        controllerName(self, name, sizeof name);
        for (int i = 0; i < length; ++i) std::snprintf(hex + i * 2, 3, "%02x", bytes[i]);
        std::snprintf(e, sizeof e, "{\"dev\":\"%s\",\"m\":\"%s\"}", name, hex);
        pushControl(e);
    }
    old_packet(self, cmd, bytes, length, at);
}

template <class F> bool hook(const char *className, const char *selector, F replacement, F *old) {
    Id c = cls(className);
    void *method = c ? g_instanceMethod(c, g_selRegister(selector)) : nullptr;
    if (!method) {
        say("controller: djay has no -[%s %s]", className, selector);
        return false;
    }
    *old = reinterpret_cast<F>(g_setImplementation(method, reinterpret_cast<void *>(replacement)));
    return true;
}

void hookControls() {
    if (!g_instanceMethod || !g_setImplementation) return;
    __try {
        const char *library = "ARMidiMusicLibrary";
#define BUTTON(name, selector) hook(library, selector, hook_##name, &old_##name)
        bool ok = BUTTON(load1, "setLoad1:");
        ok = BUTTON(load2, "setLoad2:") && ok;
        ok = BUTTON(load3, "setLoad3:") && ok;
        ok = BUTTON(load4, "setLoad4:") && ok;
        ok = BUTTON(toggleLibraryVisible, "setToggleLibraryVisible:") && ok;
        ok = hook(library, "setLibraryRotary:", hook_libraryRotary, &old_libraryRotary) && ok;
        BUTTON(libraryBack, "setLibraryBack:");
        BUTTON(libraryUp, "setLibraryUp:");
        BUTTON(libraryDown, "setLibraryDown:");
        BUTTON(librarySelect, "setLibrarySelect:");
        BUTTON(toggleLibrarySource, "setToggleLibrarySource:");
        BUTTON(load1NoInstantDouble, "setLoad1NoInstantDouble:");
        BUTTON(load2NoInstantDouble, "setLoad2NoInstantDouble:");
        BUTTON(load3NoInstantDouble, "setLoad3NoInstantDouble:");
        BUTTON(load4NoInstantDouble, "setLoad4NoInstantDouble:");
        BUTTON(loadSelection, "setLoadSelection:");
#undef BUTTON
        hook(library, "setLibraryRotary:onTurntable:", hookOn_libraryRotary, &oldOn_libraryRotary);
        hook(library, "setSectionRotary:", hook_sectionRotary, &old_sectionRotary);
        hook(library, "setSectionRotary:onTurntable:", hookOn_sectionRotary, &oldOn_sectionRotary);
        hook("ARMidiPacketProcessor", "setMidiModelValue:forKeyPath:onTarget:forMapping:metadata:", hook_modelValue, &old_modelValue);
        hook("ARMidiPacketProcessor", "processMidiPacket:withLength:atTime:", hook_packet, &old_packet);
        g_controlsHooked = ok;
        say("controller: %s", ok ? "its browser controls can go to Wave" : "djay's library actions were not all found");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        say("controller: could not hook djay's actions");
    }
}

// ---- state
void jsonString(char *out, size_t size, const char *s) {
    size_t n = 0;
    for (; *s && n + 8 < size; ++s) {
        unsigned char c = static_cast<unsigned char>(*s);
        if (c == '"' || c == '\\') { out[n++] = '\\'; out[n++] = static_cast<char>(c); }
        else if (c < 0x20) { n += static_cast<size_t>(std::snprintf(out + n, size - n, "\\u%04x", c)); }
        else out[n++] = static_cast<char>(c);
    }
    out[n] = 0;
}

// Seconds on the performance counter: the same clock Wave's steady_clock reads, in either process.
double clockSeconds() {
    LARGE_INTEGER count{}, rate{};
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&rate);
    return double(count.QuadPart) / double(rate.QuadPart);
}

// ---- the deck's player settings, as a CDJ has them: djay's QUANTIZE and its beat value, key lock (a CDJ's MASTER
// TEMPO), SLIP, the beat-jump length, the jog wheel's vinyl mode and the tempo fader's range. Turntable has all but the
// range, which djay keeps in its BPM options (ARBPMOptionsUIModel, one per deck, made once and kept).
Id g_bpmModel[4] = {};
char g_ranges[4][128] = {};
Id bpmModel(int i) {
    if (g_bpmModel[i] || !g_turntable[i]) return g_bpmModel[i];
    Id c = cls("ARBPMOptionsUIModel");
    Id made = c ? send<Id>(c, "alloc") : nullptr;
    if (!made || !can(made, "initWithTurntable:")) return nullptr;
    g_bpmModel[i] = send<Id>(made, "initWithTurntable:", g_turntable[i]);
    // the ranges djay offers, as fractions (0.08 for ±8%), said once
    Id list = g_bpmModel[i] && can(g_bpmModel[i], "tempoSliderRanges") ? send<Id>(g_bpmModel[i], "tempoSliderRanges") : nullptr;
    size_t n = static_cast<size_t>(std::snprintf(g_ranges[i], sizeof g_ranges[i], "["));
    const unsigned long long count = list ? send<unsigned long long>(list, "count") : 0;
    for (unsigned long long k = 0; k < count && k < 10 && n + 12 < sizeof g_ranges[i]; ++k) {
        Id number = send<Id>(list, "objectAtIndex:", k);
        n += static_cast<size_t>(std::snprintf(g_ranges[i] + n, sizeof g_ranges[i] - n, "%s%.4f", k ? "," : "", number ? send<double>(number, "doubleValue") : 0.0));
    }
    std::snprintf(g_ranges[i] + n, sizeof g_ranges[i] - n, "]");
    say("deck %d tempo ranges %s", i + 1, g_ranges[i]);
    return g_bpmModel[i];
}

float beatsOf(Id interval) { return interval && can(interval, "floatValue") ? send<float>(interval, "floatValue") : -1.0f; }
int flagOf(Id t, const char *sel) { return can(t, sel) ? (send<int>(t, sel) & 0xff ? 1 : 0) : -1; }

// As JSON fields, each ending in a comma; -1 where this djay doesn't have it.
void playerJson(int i, char *out, size_t size) {
    Id t = g_turntable[i];
    Id model = bpmModel(i);
    const double range = model && can(model, "tempoSliderRange") ? send<double>(model, "tempoSliderRange") : -1.0;
    std::snprintf(out, size, "\"q\":%d,\"qb\":%.4f,\"mt\":%d,\"slip\":%d,\"jump\":%.4f,\"vinyl\":%d,\"range\":%.4f,\"ranges\":%s,",
                  flagOf(t, "cueQuantize"), double(can(t, "cueQuantization") ? beatsOf(send<Id>(t, "cueQuantization")) : -1.0f),
                  flagOf(t, "preservesPitch"), flagOf(t, "slipMode"),
                  double(can(t, "skippingBeatInterval") ? beatsOf(send<Id>(t, "skippingBeatInterval")) : -1.0f),
                  flagOf(t, "scratchingMode"), range, g_ranges[i][0] ? g_ranges[i] : "[]");
}

// "set N WHAT VALUE": quantize 0|1, qbeats B, keylock 0|1, slip 0|1, jump B, vinyl 0|1, range FRACTION (the nearest djay
// offers). B in beats (0.125 to 32).
bool setPlayer(int i, const char *what, float v) {
    Id t = g_turntable[i];
    const int on = v != 0 ? 1 : 0;
    auto interval = [](float beats) { Id c = cls("BeatInterval"); return c ? send<Id>(c, "withFloat:", beats) : nullptr; };
    if (!std::strcmp(what, "quantize") && can(t, "setCueQuantize:")) send<void>(t, "setCueQuantize:", on);
    else if (!std::strcmp(what, "keylock") && can(t, "setPreservesPitch:")) send<void>(t, "setPreservesPitch:", on);
    else if (!std::strcmp(what, "slip") && can(t, "setSlipMode:")) send<void>(t, "setSlipMode:", on);
    else if (!std::strcmp(what, "vinyl") && can(t, "setScratchingMode:")) send<void>(t, "setScratchingMode:", on);
    else if (!std::strcmp(what, "qbeats") && v > 0 && can(t, "setCueQuantization:")) {
        Id b = interval(v);
        if (!b) return false;
        send<void>(t, "setCueQuantization:", b);
    } else if (!std::strcmp(what, "jump") && v > 0 && can(t, "setSkippingBeatInterval:")) {
        Id b = interval(v);
        if (!b) return false;
        send<void>(t, "setSkippingBeatInterval:", b);
    } else if (!std::strcmp(what, "range") && v > 0) {
        Id model = bpmModel(i);
        Id list = model && can(model, "tempoSliderRanges") ? send<Id>(model, "tempoSliderRanges") : nullptr;
        const unsigned long long count = list ? send<unsigned long long>(list, "count") : 0;
        long long best = -1;
        double distance = 1e9;
        for (unsigned long long k = 0; k < count; ++k) {
            Id number = send<Id>(list, "objectAtIndex:", k);
            const double d = number ? std::fabs(send<double>(number, "doubleValue") - double(v)) : 1e9;
            if (d < distance) { distance = d; best = static_cast<long long>(k); }
        }
        if (best < 0 || !can(model, "setTempoSliderRangeIndex:")) return false;
        send<void>(model, "setTempoSliderRangeIndex:", best);
        if (can(t, "adjustTempoMinMaxValuesAccordingToPrefs")) send<void>(t, "adjustTempoMinMaxValuesAccordingToPrefs");
    } else return false;
    say("deck %d %s %.3f", i + 1, what, double(v));
    return true;
}

// One deck as JSON. Plain C so it can sit inside __try.
bool deckJson(int i, char *out, size_t size) {
    __try {
        Id t = g_turntable[i];
        Id track = send<Id>(t, "songTrack");
        char name[512] = "", artist[512] = "", path[1024] = "";
        if (track) {
            Id n = send<Id>(track, "name");
            Id a = can(track, "artist") ? send<Id>(track, "artist") : nullptr;
            Id u = can(track, "URL") ? send<Id>(track, "URL") : nullptr;
            Id p = u ? send<Id>(u, "path") : nullptr;
            jsonString(name, sizeof name, utf8(n));
            jsonString(artist, sizeof artist, utf8(a));
            jsonString(path, sizeof path, utf8(p));
        }
        // when the position was read: Wave runs the waveform on from here, not from when the line arrived
        const double at = clockSeconds();
        const double audioTime = double(send<float>(t, "currentAudioTime"));
        const long long key = track && can(t, "displayKeyIndex") ? send<long long>(t, "displayKeyIndex") : -1;
        // the loop djay itself has on the deck (its loop buttons, pads or a controller's), else one Wave asked for
        bool loop = g_loop[i].active != 0;
        double loopA = double(g_loop[i].a), loopB = double(g_loop[i].b);
        const bool busy = send<signed char>(t, "loading") != 0;   // a deck mid-load is left alone
        if (!loop && !busy && track && can(t, "looping") && can(t, "loopStart") && can(t, "loopEnd") && send<signed char>(t, "looping")) {
            loopA = double(send<float>(t, "loopStart"));
            loopB = double(send<float>(t, "loopEnd"));
            loop = loopB > loopA && loopA > -3600 && loopB < 86400;
        }
        // LOOP IN pressed and no OUT yet: where the loop will start
        const bool armed = !loop && !busy && track && can(t, "loopInPointArmed") && can(t, "virtualLoopStart") && send<int>(t, "loopInPointArmed") != 0;
        const double loopIn = armed ? double(send<float>(t, "virtualLoopStart")) : -1.0;
        // whether djay's SYNC button is lit (its controller light too): on from the press, even on a stopped deck,
        // while syncMode only follows once the deck plays
        const int sync = can(t, "syncButtonState") ? send<int>(t, "syncButtonState") : send<int>(t, "syncMode") & 0xff;
        // djay's hot cues as they are on its pads now (it writes them to its library much later): [pad, start, end or
        // -1, name, colour index]. Its automatic ones are left out. No "cues" at all while there is no song to ask.
        char cues[2200] = "";
        Id song = !busy && track && can(t, "song") ? send<Id>(t, "song") : nullptr;
        if (song && can(song, "cuePoint:")) {
            size_t c = static_cast<size_t>(std::snprintf(cues, sizeof cues, "\"cues\":["));
            bool first = true;
            for (long long pad = 1; pad <= 16 && c + 160 < sizeof cues; ++pad) {
                Id m = send<Id>(song, "cuePoint:", pad);
                if (!m || !can(m, "startTime") || send<signed char>(m, "isMagicCuePoint")) continue;
                const float a = send<float>(m, "startTime");
                if (!(a >= 0 && a < 86400)) continue;
                const float b = send<signed char>(m, "hasRange") ? send<float>(m, "endTime") : -1.0f;
                char comment[96] = "";
                jsonString(comment, sizeof comment, utf8(send<Id>(m, "comment")));
                c += static_cast<size_t>(std::snprintf(cues + c, sizeof cues - c, "%s[%lld,%.4f,%.4f,\"%s\",%lld]", first ? "" : ",", pad, double(a), double(b), comment, send<long long>(m, "colorIndex")));
                first = false;
            }
            std::snprintf(cues + c, sizeof cues - c, "],");
        }
        char player[300] = "";
        playerJson(i, player, sizeof player);
        std::snprintf(out, size,
                      "{%s\"n\":%d,\"at\":%.6f,\"songBpm\":%.3f,\"key\":%lld,\"loaded\":%s,\"loading\":%s,\"playing\":%s,\"time\":%.4f,\"dur\":%.3f,\"bpm\":%.3f,\"rate\":%.5f,\"sync\":%d,\"master\":%s,\"keySync\":%s,%s"
                      "\"loop\":%s,\"loopA\":%.4f,\"loopB\":%.4f,\"loopIn\":%.4f,\"name\":\"%s\",\"artist\":\"%s\",\"path\":\"%s\"}",
                      cues, i + 1, at, !busy && track && can(t, "bpm") ? double(send<float>(t, "bpm")) : 0.0, key, track ? "true" : "false", send<int>(t, "loading") ? "true" : "false", send<int>(t, "isPlaying") ? "true" : "false",
                      audioTime,double(send<float>(t, "songDuration")), double(send<float>(t, "displayBPM")),
                      double(send<float>(t, "currentAudioRate")), sync, send<int>(t, "isSyncMaster") ? "true" : "false",
                      !busy && track && can(t, "isKeyMatched") && send<int>(t, "isKeyMatched") ? "true" : "false", player,
                      loop ? "true" : "false", loop ? loopA : 0.0, loop ? loopB : 0.0, loopIn >= 0 && loopIn < 86400 ? loopIn : -1.0, name, artist, path);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        std::snprintf(out, size, "{\"n\":%d,\"loaded\":false}", i + 1);
        return false;
    }
}


// ---- what djay knows about the song loaded on a deck: its structure, vocals and kick drums, tempo and key over time
size_t arrayCount(Id a) { return a ? static_cast<size_t>(send<unsigned long long>(a, "count")) : 0; }

// A region-like object (a song segment, a vocal or kick region) as [start,end,type,energy,"name"] into out. djay names a
// segment in its description ("<SongSegment 0x..: Drop @ 23.71>"): that is where the name comes from.
int regionJson(Id r, char *out, size_t size) {
    if (!r) return 0;
    float a = 0, b = 0, energy = 0;
    unsigned long long type = 0;
    if (can(r, "startTime")) a = send<float>(r, "startTime");
    if (can(r, "endTime")) b = send<float>(r, "endTime");
    if (can(r, "type")) type = send<unsigned long long>(r, "type");
    if (can(r, "energy")) energy = send<float>(r, "energy");
    char name[64] = "";
    if (can(r, "description")) {
        const char *d = utf8(send<Id>(r, "description"));
        const char *colon = d ? std::strstr(d, ": ") : nullptr;
        const char *at = colon ? std::strstr(colon, " @") : nullptr;
        if (colon && at && at > colon + 2 && at - colon - 2 < 40) { std::memcpy(name, colon + 2, size_t(at - colon - 2)); name[at - colon - 2] = 0; }
    }
    return std::snprintf(out, size, "[%.3f,%.3f,%llu,%.3f,\"%s\"]", double(a), double(b), type, double(energy), name);
}

size_t regionsJson(Id array, char *out, size_t size, const char *name, int deck, bool describe) {
    size_t n = static_cast<size_t>(std::snprintf(out, size, "\"%s\":[", name));
    const size_t count = arrayCount(array);
    for (size_t i = 0; i < count && i < 400 && n + 120 < size; ++i) {
        Id r = send<Id>(array, "objectAtIndex:", static_cast<unsigned long long>(i));
        if (describe && i < 3 && r && can(r, "description")) say("deck %d %s[%zu] %s", deck + 1, name, i, utf8(send<Id>(r, "description")));
        if (i) out[n++] = ',';
        n += static_cast<size_t>(regionJson(r, out + n, size - n));
    }
    n += static_cast<size_t>(std::snprintf(out + n, size - n, "]"));
    return n;
}

// Returns true once the structure is known (or it never will be); false to try again soon.
bool analysisJson(int i, int tries, char *out, size_t size) {
    __try {
        Id t = g_turntable[i];
        Id song = can(t, "song") ? send<Id>(t, "song") : nullptr;
        if (!song) return false;
        const bool hasSeg = can(song, "hasSongSegments") && send<int>(song, "hasSongSegments");
        if (!hasSeg && tries < 60) return false;
        size_t n = static_cast<size_t>(std::snprintf(out, size, "{\"v\":1,\"analysis\":{\"n\":%d,\"hasSeg\":%s,", i + 1, hasSeg ? "true" : "false"));
        Id structure = can(song, "songStructure") ? send<Id>(song, "songStructure") : nullptr;
        Id segments = structure && can(structure, "songSegments") ? send<Id>(structure, "songSegments") : nullptr;
        // each list gets its own share of the line: a long track's could otherwise run off the end of it
        n += regionsJson(segments, out + n, size / 3, "seg", i, true);
        out[n++] = ',';
        n += regionsJson(can(song, "songVocalSegments") ? send<Id>(song, "songVocalSegments") : nullptr, out + n, size / 4, "vocal", i, true);
        out[n++] = ',';
        n += regionsJson(can(song, "songKickDrumSegments") ? send<Id>(song, "songKickDrumSegments") : nullptr, out + n, size / 4, "kick", i, true);
        // tempo and key over the track: only where they change
        const float duration = send<float>(t, "songDuration");
        n += static_cast<size_t>(std::snprintf(out + n, size - n, ",\"bpm\":["));
        float lastBpm = -1;
        bool first = true;
        if (can(song, "currentBpmAtPosition:"))
            for (float at = 0; at < duration && n + 40 < size; at += 0.5f) {
                const float bpm = send<float>(song, "currentBpmAtPosition:", at);
                if (std::fabs(bpm - lastBpm) > 0.02f) { n += static_cast<size_t>(std::snprintf(out + n, size - n, "%s[%.1f,%.3f]", first ? "" : ",", double(at), double(bpm))); first = false; lastBpm = bpm; }
            }
        n += static_cast<size_t>(std::snprintf(out + n, size - n, "],\"keyc\":["));
        long long lastKey = -99;
        first = true;
        if (can(song, "currentKeyIndexAtPosition:"))
            for (float at = 0; at < duration && n + 40 < size; at += 1.0f) {
                const long long key = send<long long>(song, "currentKeyIndexAtPosition:", at);
                if (key != lastKey) { n += static_cast<size_t>(std::snprintf(out + n, size - n, "%s[%.1f,%lld]", first ? "" : ",", double(at), key)); first = false; lastKey = key; }
            }
        n += static_cast<size_t>(std::snprintf(out + n, size - n, "]}}\n"));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        std::snprintf(out, size, "{\"v\":1,\"analysis\":{\"n\":%d,\"hasSeg\":false,\"error\":true}}\n", i + 1);
        return true;
    }
}

// ---- djay's own waveform of the song on a deck, as djay analysed it: a colour and a level per column, and its beat
// grid. It sits in the song's analysis processors, which have no accessors: the instance variables are read directly.
Id ivar(Id o, const char *name) {
    if (!o || !g_instanceVariable || !g_ivarOffset) return nullptr;
    void *v = g_instanceVariable(g_objectGetClass(o), name);   // looks through the superclasses too
    return v ? *reinterpret_cast<Id *>(static_cast<char *>(o) + g_ivarOffset(v)) : nullptr;
}
Id entry(Id dictionary, const char *key) {
    return dictionary && can(dictionary, "objectForKey:") ? send<Id>(dictionary, "objectForKey:", nsString(key)) : nullptr;
}
struct Bytes { const unsigned char *at = nullptr; size_t size = 0; };
Bytes bytesOf(Id data) {
    Bytes b;
    if (!data || !can(data, "bytes")) return b;
    b.size = static_cast<size_t>(send<unsigned long long>(data, "length"));
    b.at = static_cast<const unsigned char *>(send<const void *>(data, "bytes"));
    if (!b.at || b.size > 8u * 1024 * 1024) b.size = 0;
    return b;
}
double numberIn(Id dictionary, const char *key) {
    Id v = entry(dictionary, key);
    return v && can(v, "doubleValue") ? send<double>(v, "doubleValue") : 0;
}

struct Text {  // a line built in one heap block
    char *at;
    size_t n, size;
    void add(const char *fmt, ...) {
        if (n + 1 >= size) return;
        va_list a;
        va_start(a, fmt);
        const int k = std::vsnprintf(at + n, size - n, fmt, a);
        va_end(a);
        if (k > 0) n = n + size_t(k) < size ? n + size_t(k) : size - 1;
    }
    void base64(const unsigned char *d, size_t len) {
        static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (size_t i = 0; i < len && n + 5 < size; i += 3) {
            const unsigned v = unsigned(d[i]) << 16 | (i + 1 < len ? unsigned(d[i + 1]) << 8 : 0u) | (i + 2 < len ? unsigned(d[i + 2]) : 0u);
            at[n++] = t[v >> 18 & 63];
            at[n++] = t[v >> 12 & 63];
            at[n++] = i + 1 < len ? t[v >> 6 & 63] : '=';
            at[n++] = i + 2 < len ? t[v & 63] : '=';
        }
        at[n] = 0;
    }
};

// The "wave" line for deck i, in a block the caller frees; nullptr while djay is still analysing the song.
char *waveJson(int i, int tries, size_t *length) {
    char *out = nullptr;
    __try {
        Id t = g_turntable[i];
        Id track = send<Id>(t, "songTrack");
        Id song = can(t, "song") ? send<Id>(t, "song") : nullptr;
        if (!track || !song || send<int>(t, "loading")) return nullptr;
        Id processors = ivar(song, "m_processors");
        Id colourInfo = ivar(entry(processors, "waveColorsInfo"), "_processedAnalyzeInfo");
        Id levelInfo = ivar(entry(processors, "waveInfo"), "_processedAnalyzeInfo");
        const Bytes colours = bytesOf(entry(colourInfo, "normalRateWaveSamplesColors"));
        const Bytes peak = bytesOf(entry(levelInfo, "normalRateWaveSamplesPeak"));
        const Bytes rms = bytesOf(entry(levelInfo, "normalRateWaveSamplesRMS"));
        const double rate = numberIn(colourInfo, "normalRateSampleRate");
        const double total = numberIn(colourInfo, "normalRateTotalNumSamplesColors");
        const double levelRate = numberIn(levelInfo, "normalRateWaveFinalSampleRate");
        const double levelTotal = numberIn(levelInfo, "normalRateTotalNumSamples");
        const float duration = send<float>(t, "songDuration");
        // whole only when every column djay says there will be is there
        if (rate <= 0 || levelRate <= 0 || duration <= 0 || colours.size < 2 || peak.size < 1) return nullptr;
        if (total <= 0 || colours.size < size_t(total) * 2 || levelTotal <= 0 || peak.size < size_t(levelTotal)) return nullptr;
        if (std::fabs(total / rate - double(duration)) > 2) return nullptr;
        Id beats = ivar(ivar(song, "_analysisResult"), "_processedBeats");
        Id positions = ivar(beats, "_positions");
        Id bars = ivar(beats, "_barPositions");
        const size_t nBeats = arrayCount(positions) < 20000 ? arrayCount(positions) : 20000;
        const size_t nBars = arrayCount(bars);
        if (!nBeats && tries < 30) return nullptr;   // the beat grid comes a little after the waveform
        const size_t colourBytes = size_t(total) * 2, peakBytes = size_t(levelTotal);
        const size_t rmsBytes = rms.size < peakBytes ? rms.size : peakBytes;
        const size_t size = (colourBytes + peakBytes + rmsBytes) / 3 * 4 + nBeats * 16 + 8192;
        out = static_cast<char *>(HeapAlloc(GetProcessHeap(), 0, size));
        if (!out) return nullptr;
        Text x{out, 0, size};
        char name[512] = "", path[1024] = "";
        jsonString(name, sizeof name, utf8(send<Id>(track, "name")));
        Id url = can(track, "URL") ? send<Id>(track, "URL") : nullptr;
        jsonString(path, sizeof path, utf8(url ? send<Id>(url, "path") : nullptr));
        x.add("{\"v\":1,\"wave\":{\"n\":%d,\"name\":\"%s\",\"path\":\"%s\",\"dur\":%.3f,\"rate\":%.6f,\"levelRate\":%.6f,\"colors\":\"", i + 1, name, path,
              double(duration), rate, levelRate);
        x.base64(colours.at, colourBytes);
        x.add("\",\"peak\":\"");
        x.base64(peak.at, peakBytes);
        x.add("\",\"rms\":\"");
        x.base64(rms.at, rmsBytes);
        x.add("\",\"beats\":[");
        for (size_t k = 0; k < nBeats; ++k)
            x.add("%s%.4f", k ? "," : "", send<double>(send<Id>(positions, "objectAtIndex:", static_cast<unsigned long long>(k)), "doubleValue"));
        x.add("],\"bars\":[");
        for (size_t k = 0; k < nBeats && k < nBars; ++k)
            x.add("%s%d", k ? "," : "", send<int>(send<Id>(bars, "objectAtIndex:", static_cast<unsigned long long>(k)), "intValue"));
        x.add("]}}\n");
        *length = x.n;
        return out;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out) HeapFree(GetProcessHeap(), 0, out);
        say("exception reading the waveform of deck %d", i + 1);
        return nullptr;
    }
}

void checkLoops() {
    for (int i = 0; i < 4; ++i) {
        if (!g_loop[i].active) continue;
        __try {
            Id t = g_turntable[i];
            float now = send<float>(t, "currentAudioTime");
            if (send<int>(t, "isPlaying") && now >= g_loop[i].b) send<void>(t, "setStartPosition:tripsMuteUntilCue:", g_loop[i].a, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

// How djay writes keys, its own setting: 0 major names only, 1 musical (Am), 2 Open Key, 3 Camelot.
long long djayKeyFormat() {
    __try {
        Id defaults = send<Id>(cls("NSUserDefaults"), "standardUserDefaults");
        return send<long long>(defaults, "integerForKey:", nsString("DJKeySignatureFormat"));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 1;
    }
}

HANDLE g_statePipe = INVALID_HANDLE_VALUE;
bool g_connected = false;
bool writeLine(const char *line, size_t n) {
    DWORD written = 0;
    OVERLAPPED wov{};
    wov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    BOOL ok = WriteFile(g_statePipe, line, static_cast<DWORD>(n), &written, &wov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        ok = GetOverlappedResultEx(g_statePipe, &wov, &written, 1000, FALSE);
        if (!ok) {  // Wave stopped reading: the write is cancelled before its OVERLAPPED goes away
            CancelIoEx(g_statePipe, &wov);
            GetOverlappedResult(g_statePipe, &wov, &written, TRUE);
        }
    }
    CloseHandle(wov.hEvent);
    return ok != 0;
}
Id g_seenTrack[4] = {};
Id g_seenSong[4] = {};
int g_anaTries[4] = {};
bool g_anaDone[4] = {};
int g_waveTries[4] = {};
bool g_waveDone[4] = {};
int g_waveBeats[4] = {};

// What one tick reads from djay, filled on its main thread and written to Wave from the state thread.
struct Reading {
    int tick;
    char line[24576];
    size_t length;
    char ana[4][24000];
    bool hasAna[4];
    char *wave[4];          // a heap block the state thread frees
    size_t waveLength[4];
};

void readDjay(void *with) {
    Reading &r = *static_cast<Reading *>(with);
    static long long keyFormat = -1;
    if (keyFormat < 0 || r.tick % 50 == 0) keyFormat = djayKeyFormat();
    size_t n = static_cast<size_t>(std::snprintf(r.line, sizeof r.line, "{\"v\":1,\"keyFormat\":%lld,\"controls\":%d,\"sources\":1,\"decks\":[", keyFormat, g_controlsHooked ? 1 : 0));
    for (int i = 0; i < 4; ++i) {
        char d[5600];
        deckJson(i, d, sizeof d);
        n += static_cast<size_t>(std::snprintf(r.line + n, sizeof r.line - n, "%s%s", i ? "," : "", d));
    }
    n += static_cast<size_t>(std::snprintf(r.line + n, sizeof r.line - n, "]}\n"));
    r.length = n;
    // each deck's waveform and song analysis, once djay has them (a new song starts it over)
    for (int i = 0; i < 4; ++i) {
        Id track = nullptr, song = nullptr;
        __try {
            track = send<Id>(g_turntable[i], "songTrack");
            if (can(g_turntable[i], "song")) song = send<Id>(g_turntable[i], "song");
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (track != g_seenTrack[i] || song != g_seenSong[i]) {
            g_seenTrack[i] = track; g_seenSong[i] = song; g_anaTries[i] = 0; g_anaDone[i] = !track;
            g_waveTries[i] = 0; g_waveDone[i] = !track;
        }
        // djay's waveform: as soon as it is whole (looked for twice a second, for two minutes)
        if (!g_waveDone[i] && r.tick % 45 == i * 9) {
            r.wave[i] = waveJson(i, g_waveTries[i], &r.waveLength[i]);
            if (r.wave[i]) g_waveDone[i] = true;
            else if (++g_waveTries[i] > 240) {
                g_waveDone[i] = true;
                say("no waveform from djay for deck %d", i + 1);
            }
        }
        if (g_anaDone[i] || r.tick % 90) continue;   // about once a second
        if (analysisJson(i, ++g_anaTries[i], r.ana[i], sizeof r.ana[i])) g_anaDone[i] = r.hasAna[i] = true;
    }
}

// Loads held stopped and Wave's own loops, every 10 ms while there are any.
void steerDecks(void *) {
    checkLoops();
    guardLoads();
}

DWORD WINAPI stateThread(void *) {
    int tick = 0;
    // 0x2: high resolution (Windows 10 1803 on), without changing the timer for the rest of the system
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2, TIMER_ALL_ACCESS);
    for (;;) {
        LARGE_INTEGER due;
        due.QuadPart = -100000;  // 10 ms
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
        else Sleep(10);
        bool steering = false;
        for (int i = 0; i < 4; ++i) steering = steering || g_loop[i].active || g_guard[i].active;
        if (steering) onDjay(steerDecks, nullptr);
        ++tick;   // controller events go every 10 ms, the decks every 20
        if (g_statePipe == INVALID_HANDLE_VALUE) {
            g_statePipe = CreateNamedPipeA("\\\\.\\pipe\\djay_wave_state", PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 65536, 4096, 0, nullptr);
            if (g_statePipe == INVALID_HANDLE_VALUE) continue;
        }
        static OVERLAPPED ov;
        static bool connecting = false, connected = false;
        if (!connected) {
            if (!connecting) {
                ov = OVERLAPPED{};
                ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                BOOL ok = ConnectNamedPipe(g_statePipe, &ov);
                DWORD err = GetLastError();
                if (ok || err == ERROR_PIPE_CONNECTED) connected = true;
                else if (err == ERROR_IO_PENDING) connecting = true;
            }
            if (connecting && WaitForSingleObject(ov.hEvent, 0) == WAIT_OBJECT_0) { connecting = false; connected = true; }
            if (!connected) continue;
            say("Wave connected to the state pipe");
        }
        {
            static char ctl[kControls * (kControlSize + 1) + 32];
            size_t k = 0;
            AcquireSRWLockExclusive(&g_ctlLock);
            for (int i = 0; i < g_ctlCount; ++i)
                k += static_cast<size_t>(std::snprintf(ctl + k, sizeof ctl - k, "%s%s", i ? "," : "{\"v\":1,\"ctl\":[", g_ctl[i]));
            g_ctlCount = 0;
            ReleaseSRWLockExclusive(&g_ctlLock);
            if (k) {
                k += static_cast<size_t>(std::snprintf(ctl + k, sizeof ctl - k, "]}\n"));
                writeLine(ctl, k);   // a broken pipe shows on the next decks line
            }
        }
        if (tick % 2) continue;
        static Reading r;
        r.tick = tick;
        r.length = 0;
        for (int i = 0; i < 4; ++i) { r.hasAna[i] = false; r.wave[i] = nullptr; r.waveLength[i] = 0; }
        onDjay(readDjay, &r);
        if (!r.length) continue;
        BOOL ok = writeLine(r.line, r.length);
        for (int i = 0; i < 4; ++i) {
            if (r.wave[i]) {
                if (ok) ok = writeLine(r.wave[i], r.waveLength[i]);
                say("waveform sent for deck %d (%zu bytes)", i + 1, r.waveLength[i]);
                HeapFree(GetProcessHeap(), 0, r.wave[i]);
            }
            if (r.hasAna[i] && ok) {
                ok = writeLine(r.ana[i], std::strlen(r.ana[i]));
                say("analysis sent for deck %d (%zu bytes, after %d tries)", i + 1, std::strlen(r.ana[i]), g_anaTries[i]);
            }
        }
        if (!ok) {
            say("state pipe closed");
            g_grab = 0;   // Wave is gone: the controller is djay's again
            DisconnectNamedPipe(g_statePipe);
            connected = false;
            for (int i = 0; i < 4; ++i) { g_seenTrack[i] = nullptr; g_seenSong[i] = nullptr; g_anaDone[i] = false; g_waveDone[i] = false; }
            CloseHandle(ov.hEvent);
        }
    }
}

// ---- commands
// djay's own library, opened large on one of its streaming services (Wave's BEATPORT and SPOTIFY buttons: signing in and
// streaming are djay's own). "back" gives the library its size from before.
int g_wasExpanded = -1;
bool showSource(const char *want) {
    Id controller = send<Id>(cls("CMQMediaLibraryController"), "sharedMediaLibraryController");
    Id panel = controller && can(controller, "showMediaSourceWithIdentifier:") ? send<Id>(controller, "delegate") : nullptr;
    if (!panel || !can(panel, "setLibraryExpanded:")) { say("source: djay's library was not found"); return false; }
    if (!std::strcmp(want, "back")) {
        if (g_wasExpanded == 0) send<void>(panel, "setLibraryExpanded:", 0);
        g_wasExpanded = -1;
        return true;
    }
    if (std::strcmp(want, "beatport") && std::strcmp(want, "spotify")) return false;
    if (g_wasExpanded < 0) g_wasExpanded = send<signed char>(panel, "isLibraryExpanded") ? 1 : 0;
    send<void>(controller, "showMediaSourceWithIdentifier:", send<Id>(cls("NSString"), "stringWithUTF8String:", want));
    send<void>(panel, "presentLibrary");
    send<void>(panel, "setLibraryExpanded:", 1);
    say("source: djay's library on %s", want);
    return true;
}

bool runCommand(const char *line) {
    __try {
        if (!std::strncmp(line, "source ", 7)) return showSource(line + 7);
        int n = 0;
        char verb[32] = "";
        if (std::sscanf(line, "%31s %d", verb, &n) < 2) return false;
        if (!std::strcmp(verb, "grab")) {   // grab 1: the controller's browser controls to Wave; grab 0: to djay
            // grab 2: every knob message too (Wave is learning a control, or was taught one on another channel)
            const LONG level = n < 0 ? 0 : n > 2 ? 2 : n;
            if ((InterlockedExchange(&g_grab, level) != 0) != (level != 0)) say("controller: browser controls to %s", level ? "Wave" : "djay");
            return true;
        }
        if (n < 1 || n > 4) return false;
        int i = n - 1;
        Id t = g_turntable[i];
        const char *rest = std::strchr(std::strchr(line, ' ') + 1, ' ');
        rest = rest ? rest + 1 : "";
        if (!std::strcmp(verb, "play")) { g_guard[i].active = 0; send<void>(t, "setIsPlaying:", 1); }
        else if (!std::strcmp(verb, "pause")) send<void>(t, "setIsPlaying:", 0);
        else if (!std::strcmp(verb, "seek")) send<void>(t, "setStartPosition:tripsMuteUntilCue:", static_cast<float>(std::atof(rest)), 0);
        else if (!std::strcmp(verb, "sync")) send<void>(t, "setSyncMode:", std::atoi(rest));
        else if (!std::strcmp(verb, "set")) {
            char what[24] = "";
            float v = 0;
            if (std::sscanf(rest, "%23s %f", what, &v) != 2) return false;
            return setPlayer(i, what, v);
        }
        else if (!std::strcmp(verb, "loop")) {
            float a = 0, b = 0;
            if (std::sscanf(rest, "%f %f", &a, &b) == 2 && b > a) { g_loop[i].a = a; g_loop[i].b = b; g_loop[i].active = 1; }
        } else if (!std::strcmp(verb, "loopoff")) g_loop[i].active = 0;
        else if (!std::strcmp(verb, "load") && g_main && send<int>(t, "isPlaying")) say("load deck %d refused: it is playing", i + 1);
        else if (!std::strcmp(verb, "load") && g_main) {
            Job *job = static_cast<Job *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Job)));
            job->deck = i;
            std::strncpy(job->text, rest, sizeof job->text - 1);
            g_loop[i].active = 0;
            g_guard[i].songBefore = send<Id>(t, "song");
            g_guard[i].settled = 0;
            g_guard[i].until = GetTickCount64() + 20000;
            g_guard[i].active = 1;
            PostMessageW(g_main, kRun, 0, reinterpret_cast<LPARAM>(job));
        } else return false;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct Command { const char *line; bool ok; };
void commandOnDjay(void *with) {
    Command &c = *static_cast<Command *>(with);
    c.ok = runCommand(c.line);
}

DWORD WINAPI commandThread(void *) {
    for (;;) {
        HANDLE pipe = CreateNamedPipeA("\\\\.\\pipe\\djay_wave_cmd", PIPE_ACCESS_INBOUND, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 4096, 65536, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) { Sleep(1000); continue; }
        if (ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
            char buf[2048];
            size_t have = 0;
            DWORD got = 0;
            while (ReadFile(pipe, buf + have, static_cast<DWORD>(sizeof buf - 1 - have), &got, nullptr) && got) {
                have += got;
                buf[have] = 0;
                char *start = buf, *nl;
                while ((nl = std::strchr(start, '\n'))) {
                    *nl = 0;
                    if (nl > start && nl[-1] == '\r') nl[-1] = 0;
                    Command c{start, false};
                    onDjay(commandOnDjay, &c);
                    if (!c.ok) say("bad command: %s", start);
                    start = nl + 1;
                }
                have = static_cast<size_t>(buf + have - start);
                std::memmove(buf, start, have);
                if (have > sizeof buf - 2) have = 0;
            }
        }
        g_grab = 0;
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }
}

DWORD WINAPI start(void *) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"DJW_OUT", buf, MAX_PATH);
    if (n && n < MAX_PATH) {
        wchar_t path[MAX_PATH + 32];
        swprintf(path, MAX_PATH + 32, L"%ls\\bridge-log.txt", buf);
        g_log = _wfsopen(path, L"w", _SH_DENYNO);
    } else {
        wchar_t temp[MAX_PATH];
        if (GetTempPathW(MAX_PATH, temp)) {
            wchar_t path[MAX_PATH + 32];
            swprintf(path, MAX_PATH + 32, L"%ls\\djay_wave_bridge.log", temp);
            // the run before is kept: if djay ever closes on us, what led to it is still there after it restarts
            wchar_t before[MAX_PATH + 40];
            swprintf(before, MAX_PATH + 40, L"%ls\\djay_wave_bridge.old.log", temp);
            MoveFileExW(path, before, MOVEFILE_REPLACE_EXISTING);
            g_log = _wfsopen(path, L"w", _SH_DENYNO);
        }
    }
    HMODULE objc = GetModuleHandleW(L"objc.dll");
    if (!objc) { say("no objc.dll"); return 1; }
    g_msgSend = reinterpret_cast<void *>(GetProcAddress(objc, "objc_msgSend"));
    g_getClass = reinterpret_cast<Id (*)(const char *)>(GetProcAddress(objc, "objc_getClass"));
    g_selRegister = reinterpret_cast<Sel (*)(const char *)>(GetProcAddress(objc, "sel_registerName"));
    if (!g_msgSend || !g_getClass || !g_selRegister) { say("objc entry points missing"); return 2; }
    g_objectGetClass = reinterpret_cast<void *(*)(Id)>(GetProcAddress(objc, "object_getClass"));
    g_className = reinterpret_cast<const char *(*)(void *)>(GetProcAddress(objc, "class_getName"));
    g_instanceVariable = reinterpret_cast<void *(*)(void *, const char *)>(GetProcAddress(objc, "class_getInstanceVariable"));
    g_ivarOffset = reinterpret_cast<ptrdiff_t (*)(void *)>(GetProcAddress(objc, "ivar_getOffset"));
    g_poolPush = reinterpret_cast<void *(*)()>(GetProcAddress(objc, "objc_autoreleasePoolPush"));
    g_poolPop = reinterpret_cast<void (*)(void *)>(GetProcAddress(objc, "objc_autoreleasePoolPop"));
    if (!g_objectGetClass || !g_instanceVariable) say("no way to read instance variables: no waveform from djay");
    say("autorelease pools: %s", g_poolPush && g_poolPop ? "yes" : "no");
    g_instanceMethod = reinterpret_cast<void *(*)(void *, Sel)>(GetProcAddress(objc, "class_getInstanceMethod"));
    g_setImplementation = reinterpret_cast<void *(*)(void *, void *)>(GetProcAddress(objc, "method_setImplementation"));
    // For as long as it takes: on a new account djay sits at its first-run and sign-in screens first. Giving up would
    // leave this DLL loaded and dead, and loading it again doesn't start it again.
    for (int waited = 0; !findDecks(); ++waited) {
        if (waited == 60) say("no decks yet: still waiting");
        Sleep(1000);
    }
    EnumWindows(pick, 0);
    if (g_main) {
        g_oldProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_main, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(subclass)));
        say("main window %p subclassed", static_cast<void *>(g_main));
    }
    say("bridge ready; decks %p %p %p %p", g_turntable[0], g_turntable[1], g_turntable[2], g_turntable[3]);
    hookControls();
    CreateThread(nullptr, 0, commandThread, nullptr, 0, nullptr);
    stateThread(nullptr);
    return 0;
}

}  // namespace

extern "C" __declspec(dllexport) int djay_wave_bridge_present() { return 1; }

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (HANDLE t = CreateThread(nullptr, 0, start, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
