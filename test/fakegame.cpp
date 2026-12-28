// A stand-in for the title image: named victory-image-test.dll, over 64 MB of image (a large zeroed
// array), CreateFileW and the attribute functions in its import table, and an entry point the loader calls after imports are bound.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

static volatile char g_big[65 << 20];  // .bss: image size, not file size

extern "C" __declspec(dllexport) HANDLE openIt(const wchar_t* path) {
    g_big[0] = 1;
    return CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
}

// What GetFileAttributesW and GetFileAttributesExW say about `path`, asked as the game does, and the last error right
// after each: 1234 before it, so an untouched one shows.
struct Attributes {
    DWORD w, wError;
    BOOL ex;
    DWORD exError;
    WIN32_FILE_ATTRIBUTE_DATA info;
};
extern "C" __declspec(dllexport) void attributesOf(const wchar_t* path, Attributes* out) {
    memset(out, 0xAB, sizeof *out);
    SetLastError(1234);
    out->w = GetFileAttributesW(path);
    out->wError = GetLastError();
    SetLastError(1234);
    out->ex = GetFileAttributesExW(path, GetFileExInfoStandard, &out->info);
    out->exError = GetLastError();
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
// - RegisterStreamingFile's first 79 bytes, runnable (they ask GETCOLL for the file's collection, the collection for its
//   type, GETSTORE for the type's store and the collection whether the file is a resource, as the game's do), then a jump
//   to registerImpl; its calls of the store's functions, where the game has them, never run; its registry; the one-file
//   registration's first bytes, with the raw streamer's global (RAWPTR, filled by DllMain), never run
// - session_startup_change_sets' first 27 bytes, runnable, then a jump to startupImpl
// - the step for permanent type files (its first 63 bytes, then a jump to permanentImpl), a function that differs from it in
//   the data file type alone, as the game has one, and the type file request (48 bytes, then a jump to typeTagImpl), runnable
namespace code {
constexpr int GD = 0, STUB = 80, LOCAL = 88, CTOR = 112, NAME62 = 160, FIX = 168, ATTR45 = 216, VT = 232, REG = VT + 81 * 8,
              GETCOLL = REG + 256, REGISTRY = GETCOLL + 16, ONE = REGISTRY + 8, RAWPTR = ONE + 56, START = RAWPTR + 8, GETSTORE = START + 56, PERM = GETSTORE + 16,
              PERM2 = PERM + 104, TAG = PERM2 + 104, TYPES = TAG + 80, SIZE = TYPES + 8;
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
    for (int i = VT; i < REG; i++) c.b[i] = 0;  // the vtable is empty until DllMain fills it
    for (int i = REGISTRY; i < REGISTRY + 8; i++) c.b[i] = 0;
    for (int i = RAWPTR; i < START; i++) c.b[i] = 0;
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
    put(c, REG, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48, 0x49, 0x89, 0xCE,
                 0x48, 0x8B, 0x0D, 0, 0, 0, 0, 0x89, 0xD6, 0xE8, 0, 0, 0, 0,
                 0x48, 0x89, 0xC7, 0x48, 0x8B, 0x00, 0x89, 0xF2, 0x48, 0x89, 0xF9, 0xFF, 0x90, 0xC0, 0x02, 0x00, 0x00,
                 0x89, 0xC1, 0xE8, 0, 0, 0, 0, 0x48, 0x85, 0xC0, 0x74, 0x00,                    // the type's store
                 0x48, 0x89, 0xC3, 0x48, 0x8B, 0x07, 0x48, 0x89, 0xF9, 0x89, 0xF2, 0xFF, 0x90, 0x08, 0x03, 0x00, 0x00,  // a resource?
                 0x4C, 0x89, 0xF1, 0x89, 0xF2, 0x48, 0x83, 0xC4, 0x48, 0x5B, 0x5D, 0x5F, 0x5E,  // out, handle back; stack back
                 0x41, 0x5C, 0x41, 0x5D, 0x41, 0x5E, 0x41, 0x5F, 0xFF, 0x25, 0, 0, 0, 0});  // jmp [rip]: registerImpl, at REG + 106
    put(c, REG + 0xBE, {0xFF, 0x90, 0xC8, 0x00, 0x00, 0x00});  // whether the store's keys have 64 bits
    put(c, REG + 0xED, {0xFF, 0x50, 0x10});                    // the store's place for a key
    rel(c, REG + 22, REGISTRY);
    rel(c, REG + 29, GETCOLL);
    rel(c, REG + 53, GETSTORE);
    put(c, GETSTORE, {0xFF, 0x25, 0, 0, 0, 0});  // jmp [rip]: getStoreImpl, at GETSTORE + 6
    put(c, GETCOLL, {0xFF, 0x25, 0, 0, 0, 0});  // jmp [rip]: getCollectionImpl, at GETCOLL + 6
    put(c, ONE, {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x48, 0x89, 0xD7, 0x48, 0x89, 0xD1, 0xB2, 0x01, 0xE8, 0, 0, 0,
                 0, 0x48, 0x85, 0xC0, 0x74, 0x64, 0x48, 0x89, 0xC3, 0x48, 0x8B, 0x00, 0x48, 0x89, 0xD9, 0xFF, 0x90, 0xD0, 0x01, 0x00,
                 0x00, 0x84, 0xC0, 0x75, 0x07, 0x48, 0x8B, 0x1D, 0, 0, 0, 0, 0xC3});
    rel(c, ONE + 19, GD);
    rel(c, ONE + 50, RAWPTR);
    put(c, START, {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x48, 0x8D,
                   0x0D, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xFF, 0x25, 0, 0, 0, 0});  // jmp [rip]: startupImpl, at START + 41
    for (int at : {10, 15, 20}) rel(c, START + at, STUB);
    for (int at : {PERM, PERM2}) {
        put(c, at, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x48, 0x01, 0x00, 0x00,
                    0x48, 0x8B, 0x35, 0, 0, 0, 0, 0x48, 0x8D, 0xBC, 0x24, 0xC0, 0x00, 0x00, 0x00, 0x31, 0xD2, 0x45, 0x31, 0xC0,
                    0x31, 0xDB, 0x48, 0x89, 0xF9, 0xE8, 0, 0, 0, 0, 0xC5, 0xF8, 0x57, 0xC0,
                    0x48, 0xB8, at == PERM ? 0x03 : 0xDB, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
                    0x48, 0x81, 0xC4, 0x48, 0x01, 0x00, 0x00, 0x5B, 0x5D, 0x5F, 0x5E, 0x41, 0x5C, 0x41, 0x5D, 0x41, 0x5E, 0x41, 0x5F,  // stack back
                    0xFF, 0x25, 0, 0, 0, 0});  // jmp [rip]: permanentImpl, at PERM + 88
        rel(c, at + 22, REGISTRY);
        rel(c, at + 45, STUB);
    }
    put(c, TAG, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x48, 0x41, 0x8B, 0x50, 0x0C, 0x48, 0x8D, 0x74, 0x24, 0x2C, 0x4C, 0x89, 0xC7,
                 0x48, 0x89, 0xF1, 0xE8, 0, 0, 0, 0, 0x8B, 0x36, 0x8B, 0x0D, 0, 0, 0, 0, 0x8B, 0x15, 0, 0, 0, 0, 0x4C, 0x8D, 0x44, 0x24, 0x28,
                 0x49, 0x89, 0xF8, 0x48, 0x83, 0xC4, 0x48, 0x5B, 0x5F, 0x5E, 0x41, 0x5E,  // r8 and the stack back
                 0xFF, 0x25, 0, 0, 0, 0});                                                // jmp [rip]: typeTagImpl, at TAG + 66
    rel(c, TAG + 25, STUB);
    rel(c, TAG + 33, TYPES);
    rel(c, TAG + 39, TYPES + 4);
    put(c, TYPES, {0, 0, 8, 0, 8, 0, 0, 0});  // the type files' first streaming index, firstOf(8), and their type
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

// Streaming: the archive's files (collection 1) and the raw streamer's (collection 0, the loose files the loader gives
// it). A file's type is its extension's (zdr 5, ztd 6, zld 7, ztyp 8), its hash the joaat of its name without the extension.
// prop_ver and prop_res are resources of version 0x1F, the one the models' store reads; the rest are plain files. Type 7
// has no store until the second registerArchive, and the archive has prop_twice only from then on. A name the store has
// already keeps its first index, and the second handle is dropped (= in the list). An index is the type's first one plus the
// file's place in the store, as in the game.
struct FakeCollection {
    void* const* vtable;
    uint32_t id;
};
static void* g_collectionVt[128];
static FakeCollection g_archive{g_collectionVt, 1}, g_raw{g_collectionVt, 0};
// The files after prop_twice are only registered by typeSession.
static const char* const kArchiveFiles[] = {"prop_a.zdr", "prop_b.zdr", "tex_c.ztd", "prop_ver.zdr", "prop_res.zdr", "late_d.zld", "prop_twice.zdr",
                                            "types_a.ztyp", "types_b.ztyp", "types_late.ztyp"};
constexpr uint32_t kFileCount = sizeof kArchiveFiles / sizeof kArchiveFiles[0], kArchiveCount = 7, kStoreVersion = 0x1F;
static std::vector<std::string> g_rawFiles;
static std::string g_registered;
static int g_registerCount, g_passes;
static std::map<std::string, uint32_t> g_store;  // type and name: the index
constexpr uint32_t firstOf(uint32_t type) { return type << 16; }
static bool g_fewer;  // the archive comes without prop_a and prop_twice

static std::string fileOf(FakeCollection* c, uint32_t handle) {
    uint32_t i = handle & 0xFFFF;
    if (c == &g_archive) return i < kFileCount ? kArchiveFiles[i] : "";
    return i < g_rawFiles.size() ? g_rawFiles[i] : "";
}
static std::string stemOf(std::string f) {
    size_t slash = f.find_last_of("/\\");
    if (slash != std::string::npos) f.erase(0, slash + 1);
    size_t dot = f.rfind('.');
    return dot == std::string::npos ? f : f.substr(0, dot);
}
extern "C" uint64_t collEntryIndex(FakeCollection*, const char* path) {
    g_rawFiles.push_back(path);
    return g_rawFiles.size() - 1;
}
// As in the game: an archive gives its models (.zdr) no 32-bit hash, only the 64-bit key of the name
extern "C" uint32_t collHash32(FakeCollection* c, uint32_t handle) {
    const std::string f = fileOf(c, handle);
    if (c == &g_archive && f.size() > 4 && f.compare(f.size() - 4, 4, ".zdr") == 0) return 0;
    uint32_t h = 0;
    for (char ch : stemOf(f)) {
        h += static_cast<uint8_t>(tolower(static_cast<uint8_t>(ch)));
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    return h + (h << 15);
}
extern "C" uint64_t collHash64(FakeCollection* c, uint32_t handle) {  // FNV-1a of the lower-case stem: any key will do
    uint64_t h = 0xCBF29CE484222325ull;
    for (char ch : stemOf(fileOf(c, handle))) h = (h ^ static_cast<uint8_t>(tolower(static_cast<uint8_t>(ch)))) * 0x100000001B3ull;
    return h;
}
extern "C" uint32_t collType(FakeCollection* c, uint32_t handle) {
    std::string f = fileOf(c, handle);
    const std::string ext = f.size() > 4 ? f.substr(f.size() - 4) : "";
    return ext == ".zdr" ? 5 : ext == ".ztd" ? 6 : ext == ".zld" ? 7 : ext == "ztyp" ? 8 : 0xFF;
}
// The version of a resource, the low 4 bits of its two size words, or -1 for a plain file (no RSC8, or version byte 0)
static int versionOf(FakeCollection* c, uint32_t handle) {
    const std::string f = fileOf(c, handle);
    if (c == &g_archive) return f.rfind("prop_ver", 0) == 0 || f.rfind("prop_res", 0) == 0 ? static_cast<int>(kStoreVersion) : -1;
    wchar_t wide[512];
    MultiByteToWideChar(CP_UTF8, 0, f.c_str(), -1, wide, 512);
    HANDLE h = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    unsigned char b[16] = {};
    DWORD n = 0;
    if (h == INVALID_HANDLE_VALUE) return -1;
    if (!ReadFile(h, b, sizeof b, &n, nullptr)) n = 0;
    CloseHandle(h);
    if (n < 16 || memcmp(b, "RSC8", 4) || !b[4]) return -1;
    return (b[8] & 15) << 4 | (b[12] & 15);
}
extern "C" bool collIsResource(FakeCollection* c, uint32_t handle) { return versionOf(c, handle) >= 0; }
extern "C" uint32_t collId(FakeCollection* c) { return c->id; }
extern "C" void* getCollectionImpl(void*, uint32_t handle) { return handle >> 16 ? &g_archive : &g_raw; }
// The stores: none for type 7 before the second registerArchive. The models' has 64-bit keys, the others 32-bit ones.
struct FakeStore {
    void* const* vtable;
    uint32_t type;
};
struct StoreKey {
    uint32_t kind;
    uint64_t key;
};
static void* g_storeVt[32];
static FakeStore g_stores[] = {{g_storeVt, 5}, {g_storeVt, 6}, {g_storeVt, 7}, {g_storeVt, 8}};
extern "C" void* getStoreImpl(uint32_t type) { return type < 5 || type > 8 || (type == 7 && g_passes < 2) ? nullptr : &g_stores[type - 5]; }
extern "C" bool storeWide(FakeStore* s) { return s->type == 5; }
static std::map<std::pair<uint32_t, uint64_t>, uint32_t> g_keys;  // type and key: the index
static bool g_blind;  // the stores answer for no name, as the game's archive store does
extern "C" __declspec(dllexport) void blindStores() { g_blind = true; }
extern "C" uint32_t* storeFind(FakeStore* s, uint32_t* out, const StoreKey* k) {
    auto at = !g_blind && k->kind == (s->type == 5 ? 4u : 3u) ? g_keys.find({s->type, k->key}) : g_keys.end();
    *out = at == g_keys.end() ? 0xFFFFFFFF : at->second - firstOf(s->type);
    return out;
}
// The clean-up at the start of a session load, if it drops every file: they get new indexes afterwards. `fewer`: the archive
// has no prop_a and no prop_twice from here on.
extern "C" __declspec(dllexport) void dropFiles(bool fewer) {
    g_store.clear();
    g_keys.clear();
    g_fewer = fewer;
}
extern "C" __declspec(dllexport) void allFiles() { g_fewer = false; }
extern "C" uint32_t* registerImpl(uint32_t* out, uint32_t handle) {
    auto c = static_cast<FakeCollection*>(getCollectionImpl(nullptr, handle));
    // no store for the type, or another version than the store's: 0x0FFFFFFF and nothing registered (marked ! here)
    const int version = versionOf(c, handle);
    const bool refused = (collType(c, handle) == 7 && g_passes < 2) || (version >= 0 && version != static_cast<int>(kStoreVersion));
    uint32_t none = 0;
    uint32_t& index = refused ? none : g_store[std::to_string(collType(c, handle)) + stemOf(fileOf(c, handle))];
    g_registered += (c == &g_raw ? "raw" : "arc") + std::string(refused ? "!" : index ? "=" : ":") + stemOf(fileOf(c, handle)) + " ";
    if (!refused && !index) index = firstOf(collType(c, handle)) + ++g_registerCount;
    const uint32_t type = collType(c, handle);
    if (!refused) g_keys[{type, type == 5 ? collHash64(c, handle) : collHash32(c, handle)}] = index;
    *out = refused ? 0x0FFFFFFF : index;
    // The game's RegisterStreamingFile returns nothing: rax is what its last call left, 0xFFFFFFFF after a loose
    // (raw streamer) file under VODKA (vicerpf-modloader issue #2). The index is only in *out.
    return c == &g_raw ? reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(0xFFFFFFFF)) : nullptr;
}
// The game's one-file registration, from other code than the loader's: prop_a's name goes to another file.
extern "C" __declspec(dllexport) void takePropA() {
    uint32_t out = 0;
    registerImpl(&out, 1u << 16);
}
static bool g_slowPacks;  // the start-up packs come with a pause between them
// The archive's files registered, as the game does when it mounts one; what got registered, in order.
extern "C" __declspec(dllexport) const char* registerArchive() {
    g_registered.clear();
    g_passes++;
    auto reg = reinterpret_cast<uint32_t* (*)(uint32_t*, uint32_t)>(const_cast<unsigned char*>(g_code.b + code::REG));
    uint32_t out = 0;
    for (uint32_t i = 0; i < kArchiveCount - (g_passes < 2); i++) {
        if (g_slowPacks && i == 1) Sleep(2200);
        if (g_fewer && (!strcmp(kArchiveFiles[i], "prop_a.zdr") || !strcmp(kArchiveFiles[i], "prop_twice.zdr"))) continue;
        reg(&out, (1u << 16) | i);
    }
    return g_registered.c_str();
}

// The start-up packs' function: the archive's files registered inside it, and what the loader adds once it is back. The
// first time there is a pause of more than 2 s between two of them, as on a slow disk.
static bool g_onlyTypes, g_typesLate;  // typeSession's packs: a model, so a new one can be added, and two type files (LATE: after the start-up packs)
extern "C" void startupImpl() {
    if (g_onlyTypes) {
        auto reg = reinterpret_cast<uint32_t* (*)(uint32_t*, uint32_t)>(const_cast<unsigned char*>(g_code.b + code::REG));
        uint32_t out = 0;
        for (uint32_t i : {1u, 7u, 8u}) if (i == 1 || !g_typesLate) reg(&out, (1u << 16) | i);
        return;
    }
    g_slowPacks = !g_passes;
    registerArchive();
    g_slowPacks = false;
}
extern "C" __declspec(dllexport) const char* startupSets() {
    reinterpret_cast<void (*)()>(const_cast<unsigned char*>(g_code.b + code::START))();
    return g_registered.c_str();
}

// A session load as far as the type files: the start-up packs, a later pack with types_late, then the step for permanent type
// files. Gives what was asked for, in order: "game" for the step's own, and each file as name:index:tag. LOST: the stores drop
// every file before that step. LATE: no type file is in the start-up packs.
static std::string g_asked;
extern "C" void permanentImpl() { g_asked += "game "; }
struct TypeFileTag { uint64_t tag; uint32_t unused, index; };
extern "C" void typeTagImpl(void*, void*, const TypeFileTag* t) {
    std::string name = "?";  // the game would write to an address that isn't there
    for (auto& f : g_store) if (f.second == t->index) name = f.first;
    char line[96];
    snprintf(line, sizeof line, "%s:%X:%llX ", name.c_str(), t->index, t->tag);
    g_asked += line;
}
extern "C" __declspec(dllexport) const char* typeSession(bool lost, bool late) {
    g_asked.clear();
    g_onlyTypes = true, g_typesLate = late;
    reinterpret_cast<void (*)()>(const_cast<unsigned char*>(g_code.b + code::START))();
    g_onlyTypes = false;
    uint32_t out = 0;
    for (uint32_t i : {7u, 8u, 9u})
        if (i == 9 || late) reinterpret_cast<uint32_t* (*)(uint32_t*, uint32_t)>(const_cast<unsigned char*>(g_code.b + code::REG))(&out, (1u << 16) | i);
    if (lost) g_store.clear(), g_keys.clear();
    reinterpret_cast<void (*)()>(const_cast<unsigned char*>(g_code.b + code::PERM))();
    return g_asked.c_str();
}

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
    void* regImpl = reinterpret_cast<void*>(&registerImpl);
    memcpy(b + code::REG + 106, &regImpl, 8);
    void* storeImpl = reinterpret_cast<void*>(&getStoreImpl);
    memcpy(b + code::GETSTORE + 6, &storeImpl, 8);
    g_storeVt[0x10 / 8] = reinterpret_cast<void*>(&storeFind);
    g_storeVt[0xC8 / 8] = reinterpret_cast<void*>(&storeWide);
    void* collImpl = reinterpret_cast<void*>(&getCollectionImpl);
    memcpy(b + code::GETCOLL + 6, &collImpl, 8);
    void* startImpl = reinterpret_cast<void*>(&startupImpl);
    memcpy(b + code::START + 41, &startImpl, 8);
    void* permImpl = reinterpret_cast<void*>(&permanentImpl);
    memcpy(b + code::PERM + 88, &permImpl, 8);
    memcpy(b + code::PERM2 + 88, &permImpl, 8);
    void* tagImpl = reinterpret_cast<void*>(&typeTagImpl);
    memcpy(b + code::TAG + 66, &tagImpl, 8);
    void* raw = &g_raw;
    memcpy(b + code::RAWPTR, &raw, 8);
    g_collectionVt[0x2A8 / 8] = reinterpret_cast<void*>(&collEntryIndex);
    g_collectionVt[0x2B0 / 8] = reinterpret_cast<void*>(&collHash32);
    g_collectionVt[0x2B8 / 8] = reinterpret_cast<void*>(&collHash64);
    g_collectionVt[0x2C0 / 8] = reinterpret_cast<void*>(&collType);
    g_collectionVt[0x308 / 8] = reinterpret_cast<void*>(&collIsResource);
    g_collectionVt[0x3D0 / 8] = reinterpret_cast<void*>(&collId);
    VirtualProtect(b, sizeof g_code, old, &old);
    FlushInstructionCache(GetCurrentProcess(), b, sizeof g_code);
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) fill();
    return TRUE;
}
