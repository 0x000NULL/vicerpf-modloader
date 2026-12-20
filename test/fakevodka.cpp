// A stand-in for VODKA's CreateFileW, which the title imports in place of Windows' own: every G:\ path is turned into
// one below the game folder (HARNESS_VODKA_GAME), so a file kept on a real drive G: can't be opened through it.
#include <windows.h>
#include <cwctype>
#include <string>

using CreateW = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);

extern "C" HANDLE WINAPI fakeCreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl) {
    static const auto real = reinterpret_cast<CreateW>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CreateFileW"));
    std::wstring p = path ? path : L"";
    if (p.size() >= 3 && towupper(p[0]) == L'G' && p[1] == L':' && p[2] == L'\\') {
        wchar_t game[MAX_PATH] = {};
        GetEnvironmentVariableW(L"HARNESS_VODKA_GAME", game, MAX_PATH);
        p = std::wstring(game) + p.substr(2);
    }
    return real(p.c_str(), access, share, sa, disp, flags, tmpl);
}
