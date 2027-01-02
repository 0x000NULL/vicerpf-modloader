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
        // HARNESS_VODKA_SPLIT: a layer that has appdata0.rpf in another folder than the rest
        if (_wcsicmp(p.c_str() + 2, L"\\appdata0.rpf") != 0 || !GetEnvironmentVariableW(L"HARNESS_VODKA_SPLIT", game, MAX_PATH))
            GetEnvironmentVariableW(L"HARNESS_VODKA_GAME", game, MAX_PATH);
        p = std::wstring(game) + p.substr(2);
    }
    return p;
}

// HARNESS_VODKA_ONLY_G: a layer that takes the game's own paths (G:\...) and no other, and looks whether the file is in the
// game folder before it opens it. Error 3 for the rest, a file in the mods folder among them.
static bool refused(LPCWSTR path) {
    const DWORD before = GetLastError();
    const bool on = GetEnvironmentVariableW(L"HARNESS_VODKA_ONLY_G", nullptr, 0) != 0;
    SetLastError(before);
    if (!on) return false;
    static const auto attributes = reinterpret_cast<DWORD(WINAPI*)(LPCWSTR)>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetFileAttributesW"));
    const bool game = path && towupper(path[0]) == L'G' && path[1] == L':';
    if (game && attributes(belowGame(path).c_str()) != INVALID_FILE_ATTRIBUTES) { SetLastError(before); return false; }
    SetLastError(ERROR_PATH_NOT_FOUND);
    return true;
}

// HARNESS_VODKA_BY_NAME: a layer with a drive of its own, which turns any path into one in the game folder: what it opens for
// <mods>\rpf\common.rpf is the game's common.rpf. A file the game folder doesn't have isn't found.
static std::wstring mapped(LPCWSTR path) {
    const DWORD before = GetLastError();
    std::wstring p = belowGame(path);
    if (GetEnvironmentVariableW(L"HARNESS_VODKA_BY_NAME", nullptr, 0)) {
        const size_t at = p.find(L"\\rpf\\");
        if (at != std::wstring::npos) p = belowGame((L"G:" + p.substr(at + 4)).c_str());
    }
    SetLastError(before);
    return p;
}

static SRWLOCK g_lock = SRWLOCK_INIT;

static FARPROC real(const char* name) { return GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), name); }

extern "C" HANDLE WINAPI fakeCreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl) {
    if (refused(path)) return INVALID_HANDLE_VALUE;
    static const auto create = reinterpret_cast<CreateW>(real("CreateFileW"));
    AcquireSRWLockExclusive(&g_lock);
    HANDLE h = create(mapped(path).c_str(), access, share, sa, disp, flags, tmpl);
    // HARNESS_VODKA_LOOKS: a layer that looks at the file first and then opens it another way, here for writing too, which
    // the loader leaves alone: the handle it gives is the game's own file
    if (h != INVALID_HANDLE_VALUE && GetEnvironmentVariableW(L"HARNESS_VODKA_LOOKS", nullptr, 0)) {
        CloseHandle(h);
        h = create(belowGame(path).c_str(), access | GENERIC_WRITE, share | FILE_SHARE_WRITE, sa, disp, flags, tmpl);
    }
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_lock);
    SetLastError(error);
    return h;
}

extern "C" HANDLE WINAPI fakeCreateFile2(LPCWSTR path, DWORD access, DWORD share, DWORD disp, LPCREATEFILE2_EXTENDED_PARAMETERS params) {
    if (refused(path)) return INVALID_HANDLE_VALUE;
    return reinterpret_cast<decltype(&CreateFile2)>(real("CreateFile2"))(mapped(path).c_str(), access, share, disp, params);
}

// A read of the layer's own, straight through Windows' CreateFileW while it holds the lock its CreateFileW takes too.
extern "C" HANDLE WINAPI lockedOpen(LPCWSTR path) {
    AcquireSRWLockExclusive(&g_lock);
    HANDLE h = reinterpret_cast<CreateW>(real("CreateFileW"))(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    ReleaseSRWLockExclusive(&g_lock);
    return h;
}

extern "C" DWORD WINAPI fakeAttributesW(LPCWSTR path) {
    static const auto attributes = reinterpret_cast<DWORD(WINAPI*)(LPCWSTR)>(real("GetFileAttributesW"));
    if (refused(path)) return INVALID_FILE_ATTRIBUTES;
    return attributes(belowGame(path).c_str());
}

extern "C" BOOL WINAPI fakeAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID info) {
    static const auto attributes = reinterpret_cast<BOOL(WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID)>(real("GetFileAttributesExW"));
    if (refused(path)) return FALSE;
    return attributes(belowGame(path).c_str(), level, info);
}
