// Loads a DLL into a running process (LoadLibraryW on a thread of its own), and reports what might stop it: whether the
// process is an AppContainer and whether it only accepts Microsoft-signed code.
#include <windows.h>

#include <cstdio>
#include <string>

int wmain(int argc, wchar_t **argv) {
    if (argc < 3) { std::fprintf(stderr, "inject <pid> <dll>\n"); return 2; }
    const DWORD pid = DWORD(_wtoi(argv[1]));
    const std::wstring dll = argv[2];
    HANDLE p = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!p) { std::printf("OpenProcess failed %lu\n", GetLastError()); return 1; }
    PROCESS_MITIGATION_BINARY_SIGNATURE_POLICY sig{};
    if (GetProcessMitigationPolicy(p, ProcessSignaturePolicy, &sig, sizeof sig))
        std::printf("signature policy: MicrosoftSignedOnly=%u StoreSignedOnly=%u MitigationOptIn=%u\n", sig.MicrosoftSignedOnly,
                    sig.StoreSignedOnly, sig.MitigationOptIn);
    PROCESS_MITIGATION_DYNAMIC_CODE_POLICY dyn{};
    if (GetProcessMitigationPolicy(p, ProcessDynamicCodePolicy, &dyn, sizeof dyn)) std::printf("dynamic code: ProhibitDynamicCode=%u\n", dyn.ProhibitDynamicCode);
    HANDLE token = nullptr;
    if (OpenProcessToken(p, TOKEN_QUERY, &token)) {
        DWORD container = 0, len = 0;
        GetTokenInformation(token, TokenIsAppContainer, &container, sizeof container, &len);
        std::printf("AppContainer=%lu\n", container);
        CloseHandle(token);
    }
    const SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(p, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote || !WriteProcessMemory(p, remote, dll.c_str(), bytes, nullptr)) { std::printf("write failed %lu\n", GetLastError()); return 1; }
    auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    HANDLE t = CreateRemoteThread(p, nullptr, 0, load, remote, 0, nullptr);
    if (!t) { std::printf("CreateRemoteThread failed %lu\n", GetLastError()); return 1; }
    WaitForSingleObject(t, 15000);
    DWORD code = 0;
    GetExitCodeThread(t, &code);
    std::printf("LoadLibraryW returned %08lx (0 = not loaded)\n", code);
    CloseHandle(t);
    CloseHandle(p);
    return code ? 0 : 1;
}
