// djay Wave bridge: a small DLL Wave loads into djay Pro (Windows). It talks to djay's own Objective-C objects (djay on
// Windows runs on libobjc2) and offers Wave two named pipes: state out (one JSON line ~50 times a second) and commands
// in (one text line each). Every call into djay is guarded; a failure is logged, never fatal to djay.
//   \\.\pipe\djay_wave_state   -> {"v":1,"decks":[{"n":1,"loaded":true,"playing":true,"time":12.3,...}, ...]}
//   and once per song, "analysis" (sections, tempo, key) and "wave" (djay's own waveform and beat grid) lines
//   \\.\pipe\djay_wave_cmd     <- play N | pause N | seek N SECONDS | sync N 0|1 | load N PATH | loop N A B | loopoff N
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

LRESULT CALLBACK subclass(HWND h, UINT m, WPARAM w, LPARAM l) {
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
        std::snprintf(out, size,
                      "{%s\"n\":%d,\"at\":%.6f,\"songBpm\":%.3f,\"key\":%lld,\"loaded\":%s,\"loading\":%s,\"playing\":%s,\"time\":%.4f,\"dur\":%.3f,\"bpm\":%.3f,\"rate\":%.5f,\"sync\":%d,\"master\":%s,"
                      "\"loop\":%s,\"loopA\":%.4f,\"loopB\":%.4f,\"name\":\"%s\",\"artist\":\"%s\",\"path\":\"%s\"}",
                      cues, i + 1, at, !busy && track && can(t, "bpm") ? double(send<float>(t, "bpm")) : 0.0, key, track ? "true" : "false", send<int>(t, "loading") ? "true" : "false", send<int>(t, "isPlaying") ? "true" : "false",
                      audioTime,double(send<float>(t, "songDuration")), double(send<float>(t, "displayBPM")),
                      double(send<float>(t, "currentAudioRate")), send<int>(t, "syncMode"), send<int>(t, "isSyncMaster") ? "true" : "false",
                      loop ? "true" : "false", loop ? loopA : 0.0, loop ? loopB : 0.0, name, artist, path);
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
    for (size_t i = 0; i < count && i < 400 && n + 80 < size; ++i) {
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
        n += regionsJson(segments, out + n, size - n, "seg", i, true);
        out[n++] = ',';
        n += regionsJson(can(song, "songVocalSegments") ? send<Id>(song, "songVocalSegments") : nullptr, out + n, size - n, "vocal", i, true);
        out[n++] = ',';
        n += regionsJson(can(song, "songKickDrumSegments") ? send<Id>(song, "songKickDrumSegments") : nullptr, out + n, size - n, "kick", i, true);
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

DWORD WINAPI stateThread(void *) {
    int tick = 0;
    // 0x2: high resolution (Windows 10 1803 on), without changing the timer for the rest of the system
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2, TIMER_ALL_ACCESS);
    for (;;) {
        LARGE_INTEGER due;
        due.QuadPart = -100000;  // 10 ms
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
        else Sleep(10);
        checkLoops();
        guardLoads();
        if (++tick % 2) continue;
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
        void *pool = g_poolPush ? g_poolPush() : nullptr;
        char line[24576];
        static long long keyFormat = -1;
        if (keyFormat < 0 || tick % 50 == 0) keyFormat = djayKeyFormat();
        size_t n = static_cast<size_t>(std::snprintf(line, sizeof line, "{\"v\":1,\"keyFormat\":%lld,\"decks\":[", keyFormat));
        for (int i = 0; i < 4; ++i) {
            char d[5600];
            deckJson(i, d, sizeof d);
            n += static_cast<size_t>(std::snprintf(line + n, sizeof line - n, "%s%s", i ? "," : "", d));
        }
        n += static_cast<size_t>(std::snprintf(line + n, sizeof line - n, "]}\n"));
        BOOL ok = writeLine(line, n);
        // each deck's song analysis, once its structure is in (a new song starts it over)
        for (int i = 0; ok && i < 4; ++i) {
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
            if (!g_waveDone[i] && tick % 45 == i * 9) {
                void *pool = g_poolPush ? g_poolPush() : nullptr;
                size_t length = 0;
                char *wave = waveJson(i, g_waveTries[i], &length);
                if (pool && g_poolPop) g_poolPop(pool);
                if (wave) {
                    g_waveDone[i] = true;
                    ok = writeLine(wave, length);
                    say("waveform sent for deck %d (%zu bytes)", i + 1, length);
                    HeapFree(GetProcessHeap(), 0, wave);
                } else if (++g_waveTries[i] > 240) {
                    g_waveDone[i] = true;
                    say("no waveform from djay for deck %d", i + 1);
                }
            }
            if (g_anaDone[i] || tick % 90) continue;   // about once a second
            char ana[24000];
            if (analysisJson(i, ++g_anaTries[i], ana, sizeof ana)) {
                g_anaDone[i] = true;
                ok = writeLine(ana, std::strlen(ana));
                say("analysis sent for deck %d (%zu bytes, after %d tries)", i + 1, std::strlen(ana), g_anaTries[i]);
            }
        }
        if (pool && g_poolPop) g_poolPop(pool);
        if (!ok) {
            say("state pipe closed");
            DisconnectNamedPipe(g_statePipe);
            connected = false;
            for (int i = 0; i < 4; ++i) { g_seenTrack[i] = nullptr; g_seenSong[i] = nullptr; g_anaDone[i] = false; g_waveDone[i] = false; }
            CloseHandle(ov.hEvent);
        }
    }
}

// ---- commands
bool runCommand(const char *line) {
    __try {
        int n = 0;
        char verb[32] = "";
        if (std::sscanf(line, "%31s %d", verb, &n) < 2 || n < 1 || n > 4) return false;
        int i = n - 1;
        Id t = g_turntable[i];
        const char *rest = std::strchr(std::strchr(line, ' ') + 1, ' ');
        rest = rest ? rest + 1 : "";
        if (!std::strcmp(verb, "play")) { g_guard[i].active = 0; send<void>(t, "setIsPlaying:", 1); }
        else if (!std::strcmp(verb, "pause")) send<void>(t, "setIsPlaying:", 0);
        else if (!std::strcmp(verb, "seek")) send<void>(t, "setStartPosition:tripsMuteUntilCue:", static_cast<float>(std::atof(rest)), 0);
        else if (!std::strcmp(verb, "sync")) send<void>(t, "setSyncMode:", std::atoi(rest));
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
                    if (!runCommand(start)) say("bad command: %s", start);
                    start = nl + 1;
                }
                have = static_cast<size_t>(buf + have - start);
                std::memmove(buf, start, have);
                if (have > sizeof buf - 2) have = 0;
            }
        }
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
    g_instanceVariable = reinterpret_cast<void *(*)(void *, const char *)>(GetProcAddress(objc, "class_getInstanceVariable"));
    g_ivarOffset = reinterpret_cast<ptrdiff_t (*)(void *)>(GetProcAddress(objc, "ivar_getOffset"));
    g_poolPush = reinterpret_cast<void *(*)()>(GetProcAddress(objc, "objc_autoreleasePoolPush"));
    g_poolPop = reinterpret_cast<void (*)(void *)>(GetProcAddress(objc, "objc_autoreleasePoolPop"));
    if (!g_objectGetClass || !g_instanceVariable) say("no way to read instance variables: no waveform from djay");
    say("autorelease pools: %s", g_poolPush && g_poolPop ? "yes" : "no");
    for (int tries = 0; tries < 120 && !findDecks(); ++tries) Sleep(1000);
    if (!g_turntable[0]) { say("no decks"); return 3; }
    EnumWindows(pick, 0);
    if (g_main) {
        g_oldProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_main, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(subclass)));
        say("main window %p subclassed", static_cast<void *>(g_main));
    }
    say("bridge ready; decks %p %p %p %p", g_turntable[0], g_turntable[1], g_turntable[2], g_turntable[3]);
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
