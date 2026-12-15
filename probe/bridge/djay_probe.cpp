// A test bridge, loaded inside djayApp.exe: what djay's Objective-C runtime (GNUstep's objc.dll) knows. Writes, to the
// folder named in DJW_OUT (or C:\djw\out): every module, every class (with its superclass), and for classes whose names
// sound like decks, players, tracks, the library or loading, their methods, ivars and properties.
#include <windows.h>
#include <psapi.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Class = void *;
using Method = void *;
using SEL = void *;
using Ivar = void *;
using Property = void *;

struct Objc {
    int (*getClassList)(Class *, int) = nullptr;
    const char *(*className)(Class) = nullptr;
    Class (*superclass)(Class) = nullptr;
    Class (*objectGetClass)(void *) = nullptr;
    Method *(*copyMethods)(Class, unsigned *) = nullptr;
    SEL (*methodName)(Method) = nullptr;
    const char *(*methodTypes)(Method) = nullptr;
    const char *(*selName)(SEL) = nullptr;
    Ivar *(*copyIvars)(Class, unsigned *) = nullptr;
    const char *(*ivarName)(Ivar) = nullptr;
    const char *(*ivarType)(Ivar) = nullptr;
    Property *(*copyProperties)(Class, unsigned *) = nullptr;
    const char *(*propertyName)(Property) = nullptr;
    const char *(*propertyAttributes)(Property) = nullptr;
};

std::wstring outFolder() {
    wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"DJW_OUT", buf, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(buf) : std::wstring(L"C:\\djw\\out");
}

FILE *open(const wchar_t *name) {
    const std::wstring path = outFolder() + L"\\" + name;
    FILE *f = nullptr;
    _wfopen_s(&f, path.c_str(), L"w");
    return f;
}

bool interesting(const char *name) {
    static const char *words[] = {"Deck", "Turntable", "Player", "Playback", "Track", "Song", "Library", "Load", "MediaItem",
                                  "Mixer", "Wave", "Cue", "Loop", "Sync", "Tempo", "Beat", "Engine", "Audio", "OSC", "Midi",
                                  "MIDI", "Browser", "Queue", "Automix", "Analy", "Grid", "Session", "Controller", "Command", "Action",
                                  "Quantiz", "Setting", "Pref", "Slip", "Master", "Jog", "Scratch", "Pitch", "Key", "Time", "Mode", "Option"};
    for (const char *w : words)
        if (std::strstr(name, w)) return true;
    return false;
}

void dumpMethods(FILE *f, const Objc &o, Class cls, const char *prefix) {
    unsigned count = 0;
    Method *list = o.copyMethods(cls, &count);
    for (unsigned i = 0; list && i < count; ++i) {
        const char *sel = o.selName(o.methodName(list[i]));
        const char *types = o.methodTypes ? o.methodTypes(list[i]) : "";
        std::fprintf(f, "  %s%s  %s\n", prefix, sel ? sel : "?", types ? types : "");
    }
}

DWORD WINAPI run(void *) {
    FILE *log = open(L"bridge-log.txt");
    if (!log) return 1;
    std::fprintf(log, "pid %lu\n", GetCurrentProcessId());
    // Modules
    HMODULE mods[1024];
    DWORD needed = 0;
    if (FILE *m = open(L"modules.txt")) {
        if (EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed))
            for (DWORD i = 0; i < needed / sizeof(HMODULE); ++i) {
                wchar_t name[MAX_PATH];
                MODULEINFO info{};
                GetModuleFileNameW(mods[i], name, MAX_PATH);
                GetModuleInformation(GetCurrentProcess(), mods[i], &info, sizeof info);
                std::fprintf(m, "%p %10lu %ls\n", info.lpBaseOfDll, info.SizeOfImage, name);
            }
        std::fclose(m);
    }
    HMODULE objc = GetModuleHandleW(L"objc.dll");
    std::fprintf(log, "objc.dll %p\n", static_cast<void *>(objc));
    if (!objc) { std::fclose(log); return 2; }
    Objc o;
    auto get = [&](auto &fn, const char *name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(objc, name));
        std::fprintf(log, "%-28s %p\n", name, reinterpret_cast<void *>(fn));
    };
    get(o.getClassList, "objc_getClassList");
    get(o.className, "class_getName");
    get(o.superclass, "class_getSuperclass");
    get(o.objectGetClass, "object_getClass");
    get(o.copyMethods, "class_copyMethodList");
    get(o.methodName, "method_getName");
    get(o.methodTypes, "method_getTypeEncoding");
    get(o.selName, "sel_getName");
    get(o.copyIvars, "class_copyIvarList");
    get(o.ivarName, "ivar_getName");
    get(o.ivarType, "ivar_getTypeEncoding");
    get(o.copyProperties, "class_copyPropertyList");
    get(o.propertyName, "property_getName");
    get(o.propertyAttributes, "property_getAttributes");
    void *msgSend = reinterpret_cast<void *>(GetProcAddress(objc, "objc_msgSend"));
    void *lookup = reinterpret_cast<void *>(GetProcAddress(objc, "objc_msg_lookup"));
    std::fprintf(log, "objc_msgSend %p objc_msg_lookup %p\n", msgSend, lookup);
    std::fflush(log);
    if (!o.getClassList || !o.className || !o.copyMethods || !o.methodName || !o.selName) { std::fclose(log); return 3; }
    const int total = o.getClassList(nullptr, 0);
    std::vector<Class> classes(size_t(total > 0 ? total : 0) + 16);
    const int got = o.getClassList(classes.data(), int(classes.size()));
    std::fprintf(log, "classes %d (%d)\n", total, got);
    FILE *all = open(L"classes.txt");
    FILE *detail = open(L"methods.txt");
    int shown = 0;
    for (int i = 0; i < got && i < int(classes.size()); ++i) {
        Class cls = classes[size_t(i)];
        const char *name = o.className(cls);
        if (!name) continue;
        const char *super = o.superclass && o.superclass(cls) ? o.className(o.superclass(cls)) : "";
        if (all) std::fprintf(all, "%s : %s\n", name, super ? super : "");
        if (!detail || !interesting(name)) continue;
        ++shown;
        std::fprintf(detail, "@interface %s : %s\n", name, super ? super : "");
        if (o.copyIvars && o.ivarName) {
            unsigned n = 0;
            Ivar *ivars = o.copyIvars(cls, &n);
            for (unsigned k = 0; ivars && k < n; ++k)
                std::fprintf(detail, "  ivar %s %s\n", o.ivarName(ivars[k]), o.ivarType ? o.ivarType(ivars[k]) : "");
        }
        if (o.copyProperties && o.propertyName) {
            unsigned n = 0;
            Property *props = o.copyProperties(cls, &n);
            for (unsigned k = 0; props && k < n; ++k)
                std::fprintf(detail, "  @property %s %s\n", o.propertyName(props[k]), o.propertyAttributes ? o.propertyAttributes(props[k]) : "");
        }
        dumpMethods(detail, o, cls, "- ");
        if (o.objectGetClass) dumpMethods(detail, o, o.objectGetClass(cls), "+ ");
        std::fprintf(detail, "@end\n\n");
    }
    std::fprintf(log, "detailed %d classes\ndone\n", shown);
    if (all) std::fclose(all);
    if (detail) std::fclose(detail);
    std::fclose(log);
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (HANDLE t = CreateThread(nullptr, 0, run, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
