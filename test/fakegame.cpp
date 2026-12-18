// A stand-in for the title image: named victory-image-test.dll, over 64 MB of image (a large zeroed
// array), CreateFileW in its import table, and an entry point the loader calls after imports are bound.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>

static volatile char g_big[65 << 20];  // .bss: image size, not file size

extern "C" __declspec(dllexport) HANDLE openIt(const wchar_t* path) {
    g_big[0] = 1;
    return CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
}

// The game's archive signature switch (mov al,[rdx+8]; test al,1; sete dl; jmp), in executable memory,
// for the loader to find and patch; sigSwitch() reports whether it was patched.
#ifdef _MSC_VER
#pragma section(".text$vrpf", read, execute)
extern "C" __declspec(allocate(".text$vrpf")) const unsigned char g_sig[] = {0x8A, 0x42, 0x08, 0xA8, 0x01, 0x0F, 0x94, 0xC2, 0xE9, 0, 0, 0, 0};
#else
extern "C" __attribute__((section(".text"), used)) const unsigned char g_sig[] = {0x8A, 0x42, 0x08, 0xA8, 0x01, 0x0F, 0x94, 0xC2, 0xE9, 0, 0, 0, 0};
#endif

extern "C" __declspec(dllexport) const unsigned char* sigSwitch() { return g_sig; }

// The game's file devices, as much of them as the loader looks for, in one block of executable memory:
// - GetDevice's body (its first 35 bytes, then lea rax,[local device]; test rcx,rcx; jnz), runnable: it ends in a
//   jump to getDeviceImpl, so the loader's hook can call it for paths that are not loose
// - a constructor that stores fiDeviceRelative's vtable, and the vtable (filled by DllMain)
// - GetDebugName (lea rax,[rcx+0x10]; ret) for slot 62, FixName's first bytes, and a slot 45 that calls FixName
namespace code {
constexpr int GD = 0, STUB = 80, LOCAL = 88, CTOR = 112, NAME62 = 160, FIX = 168, ATTR45 = 216, VT = 232, SIZE = VT + 81 * 8;
struct Block { unsigned char b[SIZE]; };
constexpr void put(Block& c, int at, std::initializer_list<int> bytes) {
    for (int v : bytes) c.b[at++] = static_cast<unsigned char>(v);
}
constexpr void rel(Block& c, int at, int target) {  // a rel32 at `at`, the next instruction at at + 4
    int r = target - (at + 4);
    for (int i = 0; i < 4; i++) c.b[at + i] = static_cast<unsigned char>(static_cast<unsigned>(r) >> (8 * i));
}
constexpr Block build() {
    Block c{};
    for (auto& v : c.b) v = 0xCC;
    for (int i = VT; i < SIZE; i++) c.b[i] = 0;  // the vtable is empty until DllMain fills it
    put(c, GD, {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x89, 0xD3, 0x48, 0x89, 0xCE, 0xE8, 0, 0, 0, 0, 0x8A, 0x0E, 0x48, 0x83,
                0xF8, 0x0F, 0xBA, 0x0F, 0x00, 0x00, 0x00, 0x48, 0x0F, 0x42, 0xD0, 0x80, 0xF9, 0x3A,
                0x48, 0x8D, 0x05, 0, 0, 0, 0, 0x48, 0x85, 0xC9, 0x0F, 0x85, 0, 0, 0, 0,
                0x48, 0x89, 0xF1, 0x89, 0xDA, 0x48, 0x83, 0xC4, 0x30, 0x5B, 0x5F, 0x5E,  // rcx, edx back; stack back
                0xFF, 0x25, 0, 0, 0, 0});                                             // jmp [rip]: getDeviceImpl, at GD + 69
    rel(c, GD + 13, STUB);
    rel(c, GD + 38, LOCAL);
    put(c, STUB, {0x31, 0xC0, 0xC3});  // xor eax,eax; ret
    put(c, CTOR, {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0xE8, 0, 0, 0, 0, 0x48, 0x8D, 0x05, 0, 0, 0, 0, 0x48, 0x89, 0x06,
                  0x48, 0xC7, 0x46, 0x08, 0x00, 0x00, 0x00, 0x00, 0x48, 0x89, 0xF0, 0x48, 0x83, 0xC4, 0x20, 0x5E, 0xC3});
    rel(c, CTOR + 9, STUB);
    rel(c, CTOR + 16, VT);
    put(c, NAME62, {0x48, 0x8D, 0x41, 0x10, 0xC3});
    put(c, FIX, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xCB, 0x4C, 0x89, 0xC1, 0x4C, 0x89, 0xC7, 0x48, 0x89,
                 0xD6, 0xE8, 0, 0, 0, 0, 0x4C, 0x8D, 0x35, 0, 0, 0, 0, 0x84, 0xC0, 0x74, 0x00, 0x48, 0x85, 0xFF, 0xC3});
    put(c, ATTR45, {0xEB, 0x05, 0xE8, 0, 0, 0, 0, 0xC3});  // jmp over a call to FixName; ret
    rel(c, ATTR45 + 3, FIX);
    return c;
}
constexpr Block kBlock = build();
}  // namespace code

#ifdef _MSC_VER
#pragma section(".text$vrpf", read, execute)
__declspec(allocate(".text$vrpf")) const code::Block g_code = code::kBlock;
#else
__attribute__((section(".text"), used)) const code::Block g_code = code::kBlock;
#endif

static char g_archiveDevice[16];  // what GetDevice gives for a path no loose file has: the game's own archive

extern "C" void* getDeviceImpl(const char*, bool) { return g_archiveDevice; }

// Reads up to 15 bytes of `path` the way the game would: GetDevice, then, for a fiDeviceRelative, its FixName
// (name + (path + nameOffset), slashes made backslashes by the local device) opened on the local disk. "ARCHIVE"
// for the game's own device; BADVTABLE or BADLOCAL when the loader's device does not have the game's fields.
extern "C" __declspec(dllexport) void readVirtual(const char* path, bool readOnly, char* out) {
    auto getDevice = reinterpret_cast<void* (*)(const char*, bool)>(const_cast<unsigned char*>(g_code.b + code::GD));
    auto dev = static_cast<unsigned char*>(getDevice(path, readOnly));
    if (dev == reinterpret_cast<unsigned char*>(g_archiveDevice)) { strcpy_s(out, 16, "ARCHIVE"); return; }
    if (*reinterpret_cast<const void**>(dev) != g_code.b + code::VT) { strcpy_s(out, 16, "BADVTABLE"); return; }
    if (*reinterpret_cast<const void**>(dev + 8) != g_code.b + code::LOCAL) { strcpy_s(out, 16, "BADLOCAL"); return; }
    char full[256];
    snprintf(full, sizeof full, "%s%s", reinterpret_cast<const char*>(dev + 0x10), path + *reinterpret_cast<const int*>(dev + 0x110));
    for (char* p = full; *p; p++) if (*p == '/') *p = '\\';
    wchar_t wide[256];
    MultiByteToWideChar(CP_UTF8, 0, full, -1, wide, 256);
    HANDLE h = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD n = 0;
    if (h == INVALID_HANDLE_VALUE || !ReadFile(h, out, 15, &n, nullptr)) n = 0;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    out[n] = 0;
}

// The jump to getDeviceImpl and the vtable hold addresses, so they are written here, after the loader looked.
static void fill() {
    auto b = const_cast<unsigned char*>(g_code.b);
    DWORD old = 0;
    VirtualProtect(b, sizeof g_code, PAGE_EXECUTE_READWRITE, &old);
    void* impl = reinterpret_cast<void*>(&getDeviceImpl);
    memcpy(b + code::GD + 69, &impl, 8);
    auto vt = reinterpret_cast<void**>(b + code::VT);
    for (int i = 0; i < 81; i++) vt[i] = b + code::STUB;
    vt[45] = b + code::ATTR45;
    vt[62] = b + code::NAME62;
    VirtualProtect(b, sizeof g_code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), b, sizeof g_code);
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) fill();
    return TRUE;
}
