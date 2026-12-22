// A stand-in for VODKA's file functions, which the title imports in place of Windows' own: every G:\ path is turned into
// one below the game folder (HARNESS_VODKA_GAME), so a file kept on a real drive G: can't be found through them.
#include <windows.h>
#include <cwctype>
#include <string>

using CreateW = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);

static std::wstring belowGame(LPCWSTR path) {
    std::wstring p = path ? path : L"";
    if (p.size() >= 3 && towupper(p[0]) == L'G' && p[1] == L':' && p[2] == L'\\') {
        wchar_t game[MAX_PATH] = {};
        GetEnvironmentVariableW(L"HARNESS_VODKA_GAME", game, MAX_PATH);
        p = std::wstring(game) + p.substr(2);
    }
    return p;
}

static FARPROC real(const char* name) { return GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), name); }

extern "C" HANDLE WINAPI fakeCreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl) {
    static const auto create = reinterpret_cast<CreateW>(real("CreateFileW"));
    return create(belowGame(path).c_str(), access, share, sa, disp, flags, tmpl);
}

extern "C" DWORD WINAPI fakeAttributesW(LPCWSTR path) {
    static const auto attributes = reinterpret_cast<DWORD(WINAPI*)(LPCWSTR)>(real("GetFileAttributesW"));
    return attributes(belowGame(path).c_str());
}

extern "C" BOOL WINAPI fakeAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID info) {
    static const auto attributes = reinterpret_cast<BOOL(WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID)>(real("GetFileAttributesExW"));
    return attributes(belowGame(path).c_str(), level, info);
}
