// djay Wave bridge: a small DLL Wave loads into djay Pro (Windows). It talks to djay's own Objective-C objects (djay on
// Windows runs on libobjc2) and offers Wave two named pipes: state out (one JSON line ~33 times a second) and commands
// in (one text line each). Every call into djay is guarded; a failure is logged, never fatal to djay.
//   \\.\pipe\djay_wave_state   -> {"v":1,"decks":[{"n":1,"loaded":true,"playing":true,"time":12.3,...}, ...]}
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
        std::snprintf(out, size,
                      "{\"n\":%d,\"loaded\":%s,\"loading\":%s,\"playing\":%s,\"time\":%.4f,\"dur\":%.3f,\"bpm\":%.3f,\"rate\":%.5f,\"sync\":%d,\"master\":%s,"
                      "\"loop\":%s,\"loopA\":%.4f,\"loopB\":%.4f,\"name\":\"%s\",\"artist\":\"%s\",\"path\":\"%s\"}",
                      i + 1, track ? "true" : "false", send<int>(t, "loading") ? "true" : "false", send<int>(t, "isPlaying") ? "true" : "false",
                      double(send<float>(t, "currentAudioTime")), double(send<float>(t, "songDuration")), double(send<float>(t, "displayBPM")),
                      double(send<float>(t, "currentAudioRate")), send<int>(t, "syncMode"), send<int>(t, "isSyncMaster") ? "true" : "false",
                      g_loop[i].active ? "true" : "false", double(g_loop[i].a), double(g_loop[i].b), name, artist, path);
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
        if (!hasSeg && tries < 25) return false;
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

HANDLE g_statePipe = INVALID_HANDLE_VALUE;
bool g_connected = false;
bool writeLine(const char *line, size_t n) {
    DWORD written = 0;
    OVERLAPPED wov{};
    wov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    BOOL ok = WriteFile(g_statePipe, line, static_cast<DWORD>(n), &written, &wov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) ok = GetOverlappedResultEx(g_statePipe, &wov, &written, 1000, FALSE);
    CloseHandle(wov.hEvent);
    return ok != 0;
}
Id g_seenTrack[4] = {};
int g_anaTries[4] = {};
bool g_anaDone[4] = {};

DWORD WINAPI stateThread(void *) {
    int tick = 0;
    for (;;) {
        Sleep(10);
        checkLoops();
        if (++tick % 3) continue;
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
        char line[16384];
        size_t n = static_cast<size_t>(std::snprintf(line, sizeof line, "{\"v\":1,\"decks\":["));
        for (int i = 0; i < 4; ++i) {
            char d[3000];
            deckJson(i, d, sizeof d);
            n += static_cast<size_t>(std::snprintf(line + n, sizeof line - n, "%s%s", i ? "," : "", d));
        }
        n += static_cast<size_t>(std::snprintf(line + n, sizeof line - n, "]}\n"));
        BOOL ok = writeLine(line, n);
        // each deck's song analysis, once its structure is in (a new song starts it over)
        for (int i = 0; ok && i < 4; ++i) {
            Id track = nullptr;
            __try { track = send<Id>(g_turntable[i], "songTrack"); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            if (track != g_seenTrack[i]) { g_seenTrack[i] = track; g_anaTries[i] = 0; g_anaDone[i] = !track; }
            if (g_anaDone[i] || tick % 90) continue;   // about once a second
            char ana[24000];
            if (analysisJson(i, ++g_anaTries[i], ana, sizeof ana)) {
                g_anaDone[i] = true;
                ok = writeLine(ana, std::strlen(ana));
                say("analysis sent for deck %d (%zu bytes, after %d tries)", i + 1, std::strlen(ana), g_anaTries[i]);
            }
        }
        if (!ok) {
            say("state pipe closed");
            DisconnectNamedPipe(g_statePipe);
            connected = false;
            for (int i = 0; i < 4; ++i) { g_seenTrack[i] = nullptr; g_anaDone[i] = false; }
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
        if (!std::strcmp(verb, "play")) send<void>(t, "setIsPlaying:", 1);
        else if (!std::strcmp(verb, "pause")) send<void>(t, "setIsPlaying:", 0);
        else if (!std::strcmp(verb, "seek")) send<void>(t, "setStartPosition:tripsMuteUntilCue:", static_cast<float>(std::atof(rest)), 0);
        else if (!std::strcmp(verb, "sync")) send<void>(t, "setSyncMode:", std::atoi(rest));
        else if (!std::strcmp(verb, "loop")) {
            float a = 0, b = 0;
            if (std::sscanf(rest, "%f %f", &a, &b) == 2 && b > a) { g_loop[i].a = a; g_loop[i].b = b; g_loop[i].active = 1; }
        } else if (!std::strcmp(verb, "loopoff")) g_loop[i].active = 0;
        else if (!std::strcmp(verb, "load") && g_main) {
            Job *job = static_cast<Job *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Job)));
            job->deck = i;
            std::strncpy(job->text, rest, sizeof job->text - 1);
            g_loop[i].active = 0;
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
            g_log = _wfsopen(path, L"w", _SH_DENYNO);
        }
    }
    HMODULE objc = GetModuleHandleW(L"objc.dll");
    if (!objc) { say("no objc.dll"); return 1; }
    g_msgSend = reinterpret_cast<void *>(GetProcAddress(objc, "objc_msgSend"));
    g_getClass = reinterpret_cast<Id (*)(const char *)>(GetProcAddress(objc, "objc_getClass"));
    g_selRegister = reinterpret_cast<Sel (*)(const char *)>(GetProcAddress(objc, "sel_registerName"));
    if (!g_msgSend || !g_getClass || !g_selRegister) { say("objc entry points missing"); return 2; }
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
