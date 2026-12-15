// Exercises the bridge's pipes the way Wave will: reads state lines, sends commands, prints what changed.
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

static HANDLE g_state = INVALID_HANDLE_VALUE, g_cmd = INVALID_HANDLE_VALUE;
static std::string g_buf;

static std::string readLine() {
    for (;;) {
        size_t nl = g_buf.find('\n');
        if (nl != std::string::npos) { std::string l = g_buf.substr(0, nl); g_buf.erase(0, nl + 1); return l; }
        char tmp[8192];
        DWORD got = 0;
        if (!ReadFile(g_state, tmp, sizeof tmp, &got, nullptr) || !got) return "";
        g_buf.append(tmp, got);
    }
}

// a reader thread keeps the newest line, as Wave's own client will
static std::string g_latest;
static CRITICAL_SECTION g_lock;
static DWORD WINAPI reader(void *) {
    for (;;) {
        std::string l = readLine();
        if (l.empty()) return 0;
        if (l.find("\"analysis\"") != std::string::npos) { std::printf("ANALYSIS %s\n", l.c_str()); std::fflush(stdout); continue; }
        EnterCriticalSection(&g_lock);
        g_latest = l;
        LeaveCriticalSection(&g_lock);
    }
}
static std::string latest() {
    EnterCriticalSection(&g_lock);
    std::string l = g_latest;
    LeaveCriticalSection(&g_lock);
    return l;
}

// A deck with a song starts with its cues, an empty one with its number: both have "n":N, followed by "at" or "loaded".
static std::string deckOf(const std::string &line, int n) {
    const std::string number = "\"n\":" + std::to_string(n) + ",";
    size_t a = line.find(number + "\"at\":");
    if (a == std::string::npos) a = line.find(number + "\"loaded\":");
    if (a == std::string::npos) return "(no deck)";
    size_t b = line.find('}', a);
    return "{" + line.substr(a, b == std::string::npos ? std::string::npos : b - a + 1);
}

static void send(const char *text) {
    std::string t = std::string(text) + "\n";
    DWORD w = 0;
    WriteFile(g_cmd, t.data(), static_cast<DWORD>(t.size()), &w, nullptr);
    std::printf("> %s\n", text);
    std::fflush(stdout);
}

static void show(const char *label, int deck) {
    Sleep(900);
    std::string line = latest();
    std::string d = deckOf(line, deck);
    // trim the long path/name tail for a compact line
    std::printf("%-22s %s\n", label, d.c_str());
    std::fflush(stdout);
}

int main(int argc, char **argv) {
    const char *track = argc > 1 ? argv[1] : "C:\\djw\\track128.wav";
    for (int i = 0; i < 40 && g_state == INVALID_HANDLE_VALUE; ++i) {
        g_state = CreateFileA("\\\\.\\pipe\\djay_wave_state", GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (g_state == INVALID_HANDLE_VALUE) Sleep(500);
    }
    for (int i = 0; i < 40 && g_cmd == INVALID_HANDLE_VALUE; ++i) {
        g_cmd = CreateFileA("\\\\.\\pipe\\djay_wave_cmd", GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (g_cmd == INVALID_HANDLE_VALUE) Sleep(500);
    }
    std::printf("pipes: state %p cmd %p (error %lu)\n", g_state, g_cmd, GetLastError());
    if (g_state == INVALID_HANDLE_VALUE || g_cmd == INVALID_HANDLE_VALUE) return 1;
    InitializeCriticalSection(&g_lock);
    CreateThread(nullptr, 0, reader, nullptr, 0, nullptr);
    Sleep(500);
    show("initial deck 2", 2);
    show("initial deck 3", 3);
    send("pause 2"); show("paused", 2);
    send("play 2"); show("playing", 2);
    send("seek 2 30"); show("seek 30", 2);
    send("sync 2 1"); show("sync on", 2);
    send("sync 2 0"); show("sync off", 2);
    send("loop 2 40 42"); Sleep(300); send("seek 2 39.5");
    for (int i = 0; i < 4; ++i) show("loop 40-42", 2);
    send("loopoff 2"); show("loop off", 2);
    // the player settings, as on a CDJ: each one set, then read back from djay
    send("set 2 quantize 1"); show("quantize on", 2);
    send("set 2 qbeats 0.5"); show("quantize 1/2", 2);
    send("set 2 quantize 0"); show("quantize off", 2);
    send("set 2 keylock 1"); show("keylock on", 2);
    send("set 2 keylock 0"); show("keylock off", 2);
    send("set 2 slip 1"); show("slip on", 2);
    send("set 2 slip 0"); show("slip off", 2);
    send("set 2 jump 8"); show("jump 8", 2);
    send("set 2 jump 1"); show("jump 1", 2);
    send("set 2 vinyl 0"); show("vinyl off", 2);
    send("set 2 vinyl 1"); show("vinyl on", 2);
    send("set 2 range 0.16"); show("range 16%", 2);
    send("set 2 range 0.08"); show("range 8%", 2);
    char cmd[600];
    std::snprintf(cmd, sizeof cmd, "load 3 %s", track);
    send(cmd); Sleep(4000); show("after load deck 3", 3);
    send("play 3"); show("deck 3 playing", 3);
    send("play 4"); show("deck 4 (empty)", 4);
    Sleep(30000);   // analyses arrive as djay finishes them
    return 0;
}
