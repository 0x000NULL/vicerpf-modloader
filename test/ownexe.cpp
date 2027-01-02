// The title as the process's own executable, as larp-more-better 0.9.1 starts it: over 64 MB of image, CreateFileW from
// fakevodka.dll in its import table (a layer's own, which turns G:\ into the game folder), and the title's .pdb name.
// harness.exe --own starts it: own-exe-test.exe <vicerpf_mods.dll> [<title's .exe>, - or +] <t|w|e|l|2><path>...
// With + its import holds Windows' own CreateFileW and not the layer's, as in VODKA Continued's Native. With k it is
// kernel32.dll's, as Windows itself binds an .exe.
// It loads the loader, then opens each path and prints the first bytes, one line each: t through its own import, w straight
// through Windows' CreateFileW as the layer's DirectStorage does, e the same for writing too, l as w while the layer holds its lock,
// 2 through its import of CreateFile2, d straight through Windows' CreateFile2.
#include <windows.h>
#include <cstdio>
#include <cwchar>

static volatile char g_big[65 << 20];  // .bss: image size, not file size

extern "C" void* __imp_CreateFileW;

int wmain(int argc, wchar_t** argv) {
    g_big[0] = 1;
    DWORD old = 0;
    const bool plus = argc > 2 && wcscmp(argv[2], L"+") == 0, k32 = argc > 2 && wcscmp(argv[2], L"k") == 0;
    if ((plus || k32) && VirtualProtect(&__imp_CreateFileW, sizeof(void*), PAGE_READWRITE, &old))
        __imp_CreateFileW = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(k32 ? L"kernel32.dll" : L"kernelbase.dll"), "CreateFileW"));
    if (argc < 3 || !LoadLibraryW(argv[1])) { printf("the loader did not load (error %lu)\n", GetLastError()); return 1; }
    auto windows = reinterpret_cast<decltype(&CreateFileW)>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CreateFileW"));
    auto windows2 = reinterpret_cast<decltype(&CreateFile2)>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CreateFile2"));
    auto locked = reinterpret_cast<HANDLE(WINAPI*)(LPCWSTR)>(GetProcAddress(GetModuleHandleW(L"fakevodka.dll"), "lockedOpen"));
    for (int i = 3; i < argc; i++) {
        const wchar_t how = argv[i][0], *path = argv[i] + 1;
        const DWORD access = how == L'e' ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ;
        HANDLE h = how == L'l' ? locked(path)
                 : how == L'2' ? CreateFile2(path, access, FILE_SHARE_READ, OPEN_EXISTING, nullptr)
                 : how == L'd' ? windows2(path, access, FILE_SHARE_READ, OPEN_EXISTING, nullptr)
                 : how == L't' ? CreateFileW(path, access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)
                               : windows(path, access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        char text[16] = {};
        DWORD n = 0;
        if (h == INVALID_HANDLE_VALUE) strcpy_s(text, "NOT OPENED");
        else if (!ReadFile(h, text, 15, &n, nullptr)) strcpy_s(text, "NOT READ");
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        printf("%s\n", text);
    }
    return 0;
}
