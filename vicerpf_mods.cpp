// vicerpf_mods: the game opens the rebuilt archives of `vicerpf mod pack` in place of its own.
//
// Drop vicerpf_mods.dll into VIctory's mods folder (%LOCALAPPDATA%\victory\mods) and the rebuilt archives
// into rpf\ beside it, at their paths in the package: rpf\common.rpf, rpf\pack\story000\story000.rpf.
// When the game opens a file for reading and rpf\ holds one at the same path below the game folder, it
// is given that one: rebuilt archives, and rebuilt texture stores (rpf\data\ttdb\ui\ttdb_ui.ttpf). The
// whole path counts, as one store name is in several places (data\ttdb\ui\ttdb_ui.ttpf and
// pack\core_restofworld\data\ttdb\ui\ttdb_ui.ttpf). The game install is never written to.
//
// How: VIctory maps the title image (LdrRegisterDllNotification sees it), then resolves its imports and
// calls its entry point. A hook on the entry point runs once the imports are in place; it hooks the
// CreateFileW and CreateFile2 the title imports (VIctory's own, which its DirectStorage OpenFile goes
// through too), and the GetFileAttributesW and GetFileAttributesExW it calls before it opens an archive.
// A title that is mapped and bound already when this DLL is loaded is hooked right away (mappedGame), and Windows' own
// CreateFileW with it when there are rebuilt or patched files, for a layer whose DirectStorage opens the archives itself.
// Log: vicerpf_mods.log beside the DLL, with every .rpf and .ttpf the game opens, and (the
// first 200,000) reads of the rebuilt files: their offsets show which entries the game used.
#include <windows.h>
#include <winternl.h>
#include <psapi.h>
#include <share.h>
#include <intrin.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <memory>
#include <mutex>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "inflate.h"

namespace {

std::wstring g_dir;
std::wstring g_gameDir;
FILE* g_log = nullptr;
std::mutex g_lock;
std::vector<std::pair<std::wstring, std::wstring>> g_mods;  // (path below the game folder, rebuilt file)
std::atomic<int> g_seen{0};

void logf(const wchar_t* fmt, ...) {
    if (!g_log) return;
    std::lock_guard<std::mutex> lock(g_lock);
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(g_log, fmt, ap);
    va_end(ap);
    fputwc(L'\n', g_log);
    fflush(g_log);
}

const wchar_t kSep = static_cast<wchar_t>(0x5C);  // backslash

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = c == L'/' ? kSep : static_cast<wchar_t>(towlower(c));
    return s;
}

bool endsWith(const std::wstring& s, const wchar_t* tail) {
    size_t n = wcslen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// Why `file` can't be the archive its name says it is, empty when nothing is wrong or it isn't an .rpf: a copy that stopped
// leaves an empty file, or one of the full size that is all zeros. Only the start is read, so most cut copies pass.
std::wstring archiveProblem(const std::wstring& file) {
    if (!endsWith(lower(file), L".rpf")) return {};
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};  // the game gets its own when it does not open then either (fallBack)
    char start[4] = {};
    DWORD got = 0;
    const bool ok = ReadFile(f, start, sizeof start, &got, nullptr);
    CloseHandle(f);
    if (!ok) return {};
    if (!got) return L"it is empty";
    return got == sizeof start && !memcmp(start, "\0\0\0", sizeof start) ? L"it starts with zeros (a copy that stopped?)" : L"";
}

// Every file under `dir` (recursively), keyed by its path from the rpf folder, into OUT.
void findMods(const std::wstring& dir, const std::wstring& rel, std::vector<std::pair<std::wstring, std::wstring>>& out) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + kSep + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            findMods(dir + kSep + n, rel + kSep + n, out);
        } else if (rel.empty() && lower(n) == L"vicerpf-signed.txt") {
            continue;  // vicerpf's list of the files it wrote in place (allSigned), not a file of the game
        } else if (const std::wstring bad = archiveProblem(dir + kSep + n); !bad.empty()) {
            logf(L"%s: not used: %s", (dir + kSep + n).c_str(), bad.c_str());
        } else {
            out.emplace_back(lower(rel + kSep + n), dir + kSep + n);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Loose files: loose\<mod>\<mount>\<path> beside the DLL, nothing rebuilt. Mount g is the game folder: those files
// join the rebuilt ones above (whole archives, texture stores) and are opened in place of the game's by CreateFileW.
// Any other mount is one of the game's own (common, platform, update): the game asks GetDevice which device holds
// common:/data/version.txt, and gets a device of the game's own kind, fiDeviceRelative, over its local disk device,
// whose name is the mod's folder for that mount. Mods are taken in name order; the first one to have a file wins.
struct RelativeDevice {         // rage::fiDeviceRelative, 0x118 bytes (two sit 0x118 apart in the game's data)
    void* vtable;
    void* device;               // the device below: the game's local disk device
    char name[256];             // its FixName gives name + (path + nameOffset)
    int32_t nameOffset;
    int32_t pad;
};
static_assert(sizeof(RelativeDevice) == 0x118, "fiDeviceRelative is 0x118 bytes");

struct LooseMount {
    std::string mount;          // "common"
    std::wstring dir;           // loose\<mod>\common
    RelativeDevice dev{};
};
// What the loose folder holds, built at load and again when it changes (a rescan), then swapped in whole.
struct LooseIndex {
    std::unordered_map<std::string, LooseMount*> files;  // "common:/data/version.txt" -> the mount of the mod that has it
    std::vector<std::string> mounts;
    std::vector<std::pair<std::wstring, std::wstring>> whole;  // mount g: (path below the game folder, the file)
    size_t archives = 0;        // loose .rpf files: they need the signature switch
};
std::mutex g_looseLock;
// Never freed: the game may hold a device while a file is open, and a handle's read log names a file of an index.
std::vector<std::unique_ptr<LooseMount>> g_looseMounts;
std::vector<std::shared_ptr<const LooseIndex>> g_looseIndexes;
std::atomic<const LooseIndex*> g_index{nullptr};
std::wstring g_looseRoot;
bool g_signatureOn = false;     // the game checks archives' signatures: a loose .rpf found later waits for a restart
std::atomic<void**> g_relativeVtable{nullptr};
void* g_localDevice = nullptr;
bool g_mountsOff = false, g_allOff = false;  // what the title has no place for is off, and off the list of files: writeServed

std::string utf8(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], n, nullptr, nullptr);
    return out;
}

// "common:/data/version.txt" for "Data\Version.txt" under mount common: ASCII lowercase, forward slashes.
std::string looseKey(const std::string& mount, const std::string& rel) {
    std::string k = mount + ":/" + rel;
    for (auto& c : k) c = c == '\\' ? '/' : static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return k;
}

// An archive found by a rescan while the game checks signatures: the game can't take it, so it waits for a restart.
bool archiveWaits(const std::wstring& file, bool later) {
    if (!later || !g_signatureOn || !endsWith(lower(file), L".rpf")) return false;
    logf(L"loose %s: an archive added while the game runs with the signature check on: used from the next start", file.c_str());
    return true;
}

void findLooseFiles(LooseIndex& idx, LooseMount* m, const std::wstring& dir, const std::wstring& rel, bool later) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + kSep + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        std::wstring r = rel.empty() ? n : rel + kSep + n;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            findLooseFiles(idx, m, dir + kSep + n, r, later);
            continue;
        }
        std::string key = looseKey(m->mount, utf8(r));
        // the game's FixName copies the whole path into 255 bytes
        if (strlen(m->dev.name) + key.size() - m->mount.size() - 2 >= 255) {
            logf(L"loose %S: path too long for the game (255 bytes), left out", key.c_str());
        } else if (const std::wstring bad = archiveProblem(dir + kSep + n); !bad.empty()) {
            logf(L"loose %S: not used: %s", key.c_str(), bad.c_str());
        } else if (archiveWaits(r, later)) {
        } else if (!idx.files.emplace(key, m).second) {
            logf(L"loose %S: %s has it too; the first mod's is used", key.c_str(), m->dir.c_str());
        } else if (endsWith(lower(r), L".rpf")) {
            idx.archives++;
            if (!later && m->mount == "platform")
                logf(L"loose %S: an archive the game mounts through a changeset (weapon metadata, a language) crashes it at start when "
                     L"it is loose; if the game does not start, take this one out", key.c_str());
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

std::vector<std::wstring> subfolders(const std::wstring& dir) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + kSep + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        std::wstring n = fd.cFileName;
        if (n != L"." && n != L".." && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const std::wstring& a, const std::wstring& b) { return lower(a) < lower(b); });
    return out;
}

// The device for a mod's mount folder: the one made before for that folder, so a device the game holds stays good.
LooseMount* mountFor(const std::wstring& dir, const std::wstring& mount) {
    for (auto& m : g_looseMounts)
        if (m->dir == dir) return m.get();
    auto m = std::make_unique<LooseMount>();
    m->mount = utf8(lower(mount));
    m->dir = dir;
    std::string name = utf8(dir) + '\\';
    if (name.size() >= sizeof m->dev.name) {
        logf(L"loose %s: folder path too long for the game (255 bytes), left out", dir.c_str());
        return nullptr;
    }
    memcpy(m->dev.name, name.c_str(), name.size() + 1);
    m->dev.nameOffset = static_cast<int32_t>(m->mount.size() + 2);  // "common:/"
    m->dev.vtable = g_relativeVtable.load();
    m->dev.device = g_localDevice;
    g_looseMounts.push_back(std::move(m));
    return g_looseMounts.back().get();
}

// LATER: a rescan while the game runs.
void findLoose(bool later) {
    std::lock_guard<std::mutex> lock(g_looseLock);
    auto idx = std::make_shared<LooseIndex>();
    for (auto& mod : subfolders(g_looseRoot)) {
        for (auto& mount : subfolders(g_looseRoot + kSep + mod)) {
            std::wstring dir = g_looseRoot + kSep + mod + kSep + mount;
            if (lower(mount) == L"stream") continue;  // streamed assets: findStream, at start only
            if (lower(mount) == L"patch") continue;   // patched ranges: findPatches, at start only
            if (lower(mount) == L"g") {
                std::vector<std::pair<std::wstring, std::wstring>> found;
                findMods(dir, L"", found);
                // a path a rebuilt file or an earlier mod already has keeps that one
                for (auto& f : found) {
                    bool taken = false;
                    for (auto& m : g_mods) taken = taken || m.first == f.first;
                    for (auto& m : idx->whole) taken = taken || m.first == f.first;
                    if (taken) logf(L"loose g:%s: taken already by an earlier mod or a rebuilt file, %s left out", f.first.c_str(), f.second.c_str());
                    else if (!archiveWaits(f.second, later)) idx->whole.push_back(f), idx->archives += endsWith(f.first, L".rpf");
                }
                continue;
            }
            LooseMount* m = mountFor(dir, mount);
            if (!m) continue;
            findLooseFiles(*idx, m, dir, L"", later);
            if (std::find(idx->mounts.begin(), idx->mounts.end(), m->mount) == idx->mounts.end()) idx->mounts.push_back(m->mount);
        }
    }
    logf(L"loose%s: %zu files under the game's mounts, %zu whole files below the game folder, in %s", later ? L" (rescanned)" : L"",
         idx->files.size(), idx->whole.size(), g_looseRoot.c_str());
    g_looseIndexes.push_back(idx);
    g_index.store(idx.get());
}

// A rescan after the loose folder changes, once it has been quiet for a second (a mod being copied in changes it many
// times): files added, changed or taken out are used for what the game opens from then on.
void writeServed();
DWORD WINAPI watchLoose(void*) {
    HANDLE ch = FindFirstChangeNotificationW(g_looseRoot.c_str(), TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                             FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
    if (ch == INVALID_HANDLE_VALUE) {
        logf(L"loose: the folder can't be watched (error %lu): changes need a restart", GetLastError());
        return 0;
    }
    while (WaitForSingleObject(ch, INFINITE) == WAIT_OBJECT_0) {
        do {
            if (!FindNextChangeNotification(ch)) return 0;
        } while (WaitForSingleObject(ch, 1000) == WAIT_OBJECT_0);
        findLoose(true);
        writeServed();
    }
    return 0;
}

std::wstring normParts(const wchar_t* path) {
    std::wstring p = lower(path), out;
    if (p.compare(0, 4, L"\\\\?\\") == 0 || p.compare(0, 4, L"\\??\\") == 0) p.erase(0, 4);
    size_t at = p.find(L':');
    at = at == std::wstring::npos ? 0 : at + 1;
    while (at < p.size()) {
        size_t end = p.find(kSep, at);
        if (end == std::wstring::npos) end = p.size();
        std::wstring part = p.substr(at, end - at);
        if (!part.empty() && part != L".") out += kSep + part;
        at = end + 1;
    }
    return out;
}

// `path` below the game folder, as the keys are: lowercase, a backslash before each part, "." parts left
// out. Layers give the title the game folder as a drive (G:\common.rpf, G:\.\data\ttdb\ui\ttdb_ui.ttpf)
// or open real host paths under the game folder (C:\Games\...\game\common.rpf). The folder the layer was seen to
// open the game's files from counts before the one taken from the .exe (see askLayer).
std::atomic<const std::wstring*> g_layerDir{nullptr};
std::atomic<bool> g_opensDirect{false};  // no layer to ask: the title calls Windows' own CreateFileW (see learnFolder)
bool isThere(const wchar_t* path, bool ours = false);
std::wstring belowGame(const wchar_t* path) {
    std::wstring out = normParts(path);
    const std::wstring* layer = g_layerDir.load();
    auto below = [&](const std::wstring& dir) { return !dir.empty() && out.size() > dir.size() && out.compare(0, dir.size(), dir) == 0 && out[dir.size()] == kSep; };
    const std::wstring& dir = layer ? *layer : g_gameDir;
    if (below(dir)) out.erase(0, dir.size());
    // a file asked for below the .exe's folder and not there counts as the game's, as it does until the folder is known
    else if (layer && g_opensDirect.load() && below(g_gameDir) && !isThere(path)) out.erase(0, g_gameDir.size());
    return out;
}

// The rebuilt file for `p`, a path as belowGame gives it, or null.
const wchar_t* listedMod(const std::wstring& p) {
    for (auto& m : g_mods) {
        if (p == m.first) return m.second.c_str();
    }
    if (const LooseIndex* idx = g_index.load()) {
        for (auto& m : idx->whole) {
            if (p == m.first) return m.second.c_str();
        }
    }
    return nullptr;
}

// The rebuilt file to open for `path`, or null. The open is logged.
const wchar_t* modFor(const wchar_t* path, DWORD access) {
    if (!path) return nullptr;
    std::wstring p = belowGame(path);
    if ((endsWith(p, L".rpf") || endsWith(p, L".ttpf")) && g_seen.fetch_add(1) < 400) logf(L"open %s", path);
    if (access & (GENERIC_WRITE | GENERIC_ALL)) return nullptr;
    const wchar_t* mod = listedMod(p);
    if (mod) logf(L"  -> %s", mod);
    return mod;
}

using CreateW = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using Create2 = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, DWORD, void*);
// NtReadFile: ReadFile ends in it, and so does Rust's seek_read (larp's DirectStorage), which never calls ReadFile
using Read = LONG(NTAPI*)(HANDLE, HANDLE, void*, void*, void*, PVOID, ULONG, PLARGE_INTEGER, PULONG);
CreateW g_createW = nullptr;
Create2 g_create2 = nullptr;

// A rebuilt file on drive G: is opened with Windows' own CreateFileW, not the one the title was given. The title opens
// its own files as G:\..., and VODKA's CreateFileW turns every G:\ path into one below the game folder, so a mods
// folder on a real drive G: was looked for there and not found (error 3). The path also goes by the drive's volume
// (\\?\Volume{...}\) when it has one. Rebuilt files elsewhere still go through the title's CreateFileW, as the layers'
// DirectStorage expects. This follows VicePeds' patch to the loader (MIT, see THIRD_PARTY_NOTICES.md).
CreateW g_realCreateW = nullptr;
Create2 g_realCreate2 = nullptr;
CreateW g_windowsCreateW = nullptr;  // Windows' own CreateFileW and CreateFile2, when hooked (hookFiles)
Create2 g_windowsCreate2 = nullptr;
bool g_noLayer = false;  // the CreateFileW the title imports is Windows' own
thread_local int t_titleOpen = 0;  // this thread is in an open of the title's: what reaches Windows from there is known
struct TitleOpen {
    TitleOpen() { t_titleOpen++; }
    ~TitleOpen() { t_titleOpen--; }
};
std::once_flag g_realOnce;
std::wstring g_volumeG;  // \\?\Volume{...}\ of a real drive G:, when there is one

void findReal() {
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    // where Windows' own CreateFileW is hooked (hookFiles), the hook's original. If the hook comes later, the export does
    // too: it goes through our hook then, which leaves the path of a rebuilt file alone
    g_realCreateW = g_windowsCreateW ? g_windowsCreateW : reinterpret_cast<CreateW>(GetProcAddress(kb, "CreateFileW"));
    g_realCreate2 = g_windowsCreate2 ? g_windowsCreate2 : reinterpret_cast<Create2>(GetProcAddress(kb, "CreateFile2"));
    wchar_t vol[MAX_PATH];
    if (GetVolumeNameForVolumeMountPointW(L"G:\\", vol, MAX_PATH)) g_volumeG = vol;
}

// A rebuilt file on drive G:: the path to open it by (through the volume when there is one), and Windows' own
// CreateFileW and CreateFile2 found. Null for any other file.
const wchar_t* onDriveG(const wchar_t* mod) {
    if (!mod || towupper(mod[0]) != L'G' || mod[1] != L':' || mod[2] != L'\\') return nullptr;
    std::call_once(g_realOnce, findReal);
    static std::once_flag said;
    std::call_once(said, [] { logf(L"rebuilt files on drive G: open through Windows' own CreateFileW%s%s", g_volumeG.empty() ? L"" : L", by its volume ", g_volumeG.c_str()); });
    if (g_volumeG.empty()) return mod;
    thread_local std::wstring out;
    out = g_volumeG + (mod + 3);
    return out.c_str();
}
Read g_read = nullptr;

// Patched ranges of the game's own files: loose\<mod>\patch\<path below the game folder>\<any name>.bin. The game opens and
// reads its own file, and bytes in a range are swapped as they are read, so a change of a few bytes in a 76 GB archive
// needs no copy of it. A .bin is a PatchHeader, then the new bytes (as many as they replace). At the start the range is read
// from the game's file and has to be the one the patch was made for; else the patch is left out.
struct PatchHeader {
    char magic[8];              // "VPATCH01"
    uint64_t offset, fileSize;  // where in the game's file, and that file's size
    uint32_t length, zero;
    uint64_t stock;             // FNV-1a 64 of the game's bytes there
};
static_assert(sizeof(PatchHeader) == 40, "the layout patch files have");
const uint32_t kMaxPatchLength = 64u << 20;
const int kMaxPatchUsesLogged = 20;

struct Patch {
    PatchHeader head{};
    std::vector<uint8_t> bytes;
    std::wstring file;
    std::atomic<int> uses{0};

    bool touches(uint64_t off, uint64_t n) const { return off < head.offset + head.length && head.offset < off + n; }
};
struct PatchedFile {
    std::wstring path;             // below the game folder, as the keys are
    uint64_t size = 0, index = 0;  // which file it is: its size and its number on the volume
    int64_t shift = 0;             // taken off its write time (hkQuery), in 100 ns
    std::vector<std::unique_ptr<Patch>> patches;
    std::atomic<bool> shiftLogged{false};

    bool touched(uint64_t off, uint64_t n) const {
        return std::any_of(patches.begin(), patches.end(), [&](auto& p) { return p->touches(off, n); });
    }
};
std::vector<std::unique_ptr<PatchedFile>> g_patched;  // filled before the hooks go in, then only read
std::atomic<bool> g_patching{false};                  // every hook the patches need is in

// The game's open handles of patched files. They are found without a lock, and changed with g_lock held.
struct PatchHandle {
    std::atomic<HANDLE> handle{nullptr};  // null: free
    std::atomic<PatchedFile*> file{nullptr};
    int opening = 0;                      // the same for a handle and its duplicates, which share the completion port
    HANDLE port = nullptr;                // the port the game tied to it, by a handle of our own, or null
    void* key = nullptr;
    bool portKnown = true;                // false: it may be tied to a port we haven't seen or couldn't keep
};
const int kMaxPatchHandles = 4096;
PatchHandle g_patchHandles[kMaxPatchHandles];
std::atomic<int> g_nPatchHandles{0};
std::atomic<int> g_notFollowed{0};  // how often the log has said that a handle can't be followed
int g_nOpenings = 0;

using Close = BOOL(WINAPI*)(HANDLE);
using Duplicate = LONG(NTAPI*)(HANDLE, HANDLE, HANDLE, HANDLE*, ACCESS_MASK, ULONG, ULONG);
using Query = LONG(NTAPI*)(HANDLE, void*, void*, ULONG, ULONG);
using SetInfo = LONG(NTAPI*)(HANDLE, void*, void*, ULONG, ULONG);
using QueueApc = LONG(NTAPI*)(HANDLE, void*, void*, void*, void*);
using PostPort = LONG(NTAPI*)(HANDLE, void*, void*, LONG, ULONG_PTR);
using NtCloseFn = LONG(NTAPI*)(HANDLE);
Close g_close = nullptr;
NtCloseFn g_ntClose = nullptr;
Duplicate g_duplicate = nullptr;
Query g_query = nullptr;
SetInfo g_setInfo = nullptr;
QueueApc g_queueApc = nullptr;
PostPort g_postPort = nullptr;

// FILE_INFORMATION_CLASS, which winternl.h has only in part
enum : ULONG { kFileBasic = 4, kFileStandard = 5, kFileInternal = 6, kFileAccess = 8, kFileMode = 16, kFileAll = 18, kFileCompletion = 30, kFileNetworkOpen = 34, kFileReplaceCompletion = 61 };
const LONG kPending = static_cast<LONG>(STATUS_PENDING);
const LONG kNoMemory = static_cast<LONG>(0xC0000017);        // STATUS_NO_MEMORY
const LONG kBufferOverflow = static_cast<LONG>(0x80000005);  // STATUS_BUFFER_OVERFLOW

uint64_t fnv1a(const void* data, size_t n, uint64_t h = 0xCBF29CE484222325ull) {
    auto b = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

PatchedFile* patchedFor(const wchar_t* path, DWORD access) {
    if (g_patched.empty() || !path || access & (GENERIC_WRITE | GENERIC_ALL)) return nullptr;
    const std::wstring key = belowGame(path);
    for (auto& f : g_patched)
        if (f->path == key) return f.get();
    return nullptr;
}

// The patched file H is open on, asked of the file itself: also for a handle not seen opened, or closed unseen and used
// again for another file.
PatchedFile* patchedFileOf(HANDLE h) {
    IO_STATUS_BLOCK iosb{};
    uint64_t index = 0;
    struct { LARGE_INTEGER allocated, end; ULONG links; BOOLEAN deleting, folder; } standard{};
    if (g_query(h, &iosb, &index, sizeof index, kFileInternal) < 0) return nullptr;
    for (auto& f : g_patched)
        if (f->index == index && g_query(h, &iosb, &standard, sizeof standard, kFileStandard) >= 0 && static_cast<uint64_t>(standard.end.QuadPart) == f->size) return f.get();
    return nullptr;
}

PatchHandle* findPatchHandle(HANDLE h) {
    if (!h || !g_patching.load()) return nullptr;
    const int count = g_nPatchHandles.load();
    for (int i = 0; i < count; i++)
        if (g_patchHandles[i].handle.load() == h) return &g_patchHandles[i];
    return nullptr;
}

// Past our own hook, which would look for the handle and may take g_lock: that can be held here.
void closeOwn(HANDLE h) {
    if (h) g_ntClose(h);
}

// A handle of our own of PORT, as the game may close its one. Past our own hook: g_lock is held here.
HANDLE keepPort(HANDLE port) {
    HANDLE own = nullptr;
    if (port && g_duplicate(GetCurrentProcess(), port, GetCurrentProcess(), &own, 0, 0, DUPLICATE_SAME_ACCESS) < 0) return nullptr;
    return own;
}

// with g_lock held
void freePatchHandle(PatchHandle& p) {
    p.handle.store(nullptr);
    closeOwn(p.port);
    p.port = nullptr;
}

void forgetPatched(HANDLE h) {
    if (!findPatchHandle(h)) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (PatchHandle* p = findPatchHandle(h)) freePatchHandle(*p);
}

// Whether H was given the right to write, whatever it was asked for by (MAXIMUM_ALLOWED too). Yes when it can't be told.
bool canWrite(HANDLE h) {
    IO_STATUS_BLOCK iosb{};
    ACCESS_MASK access = 0;
    return g_query(h, &iosb, &access, sizeof access, kFileAccess) < 0 || access & (FILE_WRITE_DATA | FILE_APPEND_DATA);
}

// ORIG: the handle H is a duplicate of, or null when H is a new opening of F. PORTKNOWN: H was seen from its opening on.
// False when H can't be followed, or can write: what is read through it may be written back, so it reads the game's bytes.
bool rememberPatched(HANDLE h, PatchedFile* f, HANDLE orig = nullptr, bool portKnown = true) {
    if (!f || !h || h == INVALID_HANDLE_VALUE || !g_patching.load() || canWrite(h)) return false;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (PatchHandle* old = findPatchHandle(h)) freePatchHandle(*old);  // the value of a handle that was closed unseen
        const int count = g_nPatchHandles.load();
        int i = 0;
        while (i < count && g_patchHandles[i].handle.load()) i++;
        if (i < kMaxPatchHandles) {
            const PatchHandle* from = findPatchHandle(orig);
            PatchHandle& p = g_patchHandles[i];
            p.file.store(f);
            p.opening = from ? from->opening : ++g_nOpenings;
            p.port = from ? keepPort(from->port) : nullptr;
            p.key = from ? from->key : nullptr;
            p.portKnown = from ? from->portKnown && (p.port || !from->port) : portKnown && !orig;
            p.handle.store(h);
            if (i == count) g_nPatchHandles.store(count + 1);
            return true;
        }
    }
    if (g_notFollowed.fetch_add(1) < 20) logf(L"patch: one more handle of %s can't be followed: it is read without the patches", f->path.c_str());
    return false;
}

// Whether H, open on F, may be given F's other write time: its reads are patched, or it can't read. A handle that was not
// seen opened is followed from here on. One that can write, or that there is no room for, reads the game's bytes, so it has
// to have the real time: a layer would keep those bytes under the other one.
bool followed(HANDLE h, PatchedFile* f) {
    const PatchHandle* known = findPatchHandle(h);
    if (known && known->file.load() == f) return true;
    IO_STATUS_BLOCK iosb{};
    ACCESS_MASK access = 0;
    if (g_query(h, &iosb, &access, sizeof access, kFileAccess) < 0 || access & (FILE_WRITE_DATA | FILE_APPEND_DATA)) return false;
    return !(access & FILE_READ_DATA) || rememberPatched(h, f, nullptr, false);
}

// H has a duplicate that isn't followed: a port tied through that one goes unseen.
void doubtPort(HANDLE h) {
    std::lock_guard<std::mutex> lock(g_lock);
    const PatchHandle* known = findPatchHandle(h);
    if (!known) return;
    const int opening = known->opening, count = g_nPatchHandles.load();
    for (int i = 0; i < count; i++)
        if (g_patchHandles[i].handle.load() && g_patchHandles[i].opening == opening) g_patchHandles[i].portKnown = false;
}

// NtDuplicateObject (DuplicateHandle): a duplicate of a patched file's handle within the game is that file's too.
LONG NTAPI hkDuplicate(HANDLE from, HANDLE h, HANDLE to, HANDLE* out, ACCESS_MASK access, ULONG attributes, ULONG options) {
    const PatchHandle* known = findPatchHandle(h);
    PatchedFile* f = known ? known->file.load() : nullptr;
    auto here = [](HANDLE process) { return process == GetCurrentProcess() || GetProcessId(process) == GetCurrentProcessId(); };
    if (!f || !here(from)) return g_duplicate(from, h, to, out, access, attributes, options);
    // DUPLICATE_CLOSE_SOURCE closes H whether or not the rest works. It is done here, once the duplicate has H's port.
    const LONG status = g_duplicate(from, h, to, out, access, attributes, options & ~static_cast<ULONG>(DUPLICATE_CLOSE_SOURCE));
    if (status >= 0 && to && !(out && here(to) && rememberPatched(*out, f, h))) doubtPort(h);
    if (options & DUPLICATE_CLOSE_SOURCE) {
        forgetPatched(h);
        closeOwn(h);
    }
    return status;
}

// NtSetInformationFile: which completion port the game ties a patched file's handle to (CreateIoCompletionPort, the
// thread pool's), for patchedRead to post to.
LONG NTAPI hkSetInfo(HANDLE h, void* iosb, void* info, ULONG len, ULONG cls) {
    const LONG status = g_setInfo(h, iosb, info, len, cls);
    struct Tied { HANDLE port; void* key; };
    if (status < 0 || (cls != kFileCompletion && cls != kFileReplaceCompletion) || !info || len < sizeof(Tied)) return status;
    if (!findPatchHandle(h)) return status;
    const Tied tied = *static_cast<const Tied*>(info);
    std::lock_guard<std::mutex> lock(g_lock);
    const PatchHandle* known = findPatchHandle(h);
    const int opening = known ? known->opening : 0, count = g_nPatchHandles.load();
    for (int i = 0; i < count; i++) {
        PatchHandle& p = g_patchHandles[i];
        if (!p.handle.load() || p.opening != opening) continue;
        closeOwn(p.port);
        p.port = keepPort(tied.port);
        p.key = tied.key;
        p.portKnown = p.port || !tied.port;
    }
    return status;
}

// NtQueryInformationFile: every way to ask an open file for its write time ends in it (GetFileInformationByHandle, its Ex
// form, GetFileTime). VODKA keeps unpacked blocks on disk under the file's name, size, write time and offset, and uses
// those without reading the file. So a patched file is given another write time, which follows from its patches: blocks
// kept without the patches, or with others, aren't found, and a game without the patches doesn't find ours. Only a handle
// whose reads are patched gets it (followed).
LONG NTAPI hkQuery(HANDLE h, void* iosb, void* info, ULONG len, ULONG cls) {
    const LONG status = g_query(h, iosb, info, len, cls);
    if ((cls != kFileBasic && cls != kFileAll && cls != kFileNetworkOpen) || !info || !g_patching.load()) return status;
    if (status < 0 && status != kBufferOverflow) return status;  // that one: only the name at the end of kFileAll is cut off
    PatchedFile* f = patchedFileOf(h);
    if (!f || !followed(h, f)) return status;
    uint8_t* at = static_cast<uint8_t*>(info) + offsetof(FILE_BASIC_INFO, LastWriteTime);  // the same place in all three
    int64_t written = 0;
    memcpy(&written, at, sizeof written);
    if (written <= f->shift) return status;
    written -= f->shift;
    memcpy(at, &written, sizeof written);
    if (!f->shiftLogged.exchange(true)) logf(L"patch: %s is given another write time, so blocks a layer kept without these patches aren't used", f->path.c_str());
    return status;
}

// Whether H is read one read at a time, from the file's own position when the reader gives none.
bool isSync(HANDLE h) {
    IO_STATUS_BLOCK iosb{};
    ULONG mode = 0;
    return g_query(h, &iosb, &mode, sizeof mode, kFileMode) >= 0 && (mode & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT));
}

// Held from asking for the position of H's opening until a read from there has moved it: two threads reading one after the
// other would both be given the first one's patches otherwise. The same lock for a handle and its duplicates.
std::unique_lock<std::mutex> holdPosition(HANDLE h) {
    static std::mutex positions[64];
    int opening = 0;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        const PatchHandle* known = findPatchHandle(h);
        if (!known) return {};
        opening = known->opening;
    }
    return std::unique_lock<std::mutex>(positions[static_cast<unsigned>(opening) % 64]);
}

// Where a read of H starts. AT negative (FILE_USE_FILE_POINTER_POSITION) or null: the file's own position.
uint64_t readOffset(HANDLE h, const LARGE_INTEGER* at) {
    if (at && at->QuadPart >= 0) return static_cast<uint64_t>(at->QuadPart);
    LARGE_INTEGER zero{}, pos{};
    SetFilePointerEx(h, zero, &pos, FILE_CURRENT);
    return static_cast<uint64_t>(pos.QuadPart);
}

// Puts the patches of F over BUF, which holds N bytes read at OFF.
void applyPatches(PatchedFile& f, void* buf, uint64_t off, uint64_t n) {
    for (auto& p : f.patches) {
        if (!p->touches(off, n)) continue;
        const uint64_t start = p->head.offset, from = (std::max)(off, start), to = (std::min)(off + n, start + p->head.length);
        memcpy(static_cast<uint8_t*>(buf) + (from - off), p->bytes.data() + (from - start), static_cast<size_t>(to - from));
        if (p->uses.fetch_add(1) < kMaxPatchUsesLogged) logf(L"patch %s: used, read 0x%llX +0x%llX", p->file.c_str(), off, n);
    }
}

// Room for N bytes that nobody looks at, shared by every read that needs some. Never freed: a read may still be under way.
void* discarded(ULONG n) {
    static std::mutex lock;
    static void* room = nullptr;
    static SIZE_T size = 0;
    std::lock_guard<std::mutex> hold(lock);
    if (n > size) {
        SIZE_T more = 1u << 20;
        while (more < n) more *= 2;  // doubling: the old ones add up to less than the last
        void* bigger = VirtualAlloc(nullptr, more, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!bigger) return nullptr;
        room = bigger, size = more;
    }
    return room;
}

// A read at OFF that touches a patch of F; the other arguments are NtReadFile's. Windows tells the game that a read is
// done as the bytes arrive, before we could change them. So the read is made without the game's event, callback and
// completion port, waited for and patched, and only then is the game told, in each way it asked for. On an overlapped
// handle the answer is always STATUS_PENDING, which it has to expect there. Where the handle may be tied to a completion
// port we don't have, Windows has to tell the game: once the patched bytes are in, the same read is made again as the game
// asked for it, only into memory nobody looks at.
LONG patchedRead(PatchedFile& f, uint64_t off, HANDLE h, HANDLE ev, void* apc, void* ctx, IO_STATUS_BLOCK* iosb, void* buf, ULONG n, PLARGE_INTEGER at, PULONG key) {
    IO_STATUS_BLOCK mine{};
    const bool sync = isSync(h);
    HANDLE port = nullptr;
    void* portKey = nullptr;
    void* again = nullptr;
    if (ctx && !apc && !sync) {  // kept from the start: the game may close the file before the read is done, and is told all the same
        bool portKnown = false;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            if (const PatchHandle* known = findPatchHandle(h)) {
                port = keepPort(known->port), portKey = known->key;
                portKnown = known->portKnown && (port || !known->port);
            }
        }
        if (!portKnown) {
            closeOwn(port);
            port = nullptr;
            again = discarded(n);
            // refused, not read without the patches: a layer would keep the game's bytes under the other write time
            if (!again) return kNoMemory;
        }
    }
    // with no event of the game's, Windows signals the file itself, so ours has to do without one too
    HANDLE done = !sync && ev ? CreateEventW(nullptr, TRUE, FALSE, nullptr) : nullptr;
    volatile LONG& state = mine.Status;
    state = kPending;
    if (ev) ResetEvent(ev);
    const LONG status = g_read(h, done, nullptr, nullptr, &mine, buf, n, at, key);
    if (status == kPending)
        while (state == kPending) WaitForSingleObject(done ? done : h, 1);
    closeOwn(done);
    const LONG result = state;
    if (status < 0) {  // refused at once (the end of the file): the game is told by the answer alone
        if (result != kPending) *iosb = mine;
        closeOwn(port);
        return status;
    }
    if (result >= 0) applyPatches(f, buf, off, mine.Information);
    if (again) return g_read(h, ev, apc, ctx, iosb, again, n, at, key);
    iosb->Information = mine.Information;
    InterlockedExchange(&iosb->Status, result);  // after the rest: the game may be watching it
    if (port) g_postPort(port, portKey, ctx, result, mine.Information);
    closeOwn(port);
    if (apc) g_queueApc(GetCurrentThread(), apc, ctx, iosb, nullptr);
    if (ev) SetEvent(ev);
    return sync ? result : kPending;
}

using ReOpen = HANDLE(WINAPI*)(HANDLE, DWORD, DWORD, DWORD);
ReOpen g_reopen = nullptr;

// Handles of rebuilt files, for the read log: reads on them are logged (offset, length), so which
// entries of a rebuilt archive the game read can be told afterwards (vicerpf ls -l gives the offsets).
// room for larp's DirectStorage, which reopens each rebuilt file for a pool of readers (ReOpenFile)
const int kMaxHandles = 256;
std::atomic<HANDLE> g_handles[kMaxHandles];
const wchar_t* g_handleMod[kMaxHandles];
std::atomic<int> g_nHandles{0};
std::atomic<int> g_reads{0};

void remember(HANDLE h, const wchar_t* mod) {
    if (!mod || h == INVALID_HANDLE_VALUE) return;
    std::lock_guard<std::mutex> lock(g_lock);
    int count = g_nHandles.load();
    for (int i = 0; i < count; i++) {
        HANDLE empty = nullptr;
        if (g_handleMod[i] == mod && g_handles[i].compare_exchange_strong(empty, h)) return;
    }
    if (count >= kMaxHandles) return;
    g_handleMod[count] = mod;
    g_handles[count].store(h);
    g_nHandles.store(count + 1);
}

LONG NTAPI hkRead(HANDLE h, HANDLE ev, void* apc, void* ctx, void* iosb, PVOID buf, ULONG n, PLARGE_INTEGER at, PULONG key) {
    int count = g_nHandles.load();
    for (int i = 0; i < count; i++) {
        if (g_handles[i].load() != h) continue;
        if (g_reads.fetch_add(1) < 200000) logf(L"read %s 0x%llX +0x%lX", g_handleMod[i], readOffset(h, at), n);
        break;
    }
    const PatchHandle* known = findPatchHandle(h);
    PatchedFile* f = known ? known->file.load() : nullptr;
    if (!f || !iosb || !buf) return g_read(h, ev, apc, ctx, iosb, buf, n, at, key);
    std::unique_lock<std::mutex> position;
    const bool atPosition = !at || at->QuadPart < 0;
    if (atPosition) position = holdPosition(h);
    const uint64_t off = readOffset(h, at);
    LARGE_INTEGER from{};
    from.QuadPart = static_cast<LONGLONG>(off);
    if (atPosition && isSync(h)) at = &from;  // read where we looked for patches, also when the game moves the position meanwhile
    if (!f->touched(off, n)) return g_read(h, ev, apc, ctx, iosb, buf, n, at, key);
    if (patchedFileOf(h) != f) {
        forgetPatched(h);
        return g_read(h, ev, apc, ctx, iosb, buf, n, at, key);
    }
    return patchedRead(*f, off, h, ev, apc, ctx, static_cast<IO_STATUS_BLOCK*>(iosb), buf, n, at, key);
}

// A handle reopened from one of a rebuilt file's (ReOpenFile: larp's DirectStorage gives each read a handle of its
// own this way) is that file's too, so its reads are logged. One of a patched file's is patched too, unless it is for writing.
HANDLE WINAPI hkReOpen(HANDLE orig, DWORD access, DWORD share, DWORD flags) {
    HANDLE h = g_reopen(orig, access, share, flags);
    if (h != INVALID_HANDLE_VALUE && h) {
        // the file itself is asked: ORIG may be one we don't follow, as it can't read
        if (g_patching.load() && !(access & (GENERIC_WRITE | GENERIC_ALL))) rememberPatched(h, patchedFileOf(h));
        int count = g_nHandles.load();
        for (int i = 0; i < count; i++) {
            if (g_handles[i].load() == orig) {
                remember(h, g_handleMod[i]);
                break;
            }
        }
    }
    return h;
}

// a closed handle's value is reused for other files: forget it
BOOL WINAPI hkClose(HANDLE h) {
    int count = g_nHandles.load();
    for (int i = 0; i < count; i++) {
        HANDLE cur = h;
        g_handles[i].compare_exchange_strong(cur, nullptr);
    }
    return g_close(h);
}

// NtClose: CloseHandle ends in it, and a layer may call it itself.
LONG NTAPI hkNtClose(HANDLE h) {
    forgetPatched(h);
    return g_ntClose(h);
}

// A rebuilt file listed at load that does not open now (removed or locked since, by an uninstall or a
// rebuild while the game runs): the game gets its own file, and the log says so.
bool fallBack(HANDLE h, const wchar_t* mod, const wchar_t* path) {
    if (!mod || h != INVALID_HANDLE_VALUE) return false;
    logf(L"  %s did not open (error %lu): the game's own %s is opened", mod, GetLastError(), path);
    return true;
}

// Whether H, which the layer opened, is another file than the rebuilt one at MOD: one that turns every path into one in its game
// folder gives the game's own. Windows is asked about both, and when it can't say, H counts as the rebuilt file.
bool isAnother(HANDLE h, const wchar_t* mod) {
    const DWORD before = GetLastError();
    std::call_once(g_realOnce, findReal);
    BY_HANDLE_FILE_INFORMATION theirs{}, ours{};
    bool another = false;
    if (!g_noLayer && g_realCreateW && GetFileInformationByHandle(h, &theirs)) {
        HANDLE m = g_realCreateW(mod, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (m != INVALID_HANDLE_VALUE) {
            another = GetFileInformationByHandle(m, &ours) && (ours.dwVolumeSerialNumber != theirs.dwVolumeSerialNumber ||
                                                               ours.nFileIndexHigh != theirs.nFileIndexHigh || ours.nFileIndexLow != theirs.nFileIndexLow);
            CloseHandle(m);
        }
    }
    SetLastError(before);
    return another;
}

// A layer's own CreateFileW may take no path but the game's (G:\...), and then a rebuilt file that is there doesn't open
// through it. The file's own path goes first, as the layers' DirectStorage expects. Then the game's: the layer turns it
// into one in its game folder and opens that through Windows, and where that is hooked (hkWindowsCreateW) it gets the
// rebuilt file, with a handle the layer knows. A layer may also look at that one and give another, so its handle is
// checked (isAnother). Then Windows' own function, as for a mods folder on drive G:. The game's
// own file is the last one. LAYER opens the game's path through the layer, WINDOWS the rebuilt file through Windows. WRONG:
// the layer did open something for the rebuilt file's path, but another file (isAnother).
thread_local const wchar_t* t_sentOn = nullptr;  // the rebuilt file hkWindowsCreateW opened last on this thread

template <class Layer, class Windows>
HANDLE openAnotherWay(const wchar_t* mod, const wchar_t* path, bool wrong, Layer layer, Windows windows) {
    const DWORD error = wrong ? ERROR_FILE_NOT_FOUND : GetLastError();
    wchar_t why[64] = L"the layer opens another file by that path";
    if (!wrong) swprintf(why, 64, L"the layer doesn't open it by that path (error %lu)", error);
    HANDLE stock = INVALID_HANDLE_VALUE;
    DWORD stockError = error;
    bool asked = false;
    auto ask = [&] {
        asked = true;
        t_sentOn = nullptr;
        SetLastError(0);
        stock = layer();
        stockError = GetLastError();
    };
    if (isThere(mod, true)) {
        if (g_windowsCreateW) {
            ask();
            if (stock != INVALID_HANDLE_VALUE && t_sentOn == mod && !isAnother(stock, mod)) {
                logf(L"  %s, so it was asked for %s and opened the rebuilt file", why, path);
                SetLastError(stockError);
                return stock;
            }
        }
        std::call_once(g_realOnce, findReal);
        HANDLE h = windows();
        const DWORD opened = GetLastError();
        if (h != INVALID_HANDLE_VALUE) {
            logf(L"  %s, so it is opened through Windows' own function", why);
            if (stock != INVALID_HANDLE_VALUE) CloseHandle(stock);
            remember(h, mod);
            SetLastError(opened);
            return h;
        }
    }
    SetLastError(error);
    fallBack(INVALID_HANDLE_VALUE, mod, path);
    if (!asked) ask();
    SetLastError(stockError);
    return stock;
}

// Which folder the layer opens the game's files from. The .exe doesn't always say: larp-more-better 0.9.1 runs the title
// from the layer's own folder and opens the archives from another one. So the layer is asked: common.rpf and appdata0.rpf,
// which every copy of the game has, are opened as G:\ paths through its own CreateFileW, and the paths that reach Windows'
// CreateFileW from there are looked at. Both have to give the same folder. If they don't, no folder is taken.
thread_local std::wstring* t_asked = nullptr;  // set while this thread asks: where the last file that opened was
std::atomic<int> g_askState{0};                // 0 not asked, 1 asking, 2 known or given up
std::atomic<int> g_askTries{0};
std::atomic<int> g_askSlow{0};  // opens that waited for the answer in vain: after three none waits again
HANDLE g_askDone = nullptr;
bool g_exeFolderOnly = false;  // g_gameDir is only where this process's own executable is
std::wstring g_exeFolder;      // that folder with its drive (g_gameDir is its key)

// A loose file under the game's mounts, or a streamed one, is opened by its own path in the mods folder (looseDevice). A layer
// that takes the game's paths only refuses that, and VODKA looks for one on a real drive G: in the game folder. There is no
// other path to ask it for, so Windows' own function opens it. Whether PATH, which the layer didn't open, is such a file:
bool isLoose(const wchar_t* path) {
    static const std::wstring root = normParts(g_looseRoot.c_str()) + kSep;
    return path && !g_noLayer && g_index.load() && normParts(path).compare(0, root.size(), root) == 0;
}

// WINDOWS opens it through Windows. The layer's error stays when that fails too.
template <class Windows>
HANDLE openLoose(const wchar_t* path, DWORD access, Windows windows) {
    static std::atomic<int> said{0};
    const DWORD error = GetLastError();
    if ((access & (GENERIC_WRITE | GENERIC_ALL)) || !isLoose(path)) return SetLastError(error), INVALID_HANDLE_VALUE;
    std::call_once(g_realOnce, findReal);
    HANDLE h = windows();
    if (h == INVALID_HANDLE_VALUE) return SetLastError(error), h;
    const DWORD opened = GetLastError();
    if (said.fetch_add(1) < 400) logf(L"open %s\n  the layer doesn't open it by that path (error %lu), so it is opened through Windows' own function", path, error);
    SetLastError(opened);
    return h;
}

std::wstring layerFolderOf(const std::wstring& file) {
    std::wstring at;
    t_asked = &at;
    HANDLE h = g_createW((L"G:" + file).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    t_asked = nullptr;
    if (h == INVALID_HANDLE_VALUE) return L"";
    CloseHandle(h);
    const std::wstring p = normParts(at.c_str());
    return p.size() > file.size() && endsWith(p, file.c_str()) ? p.substr(0, p.size() - file.size()) : L"";
}

void askLayer() {
    int idle = 0;
    if (g_layerDir.load() || g_noLayer || !g_createW || !g_windowsCreateW || !g_askState.compare_exchange_strong(idle, 1)) return;
    if (g_askDone) ResetEvent(g_askDone);
    const std::wstring a = layerFolderOf(L"\\common.rpf"), b = layerFolderOf(L"\\appdata0.rpf");
    const bool known = !a.empty() && a == b, last = g_askTries.fetch_add(1) >= 2;
    if (known) {
        g_layerDir.store(new std::wstring(a));  // kept until the process ends: other threads read it
        logf(L"the layer opens the game's files from %s", a.c_str());
    } else if (last) {
        logf(L"the folder the layer opens the game's files from can't be told (common.rpf: %s, appdata0.rpf: %s): %s", a.empty() ? L"not seen" : a.c_str(),
             b.empty() ? L"not seen" : b.c_str(), g_exeFolderOnly ? L"what it opens straight through Windows is left alone" : L"the .exe's folder is used");
    }
    g_askState.store(known || last ? 2 : 0);
    if (g_askDone) SetEvent(g_askDone);
}

DWORD WINAPI askThread(void*) {
    askLayer();
    return 0;
}

// For an open that comes straight through Windows before the folder is known. The layer may be holding a lock of its own
// around it, so another thread asks and this one waits two seconds at most.
void waitForLayer() {
    if (g_layerDir.load() || g_noLayer || g_askState.load() == 2 || g_askSlow.load() >= 3 || !g_askDone) return;
    HANDLE t = CreateThread(nullptr, 0, askThread, nullptr, 0, nullptr);
    if (!t) return;
    HANDLE both[] = {t, g_askDone};
    if (WaitForMultipleObjects(2, both, TRUE, 2000) == WAIT_TIMEOUT && g_askSlow.fetch_add(1) == 0)
        logf(L"the layer didn't say in two seconds which folder it opens the game's files from");
    CloseHandle(t);
}

// VODKA Continued's Native runs the title as this process's own executable from a cache folder, as larp-more-better 0.9.1
// does, but the title's CreateFileW is Windows' own there and it opens the archives by their full paths. No layer can be
// asked then, so the folder is taken from the first appdata0.rpf or common.rpf that is opened: one that has both of them, as
// every copy of the game does, and isn't in the mods folder. When the .exe's own folder has both, that one stays (hookFiles).
bool holdsGame(const std::wstring& folder) {
    return isThere((folder + L"\\appdata0.rpf").c_str()) && isThere((folder + L"\\common.rpf").c_str());
}

void learnFolder(const wchar_t* path) {
    if (!g_opensDirect.load() || g_layerDir.load() || !path) return;
    const size_t skip = wcsncmp(path, L"\\\\?\\", 4) == 0 ? 4 : 0;
    if (!path[skip] || path[skip + 1] != L':') return;
    const std::wstring p = normParts(path), mods = normParts(g_dir.c_str()) + kSep;
    if (p.compare(0, mods.size(), mods) == 0) return;
    for (const wchar_t* name : {L"\\appdata0.rpf", L"\\common.rpf"}) {
        const size_t n = wcslen(name);
        if (p.size() <= n || !endsWith(p, name)) continue;
        const std::wstring full = path, folder = full.substr(0, full.find_last_of(L"\\/"));
        if (!holdsGame(folder)) return;
        auto* dir = new std::wstring(p.substr(0, p.size() - n));  // kept until the process ends: other threads read it
        const std::wstring* none = nullptr;
        if (g_layerDir.compare_exchange_strong(none, dir)) logf(L"the game opens its files from %s", folder.c_str());
        else delete dir;
        return;
    }
}

HANDLE WINAPI hkCreateW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl) {
    TitleOpen inside;
    learnFolder(path);
    if (path && (path[0] == L'G' || path[0] == L'g') && path[1] == L':') askLayer();  // the layer is ready once the title opens its files
    const wchar_t* mod = modFor(path, access);
    // rebuilt archives are shared for writing: vicerpf mod live writes same-size edits into them
    DWORD modShare = mod ? share | FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : share;
    const wchar_t* onG = onDriveG(mod);
    HANDLE h = onG && g_realCreateW ? g_realCreateW(onG, access, modShare, sa, disp, flags, tmpl)
                                    : g_createW(mod ? mod : path, access, modShare, sa, disp, flags, tmpl);
    const bool wrong = mod && !onG && h != INVALID_HANDLE_VALUE && isAnother(h, mod);
    if (wrong) CloseHandle(h);
    if (mod && (wrong || h == INVALID_HANDLE_VALUE))
        return openAnotherWay(mod, path, wrong, [&] { return g_createW(path, access, share, sa, disp, flags, tmpl); },
                              [&] {  // onDriveG again: the layer may have come through here since, and the text onG points to is then gone
                                  const wchar_t* at = onDriveG(mod);
                                  return g_realCreateW ? g_realCreateW(at ? at : mod, access, modShare, sa, disp, flags, tmpl) : INVALID_HANDLE_VALUE;
                              });
    if (!mod && h == INVALID_HANDLE_VALUE)
        h = openLoose(path, access, [&] {
            const wchar_t* at = onDriveG(path);
            return g_realCreateW ? g_realCreateW(at ? at : path, access, share, sa, disp, flags, tmpl) : INVALID_HANDLE_VALUE;
        });
    remember(h, mod);
    if (!mod) rememberPatched(h, patchedFor(path, access));
    return h;
}

// larp-more-better's DirectStorage opens the archives itself, through Windows' own CreateFileW and not the one the title
// imports. With the title's hook alone it read the original archive at the rebuilt one's offsets. So where the title is
// there before the mods are loaded, Windows' CreateFileW is hooked too: a layer that maps the title first (larp-more-better
// 0.8.1), or the title as this process's own executable (0.9.1, whose larp_runtime.dll does the opening). Every CreateFileW
// in the process ends there, the title's and this loader's own as well, so only the ones sent to a rebuilt file are logged.
// A patched file's handle is followed from here too. The whole path below the game folder counts here as well: a file of
// the same name elsewhere, in a pack or in another copy of the game, is opened itself.
bool g_titleFirst = false;

// The rebuilt file `path` ends like (its path below the game folder), whatever folder it is in, or an empty text. A mod's
// own file, opened by the title's hook, gives none.
std::wstring endsLike(const wchar_t* path) {
    const std::wstring p = normParts(path);
    if (!endsWith(p, L".rpf") && !endsWith(p, L".ttpf")) return L"";
    for (const wchar_t* ours : {L"rpf", L"loose"}) {
        const std::wstring mods = normParts((g_dir + kSep + ours).c_str()) + kSep;
        if (p.compare(0, mods.size(), mods) == 0) return L"";
    }
    for (auto& m : g_mods) {
        if (endsWith(p, m.first.c_str())) return m.first;
    }
    if (const LooseIndex* idx = g_index.load()) {
        for (auto& m : idx->whole) {
            if (endsWith(p, m.first.c_str())) return m.first;
        }
    }
    return L"";
}

// The rebuilt file for an open straight through Windows, or null. A path that ends like one but isn't below the game
// folder is said to be left alone (the first 20): a game folder that was taken wrong shows in the log this way.
const wchar_t* windowsMod(const wchar_t* path) {
    static std::atomic<int> said{0};
    const std::wstring like = endsLike(path);
    if (like.empty()) return nullptr;
    waitForLayer();
    const bool guess = g_exeFolderOnly && !g_layerDir.load();  // the .exe's folder alone doesn't say which one is the game's
    const wchar_t* mod = listedMod(guess ? normParts(path) : belowGame(path));
    if (!mod && said.fetch_add(1) < 20) logf(L"open (Windows) %s: left alone, it is not %s of the game folder", path, like.c_str());
    return mod;
}

HANDLE WINAPI hkWindowsCreateW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl) {
    if (std::wstring* asked = t_asked) {  // the layer's answer to askLayer
        HANDLE h = g_windowsCreateW(path, access, share, sa, disp, flags, tmpl);
        if (path && h != INVALID_HANDLE_VALUE) *asked = path;
        return h;
    }
    learnFolder(path);
    const wchar_t* mod = path && !(access & (GENERIC_WRITE | GENERIC_ALL)) ? windowsMod(path) : nullptr;
    if (!mod) {
        PatchedFile* patched = patchedFor(path, access);
        HANDLE stock = g_windowsCreateW(path, access, share, sa, disp, flags, tmpl);
        rememberPatched(stock, patched);
        return stock;
    }
    logf(L"open (Windows) %s\n  -> %s", path, mod);
    HANDLE h = g_windowsCreateW(mod, access, share | FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, sa, disp, flags, tmpl);
    if (fallBack(h, mod, path)) return g_windowsCreateW(path, access, share, sa, disp, flags, tmpl);
    t_sentOn = mod;
    remember(h, mod);
    return h;
}

// The same for Windows' CreateFile2, which doesn't go through CreateFileW: a layer's DirectStorage may open with that one.
HANDLE WINAPI hkWindowsCreate2(LPCWSTR path, DWORD access, DWORD share, DWORD disp, void* params) {
    if (std::wstring* asked = t_asked) {
        HANDLE h = g_windowsCreate2(path, access, share, disp, params);
        if (path && h != INVALID_HANDLE_VALUE) *asked = path;
        return h;
    }
    learnFolder(path);
    const wchar_t* mod = path && !(access & (GENERIC_WRITE | GENERIC_ALL)) ? windowsMod(path) : nullptr;
    if (!mod) {
        PatchedFile* patched = patchedFor(path, access);
        HANDLE stock = g_windowsCreate2(path, access, share, disp, params);
        rememberPatched(stock, patched);
        return stock;
    }
    logf(L"open (Windows) %s\n  -> %s", path, mod);
    HANDLE h = g_windowsCreate2(mod, access, share | FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, disp, params);
    if (fallBack(h, mod, path)) return g_windowsCreate2(path, access, share, disp, params);
    t_sentOn = mod;
    remember(h, mod);
    return h;
}

// VICERPF_MODS_WINDOWS is for a launcher that loads the mods before it maps the title and opens the archives itself, straight
// through Windows. Windows' functions aren't hooked there, so it reads the game's own archive at the rebuilt one's offsets.
// =on hooks them as where the title is there first. =log changes no open and names each file of the game's that was opened
// that way although a mod has one for it, and the module that opened it. Without it nothing is hooked there, as before.
enum class WindowsOpens { asBefore, log, on };

WindowsOpens windowsOpens() {
    wchar_t env[8] = {};
    const DWORD n = GetEnvironmentVariableW(L"VICERPF_MODS_WINDOWS", env, 8);
    if (!n) return WindowsOpens::asBefore;
    const std::wstring is = n < 8 ? lower(env) : L"...";
    if (is != L"log" && is != L"on") logf(L"VICERPF_MODS_WINDOWS=%s: not log or on, so it is left out", is.c_str());
    else if (g_titleFirst) logf(L"VICERPF_MODS_WINDOWS=%s: not needed, the title was there before the mods", is.c_str());
    else {
        logf(L"VICERPF_MODS_WINDOWS=%s: opens straight through Windows are %s", is.c_str(), is == L"on" ? L"sent to the rebuilt files" : L"logged and left alone");
        return is == L"on" ? WindowsOpens::on : WindowsOpens::log;
    }
    return WindowsOpens::asBefore;
}

CreateW g_seenCreateW = nullptr;  // the originals under the hooks that only log
Create2 g_seenCreate2 = nullptr;

// The file name of the module CODE is in. Asked of the memory and not of the Windows loader, whose lock this thread may not take here.
std::wstring moduleOf(void* code) {
    wchar_t name[MAX_PATH] = {};
    const DWORD n = GetMappedFileNameW(GetCurrentProcess(), code, name, MAX_PATH);
    const std::wstring full(name, n < MAX_PATH ? n : 0);
    return full.empty() ? L"code without a file" : full.substr(full.find_last_of(kSep) + 1);
}

// Logs an open straight through Windows that gave the launcher a file of the game's own, or of another folder, that a mod has
// one for: the first open of each path, 50 at most. One of the title's own is known already (t_titleOpen).
void seenOpen(const wchar_t* path, DWORD access, HANDLE h, void* caller) {
    static std::mutex lock;
    static std::set<std::wstring> said;
    if (t_titleOpen || !path || h == INVALID_HANDLE_VALUE || !(access & (GENERIC_READ | FILE_READ_DATA)) || (access & (GENERIC_WRITE | GENERIC_ALL))) return;
    const DWORD before = GetLastError();
    const std::wstring like = endsLike(path);
    const bool game = listedMod(belowGame(path)) || patchedFor(path, access);
    bool first = false;
    if (game || !like.empty()) {
        std::lock_guard<std::mutex> hold(lock);
        first = said.size() < 50 && said.insert(normParts(path)).second;
    }
    if (first && game) logf(L"open (Windows) %s by %s: the game's own file, and a mod has one for it", path, moduleOf(caller).c_str());
    else if (first) logf(L"open (Windows) %s by %s: ends like %s but isn't below the game folder", path, moduleOf(caller).c_str(), like.c_str());
    SetLastError(before);
}

HANDLE WINAPI hkSeenCreateW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl) {
    HANDLE h = g_seenCreateW(path, access, share, sa, disp, flags, tmpl);
    seenOpen(path, access, h, _ReturnAddress());
    return h;
}

HANDLE WINAPI hkSeenCreate2(LPCWSTR path, DWORD access, DWORD share, DWORD disp, void* params) {
    HANDLE h = g_seenCreate2(path, access, share, disp, params);
    seenOpen(path, access, h, _ReturnAddress());
    return h;
}

HANDLE WINAPI hkCreate2(LPCWSTR path, DWORD access, DWORD share, DWORD disp, void* params) {
    TitleOpen inside;
    learnFolder(path);
    const wchar_t* mod = modFor(path, access);
    DWORD modShare = mod ? share | FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : share;
    const wchar_t* onG = onDriveG(mod);
    HANDLE h = onG && g_realCreate2 ? g_realCreate2(onG, access, modShare, disp, params) : g_create2(mod ? mod : path, access, modShare, disp, params);
    const bool wrong = mod && !onG && h != INVALID_HANDLE_VALUE && isAnother(h, mod);
    if (wrong) CloseHandle(h);
    if (mod && (wrong || h == INVALID_HANDLE_VALUE))
        return openAnotherWay(mod, path, wrong, [&] { return g_create2(path, access, share, disp, params); },
                              [&] {  // as in hkCreateW
                                  const wchar_t* at = onDriveG(mod);
                                  return g_realCreate2 ? g_realCreate2(at ? at : mod, access, modShare, disp, params) : INVALID_HANDLE_VALUE;
                              });
    if (!mod && h == INVALID_HANDLE_VALUE)
        h = openLoose(path, access, [&] {
            const wchar_t* at = onDriveG(path);
            return g_realCreate2 ? g_realCreate2(at ? at : path, access, share, disp, params) : INVALID_HANDLE_VALUE;
        });
    remember(h, mod);
    if (!mod) rememberPatched(h, patchedFor(path, access));
    return h;
}

// The game asks for an archive's attributes before it opens it, and gives up on one that isn't there. So a file only
// the mods folder has needs an answer here too, and a rebuilt one gives its own size and times. Windows' own functions
// are asked about the rebuilt file: larp's and VODKA's send G:\ to the game folder. A rebuilt file that is gone by now
// gets the answer for the game's own path, as an open of it does. No open is logged for these calls, and the caller sees
// the last error that the call it made leaves.
using AttributesW = DWORD(WINAPI*)(LPCWSTR);
using AttributesExW = BOOL(WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
AttributesW g_attributesW = nullptr, g_realAttributesW = nullptr;
AttributesExW g_attributesExW = nullptr, g_realAttributesExW = nullptr;

// The path to ask Windows about for `path`'s rebuilt file, or null.
const wchar_t* attributesPath(const wchar_t* path) {
    learnFolder(path);
    const wchar_t* mod = path ? listedMod(belowGame(path)) : nullptr;
    const wchar_t* onG = onDriveG(mod);
    return onG ? onG : mod;
}

// Whether `path` itself is there, by Windows' answer and not the loader's. OURS: it is one in the mods
// folder, so Windows' own function is asked (a layer's may take the game's paths only).
bool isThere(const wchar_t* path, bool ours) {
    const DWORD before = GetLastError();
    const AttributesW ask = ours && g_realAttributesW ? g_realAttributesW : g_attributesW ? g_attributesW : g_realAttributesW;
    const bool there = ask && ask(path) != INVALID_FILE_ATTRIBUTES;
    SetLastError(before);
    return there;
}

DWORD WINAPI hkAttributesW(LPCWSTR path) {
    const DWORD before = GetLastError();
    const wchar_t* mod = attributesPath(path);
    DWORD attributes = mod && g_realAttributesW ? g_realAttributesW(mod) : INVALID_FILE_ATTRIBUTES;
    SetLastError(before);
    if (attributes != INVALID_FILE_ATTRIBUTES) return attributes;
    attributes = g_attributesW(path);
    if (attributes != INVALID_FILE_ATTRIBUTES || !g_realAttributesW) return attributes;
    const DWORD error = GetLastError();  // the layer's answer stays, unless it is a loose file that is there (openLoose)
    if (isLoose(path)) {
        const wchar_t* onG = onDriveG(path);
        attributes = g_realAttributesW(onG ? onG : path);
    }
    SetLastError(attributes != INVALID_FILE_ATTRIBUTES ? before : error);
    return attributes;
}

BOOL WINAPI hkAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID info) {
    const DWORD before = GetLastError();
    const wchar_t* mod = attributesPath(path);
    BOOL found = mod && g_realAttributesExW ? g_realAttributesExW(mod, level, info) : FALSE;
    SetLastError(before);
    if (found) return found;
    found = g_attributesExW(path, level, info);
    if (found || !g_realAttributesExW) return found;
    const DWORD error = GetLastError();  // as in hkAttributesW
    if (isLoose(path)) {
        const wchar_t* onG = onDriveG(path);
        found = g_realAttributesExW(onG ? onG : path, level, info);
    }
    SetLastError(found ? before : error);
    return found;
}

const uint8_t* rvaPtr(const uint8_t* hdr, size_t fileSize, DWORD rva, bool asFile) {
    if (!asFile) return hdr + rva;
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(hdr);
    if (fileSize < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(hdr + dos->e_lfanew);
    if (rva < nt->OptionalHeader.SizeOfHeaders) return rva < fileSize ? hdr + rva : nullptr;
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        DWORD va = sec[i].VirtualAddress;
        DWORD span = (std::max)(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData);
        if (rva >= va && rva < va + span) {
            DWORD off = rva - va;
            if (off >= sec[i].SizeOfRawData) return nullptr;
            size_t fileOff = static_cast<size_t>(sec[i].PointerToRawData) + off;
            return fileOff < fileSize ? hdr + fileOff : nullptr;
        }
    }
    return nullptr;
}

// The RVA of the import table slot for `name` in the image at `hdr`, or 0.
DWORD importSlot(const uint8_t* hdr, size_t fileSize, bool asFile, const char* name) {
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(hdr);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(hdr + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    auto d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(rvaPtr(hdr, fileSize, dir.VirtualAddress, asFile));
    if (!d) return 0;
    for (; d->Name; d++) {
        DWORD first = d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk;
        auto names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(rvaPtr(hdr, fileSize, first, asFile));
        if (!names) continue;
        for (DWORD i = 0; names[i].u1.AddressOfData; i++) {
            if (IMAGE_SNAP_BY_ORDINAL64(names[i].u1.Ordinal)) continue;
            auto by = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(rvaPtr(hdr, fileSize, static_cast<DWORD>(names[i].u1.AddressOfData), asFile));
            if (by && strcmp(reinterpret_cast<const char*>(by->Name), name) == 0) return d->FirstThunk + i * 8;
        }
    }
    return 0;
}

// Where the title's entry point and import slots are. VIctory maps a copy of the title with neither in
// its header (so mapping it runs nothing) and fills the slots itself; they are read from the original
// executable, the .exe on VIctory's command line. Without one (a plain image), from the image itself.
std::wstring g_gameFolder;  // the game folder itself, as the command line gives it (g_gameDir is its key)
DWORD g_entryRva = 0, g_slotW = 0, g_slot2 = 0, g_slotAttr = 0, g_slotAttrEx = 0, g_sigRva = 0;

const uint8_t kSigCheck[] = {0x8A, 0x42, 0x08, 0xA8, 0x01, 0x0F, 0x94, 0xC2, 0xE9};

const uint16_t X = 0x100;  // any byte, in the patterns below

bool matches(const uint8_t* p, const uint16_t* pat, size_t n) {
    for (size_t k = 0; k < n; k++)
        if (pat[k] <= 0xFF && p[k] != pat[k]) return false;
    return true;
}

// The RVAs of every match of `pat` in the executable sections of the image mapped at `hdr`.
std::vector<DWORD> findMasked(const uint8_t* hdr, const uint16_t* pat, size_t n) {
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(hdr + reinterpret_cast<const IMAGE_DOS_HEADER*>(hdr)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    std::vector<DWORD> out;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        DWORD len = (std::min)(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData);
        const uint8_t* p = hdr + sec[i].VirtualAddress;
        for (DWORD j = 0; j + n <= len; j++)
            if (p[j] == pat[0] && matches(p + j, pat, n)) out.push_back(sec[i].VirtualAddress + j);
    }
    return out;
}

// The address a rip-relative operand at `at` (its rel32 ending at `end`) points to.
uint8_t* ripTarget(uint8_t* at, size_t end) {
    int32_t rel;
    memcpy(&rel, at + end - 4, 4);
    return at + end + rel;
}

// The RVA of the only match of `pat` in the executable sections of the image mapped at `hdr`, or 0.
DWORD findCode(const uint8_t* hdr, const uint8_t* pat, size_t n) {
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(hdr + reinterpret_cast<const IMAGE_DOS_HEADER*>(hdr)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    DWORD found = 0, hits = 0;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        DWORD len = (std::min)(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData);
        const uint8_t* p = hdr + sec[i].VirtualAddress;
        for (DWORD j = 0; j + n <= len; j++)
            if (p[j] == pat[0] && memcmp(p + j, pat, n) == 0) { found = sec[i].VirtualAddress + j; hits++; }
    }
    return hits == 1 ? found : 0;
}

// The process's own command line, from its PEB: VIctory answers GetCommandLineW with the title's.
std::wstring processCommandLine() {
    auto peb = reinterpret_cast<PEB*>(NtCurrentTeb()->ProcessEnvironmentBlock);
    if (!peb || !peb->ProcessParameters) return GetCommandLineW();
    const UNICODE_STRING& s = peb->ProcessParameters->CommandLine;
    return std::wstring(s.Buffer, s.Length / sizeof(wchar_t));
}

// The command line's arguments: split on spaces outside double quotes, quotes dropped. Enough for paths
// (shell32's CommandLineToArgvW returns nothing when called during a DLL load notification).
std::vector<std::wstring> splitArgs(const std::wstring& line) {
    std::vector<std::wstring> out;
    std::wstring cur;
    bool quoted = false, any = false;
    for (wchar_t c : line) {
        if (c == L'"') { quoted = !quoted; any = true; }
        else if ((c == L' ' || c == L'\t') && !quoted) {
            if (any || !cur.empty()) out.push_back(cur);
            cur.clear();
            any = false;
        } else cur += c;
    }
    if (any || !cur.empty()) out.push_back(cur);
    return out;
}

// The NT headers of the image at `hdr` (a file of `fileSize` bytes when `asFile`), with the entry point and the
// import slots of the file functions read from them; null when they don't hold (no MZ or PE signature, a 64-bit
// header past the file's end) or reading faults (a cut-off or damaged .exe, inside the DLL notification, before the
// title starts). The guard follows VicePeds' patch to the loader (MIT, see THIRD_PARTY_NOTICES.md).
const IMAGE_NT_HEADERS64* scanLayoutBody(const uint8_t* hdr, size_t fileSize, bool asFile) {
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(hdr);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return nullptr;
    if (asFile && static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > fileSize) return nullptr;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(hdr + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
    g_entryRva = nt->OptionalHeader.AddressOfEntryPoint;
    g_slotW = importSlot(hdr, fileSize, asFile, "CreateFileW");
    g_slot2 = importSlot(hdr, fileSize, asFile, "CreateFile2");
    g_slotAttr = importSlot(hdr, fileSize, asFile, "GetFileAttributesW");
    g_slotAttrEx = importSlot(hdr, fileSize, asFile, "GetFileAttributesExW");
    return nt;
}

const IMAGE_NT_HEADERS64* scanLayout(const uint8_t* hdr, size_t fileSize, bool asFile) {
#ifdef _MSC_VER
    __try {
        return scanLayoutBody(hdr, fileSize, asFile);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
#else
    return scanLayoutBody(hdr, fileSize, asFile);
#endif
}

void readLayout(const uint8_t* mapped) {
    std::wstring line = processCommandLine();
    logf(L"command line: %s", line.c_str());
    std::vector<std::wstring> args = splitArgs(line);
    const uint8_t* hdr = mapped;
    size_t fileSize = 0;
    bool asFile = false;
    HANDLE hFile = INVALID_HANDLE_VALUE, hMap = nullptr;
    const void* fileView = nullptr;
    // Read the original .exe via a plain MEM_MAPPED data view rather than LoadLibraryExW(LOAD_LIBRARY_AS_IMAGE_RESOURCE),
    // which briefly maps a second MEM_IMAGE view of the title that concurrent VirtualQuery mod scanners (e.g. LarpFPV)
    // can mistake for the live game image right before FreeLibrary unmaps it.
    for (size_t i = 1; i < args.size() && !fileView; i++) {
        const std::wstring& a = args[i];
        if (a.size() > 4 && _wcsicmp(a.c_str() + a.size() - 4, L".exe") == 0 && GetFileAttributesW(a.c_str()) != INVALID_FILE_ATTRIBUTES) {
            wchar_t full[MAX_PATH * 4] = {};
            DWORD n = GetFullPathNameW(a.c_str(), MAX_PATH * 4, full, nullptr);
            std::wstring exePath = (n > 0 && n < MAX_PATH * 4) ? std::wstring(full, n) : a;
            size_t slash = exePath.find_last_of(L"/\x5C");
            if (slash != std::wstring::npos) {
                g_gameDir = normParts(exePath.substr(0, slash).c_str());
                g_gameFolder = exePath.substr(0, slash);
                g_exeFolderOnly = false;
                logf(L"game folder key: %s", g_gameDir.c_str());
            }
            hFile = CreateFileW(a.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            LARGE_INTEGER sz{};
            if (hFile != INVALID_HANDLE_VALUE && GetFileSizeEx(hFile, &sz) && sz.QuadPart > 0x1000) {
                hMap = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
                if (hMap) fileView = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
            }
            logf(L"original executable %s: %s", a.c_str(), fileView ? L"read (MEM_MAPPED)" : L"NOT read");
            if (fileView) {
                hdr = static_cast<const uint8_t*>(fileView);
                fileSize = static_cast<size_t>(sz.QuadPart);
                asFile = true;
            }
        }
    }
    const IMAGE_NT_HEADERS64* nt = scanLayout(hdr, fileSize, asFile);
    if (!nt) {
        // the headers don't hold or reading them faulted: nothing is hooked and the game runs on its own archives
        logf(L"the executable's headers do not read: nothing hooked");
        g_entryRva = g_slotW = g_slot2 = g_slotAttr = g_slotAttrEx = 0;
        if (fileView) UnmapViewOfFile(fileView);
        if (hMap) CloseHandle(hMap);
        if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
        return;
    }
    logf(L"entry RVA 0x%X, CreateFileW slot 0x%X, CreateFile2 slot 0x%X, GetFileAttributesW slot 0x%X, GetFileAttributesExW slot 0x%X",
         g_entryRva, g_slotW, g_slot2, g_slotAttr, g_slotAttrEx);
    g_sigRva = findCode(mapped, kSigCheck, sizeof kSigCheck);
    if (!g_sigRva && asFile) {
        auto sec = IMAGE_FIRST_SECTION(nt);
        DWORD found = 0, hits = 0;
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++) {
            if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            DWORD len = sec[i].SizeOfRawData;
            if (static_cast<size_t>(sec[i].PointerToRawData) + len > fileSize) continue;
            const uint8_t* p = hdr + sec[i].PointerToRawData;
            for (DWORD j = 0; j + sizeof kSigCheck <= len; j++)
                if (p[j] == kSigCheck[0] && memcmp(p + j, kSigCheck, sizeof kSigCheck) == 0) { found = sec[i].VirtualAddress + j; hits++; }
        }
        if (hits == 1) g_sigRva = found;
    }
    logf(L"archive signature switch RVA 0x%X", g_sigRva);
    if (fileView) UnmapViewOfFile(fileView);
    if (hMap) CloseHandle(hMap);
    if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
}

// The archive signature check. Mounting an archive runs `check = !(device->flags & 1)` and, when set,
// fails the open unless chunk 6 verifies; a rebuilt archive keeps the old signature, so it never does.
// The bytes: mov al,[rdx+8]; test al,1; sete dl; jmp <open>. Patching sete dl to xor dl,dl skips the check.
void patchSignatureCheck(uint8_t* base) {
    if (!g_sigRva) {
        logf(L"archive signature switch not found: rebuilt archives will be refused");
        return;
    }
    uint8_t* at = base + g_sigRva;
    static const uint8_t xorDl[3] = {0x30, 0xD2, 0x90};  // xor dl,dl; nop
    if (memcmp(at, kSigCheck, 5) == 0 && memcmp(at + 5, xorDl, 3) == 0) {
        logf(L"archive signature check already off at %p (another patch did it: VICTORY_TITLE_PATCH, or another loader)", at);
        return;
    }
    if (memcmp(at, kSigCheck, sizeof kSigCheck) != 0) {
        logf(L"archive signature switch: unexpected bytes, not patched");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(at + 5, 3, PAGE_EXECUTE_READWRITE, &old)) {
        logf(L"archive signature switch: VirtualProtect failed (%lu)", GetLastError());
        return;
    }
    memcpy(at + 5, xorDl, 3);
    VirtualProtect(at + 5, 3, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at + 5, 3);
    logf(L"archive signature check off at %p", at);
}

template <typename F>
bool hook(void* target, void* detour, F* orig, const wchar_t* what) {
    if (!target) {
        logf(L"%s: not imported", what);
        return false;
    }
    MH_STATUS st = MH_CreateHook(target, detour, reinterpret_cast<void**>(orig));
    if (st == MH_OK) st = MH_EnableHook(target);
    logf(L"%s at %p: %S", what, target, MH_StatusToString(st));
    return st == MH_OK;
}

// rage::fiDevice::GetDevice(path, readOnly), the body its thunk jumps to (all its callers go through the thunk); a
// little way in it returns the local disk device's instance (lea rax,[instance]; test rcx,rcx; jnz).
const uint16_t kGetDevice[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x89, 0xD3, 0x48, 0x89, 0xCE, 0xE8, X, X, X, X, 0x8A, 0x0E,
                               0x48, 0x83, 0xF8, 0x0F, 0xBA, 0x0F, 0x00, 0x00, 0x00, 0x48, 0x0F, 0x42, 0xD0, 0x80, 0xF9, 0x3A};
const uint16_t kLocalLea[] = {0x48, 0x8D, 0x05, X, X, X, X, 0x48, 0x85, 0xC9, 0x0F, 0x85};
// A constructor that stores a vtable and clears the field after it: fiDeviceRelative's is one of four in 1.0.2.1.
const uint16_t kCtor[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0xE8, X, X, X, X, 0x48, 0x8D, 0x05, X, X, X, X, 0x48, 0x89,
                          0x06, 0x48, 0xC7, 0x46, 0x08, 0x00, 0x00, 0x00, 0x00, 0x48, 0x89, 0xF0, 0x48, 0x83, 0xC4, 0x20, 0x5E, 0xC3};
// fiDeviceRelative::FixName(dest, src): name + (src + nameOffset), into 256 bytes.
const uint16_t kFixName[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xCB, 0x4C, 0x89, 0xC1, 0x4C, 0x89, 0xC7,
                             0x48, 0x89, 0xD6, 0xE8, X, X, X, X, 0x4C, 0x8D, 0x35, X, X, X, X, 0x84, 0xC0, 0x74, X, 0x48, 0x85, 0xFF};
const uint8_t kNameAt10[] = {0x48, 0x8D, 0x41, 0x10, 0xC3};  // lea rax,[rcx+0x10]; ret: GetDebugName gives the name

using GetDevice = void* (*)(const char*, bool);
GetDevice g_getDevice = nullptr;
uint8_t* g_fixName = nullptr;
std::vector<void**> g_vtableCandidates;
std::mutex g_vtableLock;
bool g_vtableLogged = false;
std::atomic<int> g_looseHits{0};

bool isRelativeVtableBody(void** vt) {
    auto debugName = static_cast<const uint8_t*>(vt[62]);
    auto attrs = static_cast<const uint8_t*>(vt[45]);
    if (!debugName || !attrs || memcmp(debugName, kNameAt10, sizeof kNameAt10) != 0) return false;
    for (int i = 0; i < 59; i++) {
        if (attrs[i] != 0xE8) continue;
        int32_t rel;
        memcpy(&rel, attrs + i + 1, 4);
        if (attrs + i + 5 + rel == g_fixName) return true;
    }
    return false;
}

// A candidate's slots are read under a guard: a pointer that leads nowhere means "not this one", not a crash.
bool isRelativeVtable(void** vt) {
#ifdef _MSC_VER
    __try {
        return isRelativeVtableBody(vt);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    return isRelativeVtableBody(vt);
#endif
}

// Which candidate is fiDeviceRelative's vtable: GetDebugName (slot 62) gives the name at +0x10, and GetAttributes
// (slot 45, the one GetDevice asks) calls FixName first. Tried when the hooks go in (the game's vtables are filled by
// then), and again on use until found (the stand-in fills its vtable later).
bool relativeReady() {
    if (g_relativeVtable.load()) return true;
    std::lock_guard<std::mutex> lock(g_vtableLock);
    if (g_relativeVtable.load()) return true;
    void** found = nullptr;
    for (void** vt : g_vtableCandidates)
        if (isRelativeVtable(vt)) {
            found = vt;
            break;
        }
    if (found || !g_vtableLogged) logf(L"fiDeviceRelative vtable: %p (%zu candidates)", static_cast<void*>(found), g_vtableCandidates.size());
    g_vtableLogged = true;
    if (!found) return false;
    std::lock_guard<std::mutex> loose(g_looseLock);
    for (auto& m : g_looseMounts) {
        m->dev.vtable = found;
        m->dev.device = g_localDevice;
    }
    g_relativeVtable.store(found);
    return true;
}

// The mod's device for a read of `path` ("common:/data/version.txt"), or null for the game's own.
void* looseDevice(const char* path) {
    size_t colon = 0;
    while (colon < 16 && path[colon] && path[colon] != ':') colon++;
    if (path[colon] != ':' || (path[colon + 1] != '/' && path[colon + 1] != '\\') || path[colon + 2] == '/' || path[colon + 2] == '\\') return nullptr;
    const LooseIndex* idx = g_index.load();
    if (!idx) return nullptr;
    std::string mount(path, colon);
    for (auto& c : mount) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    if (std::find(idx->mounts.begin(), idx->mounts.end(), mount) == idx->mounts.end()) return nullptr;
    auto it = idx->files.find(looseKey(mount, path + colon + 2));
    if (it == idx->files.end()) return nullptr;
    if (!relativeReady()) return nullptr;
    if (g_looseHits.fetch_add(1) < 2000) logf(L"loose %S -> %s", path, it->second->dir.c_str());
    return &it->second->dev;
}

// The device's own name (GetDebugName, slot 62: an archive's name for a packfile), or null.
const char* deviceName(void* d) {
#ifdef _MSC_VER
    __try {
        return reinterpret_cast<const char* (*)(void*)>((*static_cast<void***>(d))[62])(d);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
#else
    return nullptr;
#endif
}

// Each mount the game asks for, the first time, with the device that holds it: which archive common:/ is, so a mod's
// files can be told apart by mount (the first 64).
char g_mountSeen[64][16];
int g_mountCount = 0;
void noteMount(const char* path, void* d) {
    size_t n = 0;
    while (n < 15 && path[n] && path[n] != ':') n++;
    if (path[n] != ':' || n < 2) return;  // no mount, or a drive letter
    std::lock_guard<std::mutex> lock(g_vtableLock);
    for (int i = 0; i < g_mountCount; i++)
        if (strncmp(g_mountSeen[i], path, n) == 0 && !g_mountSeen[i][n]) return;
    if (g_mountCount >= 64) return;
    memcpy(g_mountSeen[g_mountCount], path, n);
    g_mountSeen[g_mountCount++][n] = 0;
    const char* name = deviceName(d);
    logf(L"mount %S: is %S (first asked for %S)", g_mountSeen[g_mountCount - 1], name ? name : "(no name)", path);
}

void* hkGetDevice(const char* path, bool readOnly) {
    if (readOnly && path)
        if (void* d = looseDevice(path)) return d;
    void* d = g_getDevice(path, readOnly);
    if (d && path && g_mountCount < 64) noteMount(path, d);
    return d;
}

// Finds what the loose files need in the title at `base` and hooks GetDevice. Only when the mods folder has a loose
// folder (a rescan can fill it later); each piece that is not found turns them off, and the log says which.
void hookDevices(uint8_t* base) {
    if (!g_index.load()) return;
    auto gd = findMasked(base, kGetDevice, sizeof kGetDevice / 2);
    auto fix = findMasked(base, kFixName, sizeof kFixName / 2);
    auto ctors = findMasked(base, kCtor, sizeof kCtor / 2);
    if (gd.size() == 1) {
        for (DWORD i = 0; i < 0x200 && !g_localDevice; i++)
            if (matches(base + gd[0] + i, kLocalLea, sizeof kLocalLea / 2)) g_localDevice = ripTarget(base + gd[0] + i, 7);
    }
    if (fix.size() == 1) g_fixName = base + fix[0];
    for (DWORD c : ctors) g_vtableCandidates.push_back(reinterpret_cast<void**>(ripTarget(base + c + 13, 7)));
    logf(L"loose files: GetDevice %zu found, local device %p, FixName %zu found, %zu vtable candidates", gd.size(), g_localDevice, fix.size(), ctors.size());
    if (gd.size() != 1 || !g_localDevice || !g_fixName || ctors.empty()) {
        logf(L"loose files under the game's mounts turned off: the game's device functions were not found");
        g_mountsOff = true;
        return;
    }
    relativeReady();
    g_mountsOff = !hook(base + gd[0], reinterpret_cast<void*>(&hkGetDevice), &g_getDevice, L"GetDevice");
}

// ---- streamed assets: loose\<mod>\stream\... (any folders below). The game registers each streamed file of an archive
// with RegisterStreamingFile(out, handle), handle = collection << 16 | entry. A loose file goes into the game's raw
// streamer (collection 0, as the game's own one-file registration does), which gives its type and name hash. An archive's
// file of the same type and hash is registered with the loose file's handle instead (replaced); a loose file no archive
// has is registered (added) when the start-up packs are in, or once its type has gone quiet: see addNew. Read at start.
const uint16_t kRegister[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48, 0x49,
                              0x89, 0xCE, 0x48, 0x8B, 0x0D, X, X, X, X, 0x89, 0xD6, 0xE8, X, X, X, X, 0x48, 0x89, 0xC7, 0x48, 0x8B,
                              0x00, 0x89, 0xF2, 0x48, 0x89, 0xF9, 0xFF, 0x90, 0xC0, 0x02, 0x00, 0x00};
// what comes right after kRegister: the store of the file's type, by a call. Then, by their distance from the function's
// start, its calls of the virtual functions the loader calls too: a title that has other bytes there isn't asked them
const uint16_t kStoreOf[] = {0x89, 0xC1, 0xE8, X, X, X, X, 0x48, 0x85, 0xC0, 0x74};
constexpr size_t kIsResourceAt = 0x49, kStoreWideAt = 0xBE, kStoreFindAt = 0xED;
const uint8_t kIsResourceCall[] = {0xFF, 0x90, 0x08, 0x03, 0x00, 0x00}, kStoreWideCall[] = {0xFF, 0x90, 0xC8, 0x00, 0x00, 0x00},
              kStoreFindCall[] = {0xFF, 0x50, 0x10};
// the one-file registration: GetDevice(path), then the raw streamer (mov rbx, [raw streamer]) for a disk path
const uint16_t kRegisterOne[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x48, 0x89, 0xD7, 0x48, 0x89, 0xD1, 0xB2,
                                 0x01, 0xE8, X, X, X, X, 0x48, 0x85, 0xC0, 0x74, X, 0x48, 0x89, 0xC3, 0x48, 0x8B, 0x00, 0x48, 0x89,
                                 0xD9, 0xFF, 0x90, 0xD0, 0x01, 0x00, 0x00, 0x84, 0xC0, 0x75, 0x07, 0x48, 0x8B, 0x1D};
// session_startup_change_sets: registers the start-up packs and the change sets that come before the cars. No arguments, one
// caller. The cars are read after it returns, and a car whose model isn't registered then is dropped without a message.
const uint16_t kStartupSets[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8, X, X, X, X, 0xE8, X, X, X, X, 0xE8, X, X, X, X,
                                 0x48, 0x8D, 0x0D};
// The step of a session load that asks for the game's permanent type files (.ztyp, data file type 3: the constant at the
// end, the only difference from a function of another type). No arguments, one caller, after the archives are registered.
// The game waits for what is asked here a few steps later.
const uint16_t kPermanentTypes[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x48, 0x01, 0x00, 0x00,
                                    0x48, 0x8B, 0x35, X, X, X, X, 0x48, 0x8D, 0xBC, 0x24, 0xC0, 0x00, 0x00, 0x00, 0x31, 0xD2, 0x45, 0x31, 0xC0,
                                    0x31, 0xDB, 0x48, 0x89, 0xF9, 0xE8, X, X, X, X, 0xC5, 0xF8, 0x57, 0xC0,
                                    0x48, 0xB8, 0x03, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF};
// What the game calls for an archive's .ztyp with the tag DLC_ITYP_REQUEST: (unused, unused, TypeFileTag*). It marks the file
// as one to keep, so its models stay when the file is let go of, and asks for it. The file has to be registered: it writes
// to the file's place without a check. At kTypesFirstAt it reads the first streaming index of the type files.
const uint16_t kTypeTag[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x48, 0x41, 0x8B, 0x50, 0x0C, 0x48, 0x8D, 0x74, 0x24, 0x2C, 0x4C, 0x89, 0xC7,
                             0x48, 0x89, 0xF1, 0xE8, X, X, X, X, 0x8B, 0x36, 0x8B, 0x0D, X, X, X, X, 0x8B, 0x15, X, X, X, X, 0x4C, 0x8D, 0x44, 0x24, 0x28};
constexpr size_t kTypesFirstAt = 31;
constexpr uint64_t kKeepTypes = 0x671EA456BA67AFB2;  // DLC_ITYP_REQUEST
// a collection's virtual functions (fiCollection), by vtable offset
constexpr int kEntryIndex = 0x2A8 / 8, kHash32 = 0x2B0 / 8, kHash64 = 0x2B8 / 8, kFileType = 0x2C0 / 8, kIsResource = 0x308 / 8,
              kCollectionId = 0x3D0 / 8;
// a store's virtual functions, as RegisterStreamingFile calls them: the slot of a key, and whether its keys have 64 bits
constexpr int kStoreFind = 0x10 / 8, kStoreWide = 0xC8 / 8;
// the streaming index of a file the game did not register: its version is not the one the type's store reads (the low
// 4 bits of its two size words), or there is no store for its type
constexpr uint32_t kRefused = 0x0FFFFFFF;
constexpr uint32_t kNoSlot = 0x3FFFFF;  // a store's answer for a name it doesn't have (the low 22 bits)

struct StreamFile {
    std::wstring file;
    std::string path8;
    uint32_t handle = 0, type = 0xFF, hash = 0;
    uint64_t hash64 = 0;  // the 64-bit key of its name: what archives give models (their 32-bit hash is 0 there)
    uint32_t index = kRefused;  // the streaming index the game gave it when it last registered it, kRefused for none
    uint32_t slot = kNoSlot;    // its place in the type's store then: the index is the type's first one plus this
    bool resource = false;  // the game reads it as a resource (RSC8), not as a plain file
    bool ready = false, stock = false, added = false;  // ready: in the raw streamer (handle 0 is a good one) and not refused
    bool kept = false;      // the log has said that it kept its index
};
// When the game last registered a file of each type (GetTickCount64): a loose file with no file of its name in the
// game is added once its type has had none for kQuietMs, so a game file that comes later in the same burst is
// replaced, never doubled. In 1.0.2.1 the models' 163,000 registrations come in one burst at start. hkStartupSets doesn't
// wait for that: the burst is over when the game's function returns.
std::map<uint32_t, ULONGLONG> g_lastOfType;
constexpr ULONGLONG kQuietMs = 2000;
std::vector<StreamFile> g_stream;
using RegisterFn = uint32_t* (*)(uint32_t*, uint32_t);
using CollectionFn = void* (*)(void*, uint32_t);
using StartupFn = uint64_t (*)();
using StoreFn = void* (*)(uint32_t);
struct TypeFileTag { uint64_t tag; uint32_t unused, index; };  // index: the file's streaming index
using PermanentTypesFn = void (*)();
using TypeTagFn = void (*)(void*, void*, const TypeFileTag*);
RegisterFn g_register = nullptr;
StartupFn g_startupSets = nullptr;
CollectionFn g_collection = nullptr;
StoreFn g_storeOf = nullptr;
PermanentTypesFn g_permanentTypes = nullptr;
TypeTagFn g_typeTag = nullptr;
const uint32_t* g_typesFirst = nullptr;  // the first streaming index of the type files (.ztyp)
bool g_asksResource = false;  // the title has the "is this a resource" function where the loader calls it
std::atomic<bool> g_inStartup{false};  // the start-up packs' function is running
void** g_registry = nullptr;
void** g_rawGlobal = nullptr;
uint32_t g_rawId = 0;
std::once_flag g_streamOnce;
std::mutex g_streamLock;

template <typename R, typename... A>
R vcall(void* obj, int slot, A... a) {
    return reinterpret_cast<R (*)(void*, A...)>((*static_cast<void***>(obj))[slot])(obj, a...);
}

// A loose resource as the game reads one (vicerpf's FORMAT.md, "Loose resources"): "RSC8", a version byte other than
// 0, then two size words whose sizes add up to the rest of the file. A file that starts "RSC8" and is not that is
// refused here, so a cut or hand-made header never reaches the streamer. A file without "RSC8" is a plain file.
// Returns why it's refused, or nothing.
std::wstring looseResourceProblem(const std::wstring& file) {
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"it can't be opened";
    uint8_t h[16] = {};
    DWORD got = 0;
    LARGE_INTEGER size{};
    const bool ok = ReadFile(f, h, sizeof(h), &got, nullptr) && GetFileSizeEx(f, &size);
    CloseHandle(f);
    if (!ok) return L"it can't be read";
    if (!size.QuadPart) return L"it is empty";
    if (got < 4 || memcmp(h, "RSC8", 4)) return {};
    if (got < 16 || !h[4]) return L"its RSC8 header is cut short or has version 0";
    uint32_t w0, w1;
    memcpy(&w0, h + 8, 4), memcpy(&w1, h + 12, 4);
    const uint64_t want = 16ull + (w0 & 0x7FFFFFF0u) + (w1 & 0xFFFFFFF0u);
    if (static_cast<uint64_t>(size.QuadPart) != want) {
        wchar_t b[128];
        swprintf(b, 128, L"its RSC8 header says %llu bytes, the file has %lld", want, size.QuadPart);
        return b;
    }
    return {};
}

void findStreamFiles(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + kSep + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            findStreamFiles(dir + kSep + n);
            continue;
        }
        bool taken = false;
        for (auto& s : g_stream) taken = taken || lower(s.file.substr(s.file.find_last_of(kSep) + 1)) == lower(n);
        // the game copies the path into 256 bytes: a longer one loses its extension, and so its type
        const bool tooLong = utf8(dir + kSep + n).size() > 255;
        const std::wstring bad = taken ? std::wstring() : tooLong ? L"path too long for the game (255 bytes)" : looseResourceProblem(dir + kSep + n);
        if (taken) logf(L"stream %s: an earlier mod has a file of that name; the first mod's is used", (dir + kSep + n).c_str());
        else if (!bad.empty()) logf(L"stream %s: not used: %s", (dir + kSep + n).c_str(), bad.c_str());
        else g_stream.push_back({dir + kSep + n, utf8(dir + kSep + n)});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void findStream() {
    for (auto& mod : subfolders(g_looseRoot))
        for (auto& mount : subfolders(g_looseRoot + kSep + mod))
            if (lower(mount) == L"stream") findStreamFiles(g_looseRoot + kSep + mod + kSep + mount);
    if (!g_stream.empty()) logf(L"stream: %zu loose streamed files", g_stream.size());
}

// Each loose file into the raw streamer, with the type and hash the game gives it. On the first registration.
void streamPrepare() {
    void* raw = *g_rawGlobal;
    if (!raw) return logf(L"stream: the game's raw streamer isn't made yet: loose streamed files not used");
    g_rawId = vcall<uint32_t>(raw, kCollectionId);
    for (auto& f : g_stream) {
        uint16_t entry = static_cast<uint16_t>(vcall<uint64_t>(raw, kEntryIndex, f.path8.c_str()));
        if (entry == 0xFFFF) {
            logf(L"stream %s: the raw streamer refused it", f.file.c_str());
            continue;
        }
        const uint32_t handle = g_rawId << 16 | entry, type = vcall<uint32_t>(raw, kFileType, handle), hash = vcall<uint32_t>(raw, kHash32, handle);
        const uint64_t hash64 = vcall<uint64_t>(raw, kHash64, handle);
        std::lock_guard<std::mutex> lock(g_streamLock);  // vicerpf_stream_files may read them from another thread
        f.handle = handle, f.type = type, f.hash = hash, f.hash64 = hash64, f.resource = g_asksResource && vcall<bool>(raw, kIsResource, handle);
        f.ready = true;
        logf(L"stream %s: type %u, hash %08X, key %016llX, handle %08X", f.file.c_str(), f.type, f.hash, f.hash64, f.handle);
    }
}

// The place the type's store has for the loose file's name, or kNoSlot. The game's own question, before it registers a file.
uint32_t slotOf(const StreamFile& f) {
    void* store = g_storeOf ? g_storeOf(f.type) : nullptr;
    if (!store) return kNoSlot;
    const bool wide = vcall<bool>(store, kStoreWide);
    struct { uint32_t kind; uint64_t key; } key{wide ? 4u : 3u, wide ? f.hash64 : f.hash};
    uint32_t slot = 0xFFFFFFFF;
    vcall<void*>(store, kStoreFind, &slot, &key);
    return slot & kNoSlot;
}

// Whether the game still has the loose file where it put it. It may drop files when a save is loaded, and an index from
// before is no good then, nor when something else took the name since. No when g_storeOf wasn't found, so the game is
// asked again then, as 0.2.5 did.
bool stillRegistered(const StreamFile& f) {
    return f.index != kRefused && f.slot != kNoSlot && slotOf(f) == f.slot;
}

// Registers each loose file with no game file of its name whose type has had none for `quiet` ms. A type the game has
// registered nothing of may have no store yet, so its files wait. The caller holds g_streamLock.
void addNew(ULONGLONG quiet) {
    const ULONGLONG now = GetTickCount64();
    for (auto& f : g_stream) {
        if (!f.ready || f.added || f.stock) continue;
        auto last = g_lastOfType.find(f.type);
        if (last == g_lastOfType.end() || now - last->second < quiet) continue;
        uint32_t index = kRefused;
        g_register(&index, f.handle);
        if (index == kRefused) {
            f.ready = false;
            logf(L"stream %s: not added: the game refused it (made for another version of the game?)", f.file.c_str());
            continue;
        }
        f.added = true;
        f.index = index;
        f.slot = slotOf(f);
        logf(L"stream %s: added (streaming index %08X)", f.file.c_str(), index);
    }
}

// The lock only after the game's function: that one runs hkRegister thousands of times, and each takes it.
// A file the game dropped with the last session has no index until it is registered again. One that was added as new goes in
// again here, also if the game had brought a file of its name later on. One that only ever replaced a game file waits for
// that file, as in 0.2.5: its pack may come later, or not at all this session. One whose store had no place for it right after
// it was registered is left alone: that store can't tell whether it was dropped (the archives' answers for no name).
uint64_t hkStartupSets() {
    g_inStartup = true;
    const uint64_t r = g_startupSets();
    g_inStartup = false;
    std::lock_guard<std::mutex> lock(g_streamLock);
    for (auto& f : g_stream) {
        if (!g_storeOf || !(f.added || f.stock) || f.slot == kNoSlot || stillRegistered(f)) continue;
        f.index = kRefused, f.slot = kNoSlot;
        if (f.added) f.added = f.stock = f.kept = false;
    }
    addNew(0);
    return r;
}

// A type file (.ztyp) no archive has: nothing in the game asks for it, so its models would stay unknown. The loader asks for it
// where the game asks for its own permanent ones, each time the game runs that step (after one save load in the game it wasn't
// asked again). One that an archive has too is left to the game. A file is only asked for when it's in its place in the type
// files' store: the index is the store's first plus the place, which also leaves out every other kind of file. The game's
// function is called without g_streamLock.
// Every archive of the session is registered by now, so new files still waiting for the first game file of their type go in
// first: a .ztyp added later than this would only be asked for when the game runs this step again.
void hkPermanentTypes() {
    g_permanentTypes();
    std::vector<uint32_t> ask;
    {
        std::lock_guard<std::mutex> lock(g_streamLock);
        addNew(0);
        for (auto& f : g_stream) {
            if (!f.ready || !f.added || f.stock || !stillRegistered(f) || f.index - *g_typesFirst != f.slot) continue;
            ask.push_back(f.index);
            logf(L"stream %s: asking the game to load it and keep its models (streaming index %08X)", f.file.c_str(), f.index);
        }
    }
    for (uint32_t index : ask) {
        const TypeFileTag tag{kKeepTypes, 0, index};
        g_typeTag(nullptr, nullptr, &tag);
    }
}

uint32_t* hkRegister(uint32_t* out, uint32_t handle) {
    std::call_once(g_streamOnce, streamPrepare);
    uint32_t type = 0xFF;
    StreamFile* swapped = nullptr;  // the loose file registered in the archive file's place
    const uint32_t original = handle;
    bool before = false;            // swapped replaced a game file before this call too
    bool again = false;             // the loose file of this name is registered already: its index is the answer
    if (handle >> 16 != g_rawId) {
        if (void* coll = g_collection(*g_registry, handle)) {
            type = vcall<uint32_t>(coll, kFileType, handle);
            std::lock_guard<std::mutex> lock(g_streamLock);
            bool ours = false;
            for (auto& f : g_stream) ours = ours || (f.ready && f.type == type);
            if (ours) {  // the hashes only for a type a loose file has: the models alone are 163,000 calls
                const uint32_t hash = vcall<uint32_t>(coll, kHash32, handle);
                const uint64_t hash64 = vcall<uint64_t>(coll, kHash64, handle);
                for (auto& f : g_stream) {
                    if (!f.ready || f.type != type || !((hash && f.hash == hash) || (hash64 && f.hash64 == hash64))) continue;
                    // The game keeps the first index of a name it has and drops the second handle, but it stops (int3) if that
                    // file is loaded just then. So it isn't asked again: a second session load and a later pack come here.
                    if ((f.stock || f.added) && stillRegistered(f)) {
                        if (!f.stock) logf(L"stream %s: the game has a file of this name too, registered after this one was added", f.file.c_str());
                        else if (!f.kept) logf(L"stream %s: the game brought its file of this name again; this one keeps streaming index %08X", f.file.c_str(), f.index);
                        f.kept = f.kept || f.stock;
                        f.stock = again = true;
                        *out = f.index;
                        break;
                    }
                    // a plain file in a resource's place (empty, cut or packed) skips the game's version check and is
                    // only found out when it loads
                    if (g_asksResource && vcall<bool>(coll, kIsResource, handle) != f.resource) {
                        logf(L"stream %s: not used: the game's file of that name is %s and this one is %s; the game's is kept", f.file.c_str(),
                             f.resource ? L"a plain file" : L"a resource (RSC8)", f.resource ? L"a resource (RSC8)" : L"not");
                        f.ready = false;
                        break;
                    }
                    before = f.stock;
                    f.stock = true;  // before the call, so no other thread adds it as new
                    handle = f.handle;
                    swapped = &f;
                    break;
                }
            }
        }
    }
    // the game's RegisterStreamingFile returns nothing (rax is left over, 0xFFFFFFFF after a raw streamer file under
    // VODKA: issue #2): the streaming index is in *out
    if (!again) g_register(out, handle);
    const bool refused = swapped && *out == kRefused;
    if (refused) g_register(out, original);  // nothing of the refused one is left in the store: the game's own goes in
    if (type != 0xFF) {
        std::lock_guard<std::mutex> lock(g_streamLock);
        if (swapped && !refused) {
            if (before && swapped->index != *out) logf(L"stream %s: registered again (streaming index %08X)", swapped->file.c_str(), *out);
            swapped->index = *out;
            swapped->slot = slotOf(*swapped);
            if (!before) logf(L"stream %s: replaces the game's (archive handle %08X)", swapped->file.c_str(), original);
        } else if (swapped) {
            swapped->stock = before;
            if (*out != kRefused) {  // else the game has no store for the type yet: the loose file stays for the next time
                swapped->ready = false;
                logf(L"stream %s: not used: the game refused it (made for another version of the game?); the game's own is kept", swapped->file.c_str());
            }
        }
        if (*out == kRefused) return out;  // no store for this type yet: nothing of it can be added
        if (!g_inStartup) addNew(kQuietMs);  // hkStartupSets adds when all of its packs are in
        g_lastOfType[type] = GetTickCount64();
    }
    return out;
}

// The loose streamed files the game registered, for plugins (ViceHook lists the clip dictionaries, type 67): the layout is
// in the README, "For plugins". Fills up to `max` of them into `out` and returns how many there are; max 0 counts them.
// One the game dropped isn't listed from the end of the start-up packs' function until it is registered again. Between the
// drop and that point the index is still the old one: the loader isn't told when the game drops a file. Without that function
// or the stores' lookup (the log says so), and for a file whose store can't be asked, it stays the old one.
struct vicerpf_stream_file {
    char name[256];  // the file name without folder or extension, UTF-8, 0-ended (cut at 255 bytes)
    uint32_t hash;   // the game's 32-bit hash of the name (0 for a model: the game keys those by `key`)
    uint32_t type;   // the game's streaming type: 67 a clip dictionary
    uint64_t key;    // the game's 64-bit key of the name
    uint32_t index;  // the streaming index the game reads it by
    uint32_t flags;  // 1: replaced a game file of its name, 2: added as new (both: added, then a game file of its name came)
};
static_assert(sizeof(vicerpf_stream_file) == 280, "the layout plugins check");

extern "C" __declspec(dllexport) uint32_t vicerpf_stream_files(vicerpf_stream_file* out, uint32_t max) {
    std::lock_guard<std::mutex> lock(g_streamLock);
    uint32_t n = 0;
    for (auto& f : g_stream) {
        if (!f.ready || !(f.stock || f.added) || f.index == kRefused) continue;
        if (out && n < max) {
            vicerpf_stream_file& o = out[n];
            memset(&o, 0, sizeof o);
            std::wstring stem = f.file.substr(f.file.find_last_of(kSep) + 1);
            stem = stem.substr(0, stem.find_last_of(L'.'));
            const std::string name = utf8(stem);
            memcpy(o.name, name.data(), std::min<size_t>(name.size(), sizeof o.name - 1));
            o.hash = f.hash, o.type = f.type, o.key = f.hash64, o.index = f.index;
            o.flags = (f.stock ? 1u : 0u) | (f.added ? 2u : 0u);
        }
        n++;
    }
    return n;
}

// RegisterStreamingFile when another loader hooked it before this one: found by what comes after its first 16 bytes, the
// most such a jump takes, where it now starts with a jump (E9 rel32 or FF 25). The hook then goes on top of theirs:
// MinHook moves their jump into the trampoline, so the game calls this loader, then the other one.
std::vector<DWORD> findHookedRegister(const uint8_t* base) {
    constexpr size_t kHead = 16;
    std::vector<DWORD> out;
    for (DWORD at : findMasked(base, kRegister + kHead, sizeof kRegister / 2 - kHead)) {
        const uint8_t* p = base + at - kHead;
        if (p[0] == 0xE9 || (p[0] == 0xFF && p[1] == 0x25)) out.push_back(at - static_cast<DWORD>(kHead));
    }
    if (out.size() != 1) return out;
    uint8_t* to = const_cast<uint8_t*>(base) + out[0];
    HMODULE owner = nullptr;
    wchar_t name[MAX_PATH] = L"memory no module owns";
    for (int i = 0; i < 3 && !owner; i++) {  // the jump, and the one in memory near the game that it may go through
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(to, &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            static_cast<uint8_t*>(mi.BaseAddress) + mi.RegionSize < to + 6) break;
        if (to[0] == 0xE9) to = ripTarget(to, 5);
        else if (to[0] == 0xFF && to[1] == 0x25) {
            const uint8_t* slot = ripTarget(to, 6);
            if (!VirtualQuery(slot, &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
                static_cast<uint8_t*>(mi.BaseAddress) + mi.RegionSize < slot + 8) break;
            memcpy(&to, slot, 8);
        } else break;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const wchar_t*>(to), &owner))
            GetModuleFileNameW(owner, name, MAX_PATH);
    }
    logf(L"stream: RegisterStreamingFile was hooked before this loader, by %s: this one goes on top", name);
    return out;
}

// Finds the two functions that hkPermanentTypes needs and hooks the first. Only with a loose .ztyp, so nothing changes without one.
void hookTypes(uint8_t* base) {
    bool any = false;
    for (auto& f : g_stream) any = any || (f.path8.size() > 5 && _stricmp(f.path8.c_str() + f.path8.size() - 5, ".ztyp") == 0);
    if (!any) return;
    auto step = findMasked(base, kPermanentTypes, sizeof kPermanentTypes / 2), tag = findMasked(base, kTypeTag, sizeof kTypeTag / 2);
    if (step.size() != 1 || tag.size() != 1 || !g_storeOf) {
        logf(L"stream: the game's step for permanent type files %zu found, its type file request %zu found: a new .ztyp isn't loaded by itself",
             step.size(), tag.size());
        return;
    }
    g_typeTag = reinterpret_cast<TypeTagFn>(base + tag[0]);
    g_typesFirst = reinterpret_cast<const uint32_t*>(ripTarget(base + tag[0] + kTypesFirstAt, 6));
    hook(base + step[0], reinterpret_cast<void*>(&hkPermanentTypes), &g_permanentTypes, L"the step for permanent type files");
}

// Finds RegisterStreamingFile, the collections' registry and lookup, and the raw streamer, and hooks the first. Only
// with loose streamed files; a piece not found turns them off, and the log says which. session_startup_change_sets is
// hooked too; without it new files only come in by the kQuietMs rule, too late for a car's model.
void hookStreams(uint8_t* base) {
    if (g_stream.empty()) return;
    auto reg = findMasked(base, kRegister, sizeof kRegister / 2);
    if (reg.empty()) reg = findHookedRegister(base);
    auto one = findMasked(base, kRegisterOne, sizeof kRegisterOne / 2);
    logf(L"stream: RegisterStreamingFile %zu found, the one-file registration %zu found", reg.size(), one.size());
    if (reg.size() != 1 || one.size() != 1) {
        logf(L"loose streamed files turned off: the game's streaming functions were not found");
        g_stream.clear();
        return;
    }
    g_registry = reinterpret_cast<void**>(ripTarget(base + reg[0] + 19, 7));
    g_collection = reinterpret_cast<CollectionFn>(ripTarget(base + reg[0] + 28, 5));
    g_rawGlobal = reinterpret_cast<void**>(ripTarget(base + one[0] + 47, 7));
    const uint8_t* after = base + reg[0] + sizeof kRegister / 2;
    bool same = true;
    for (size_t i = 0; i < sizeof kStoreOf / 2; i++) same = same && (kStoreOf[i] == X || after[i] == kStoreOf[i]);
    const uint8_t* start = base + reg[0];
    same = same && !memcmp(start + kStoreWideAt, kStoreWideCall, sizeof kStoreWideCall) && !memcmp(start + kStoreFindAt, kStoreFindCall, sizeof kStoreFindCall);
    g_asksResource = !memcmp(start + kIsResourceAt, kIsResourceCall, sizeof kIsResourceCall);
    if (!g_asksResource) logf(L"stream: the resource check was not found: a plain file in a resource's place isn't left out");
    if (same) g_storeOf = reinterpret_cast<StoreFn>(ripTarget(const_cast<uint8_t*>(after) + 2, 5));
    else logf(L"stream: the stores' lookup was not found: the game is asked again for a loose file it has");
    hook(base + reg[0], reinterpret_cast<void*>(&hkRegister), &g_register, L"RegisterStreamingFile");
    auto sets = findMasked(base, kStartupSets, sizeof kStartupSets / 2);
    if (sets.size() == 1) hook(base + sets[0], reinterpret_cast<void*>(&hkStartupSets), &g_startupSets, L"the start-up packs' function");
    else logf(L"stream: the start-up packs' function %zu found: a new model comes too late for a new car", sets.size());
    hookTypes(base);
}

// N bytes at OFFSET of FILE, or none when they can't all be read. SIZE: the file's.
std::vector<uint8_t> readRange(const std::wstring& file, uint64_t offset, uint32_t n, uint64_t* size) {
    std::vector<uint8_t> out;
    *size = 0;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    LARGE_INTEGER at{}, end{};
    at.QuadPart = static_cast<LONGLONG>(offset);
    if (GetFileSizeEx(h, &end)) *size = static_cast<uint64_t>(end.QuadPart);
    if (offset <= *size && n <= *size - offset && SetFilePointerEx(h, at, nullptr, FILE_BEGIN)) {
        DWORD got = 0;
        out.resize(n);
        if (!ReadFile(h, out.data(), n, &got, nullptr) || got != n) out.clear();
    }
    CloseHandle(h);
    return out;
}

// The PatchedFile of TARGET (its path below the game folder), made when it is new; null when the file can't be opened.
PatchedFile* patchedFileAt(const std::wstring& target) {
    for (auto& f : g_patched)
        if (f->path == target) return f.get();
    HANDLE h = CreateFileW((g_gameFolder + target).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    BY_HANDLE_FILE_INFORMATION i{};
    const BOOL known = GetFileInformationByHandle(h, &i);
    CloseHandle(h);
    if (!known) return nullptr;
    auto f = std::make_unique<PatchedFile>();
    f->path = target;
    f->size = static_cast<uint64_t>(i.nFileSizeHigh) << 32 | i.nFileSizeLow;
    f->index = static_cast<uint64_t>(i.nFileIndexHigh) << 32 | i.nFileIndexLow;
    g_patched.push_back(std::move(f));
    return g_patched.back().get();
}

// The game goes on to its next block only when a compressed block took every byte it has in the archive, and gave as many as
// the archive's table says. The table is encrypted, so the old bytes tell both: as long as they are whole zlib streams from
// the range's start on, the new ones have to be streams of the same lengths and unpacked sizes. Gives what is wrong, or
// nothing. BLOCKS: how many were compared; the rest of the range, or all of it, can't be checked.
std::wstring wrongBlock(const std::vector<uint8_t>& old, const std::vector<uint8_t>& now, uint64_t offset, int* blocks) {
    const uint64_t most = 256u << 20;  // a block that unpacks to more isn't checked
    *blocks = 0;
    for (size_t at = 0; at < old.size();) {
        const Unpacked was = unpack(old.data() + at, old.size() - at, most);
        if (!was.whole) break;
        const Unpacked is = unpack(now.data() + at, was.used, was.size);
        if (!is.whole || is.used != was.used || is.size != was.size) {
            wchar_t why[160];
            if (is.whole && is.used != was.used) swprintf_s(why, L"its block at 0x%llX takes %zu of %zu bytes", offset + at, is.used, was.used);
            else if (is.whole) swprintf_s(why, L"its block at 0x%llX unpacks to %llu bytes, the game's to %llu", offset + at, is.size, was.size);
            else swprintf_s(why, L"its block at 0x%llX is not a whole zlib stream of %zu bytes that unpacks to %llu", offset + at, was.used, was.size);
            return std::wstring(why) + L". Make it again with makepatch.py range --zlib";
        }
        ++*blocks;
        at += was.used;
    }
    return L"";
}

// Takes the patch FILE for the game's file TARGET. Gives why not, or nothing when it is taken.
std::wstring addPatch(const std::wstring& file, const std::wstring& target) {
    if (g_gameFolder.empty()) return L"the game folder isn't known";
    auto p = std::make_unique<Patch>();
    PatchHeader& head = p->head;
    p->file = file;
    uint64_t size = 0;
    const std::vector<uint8_t> raw = readRange(file, 0, sizeof head, &size);
    if (raw.empty()) return L"it can't be read, or is too short";
    memcpy(&head, raw.data(), sizeof head);
    if (memcmp(head.magic, "VPATCH01", sizeof head.magic) != 0 || head.zero || !head.length || head.length > kMaxPatchLength || size != sizeof head + uint64_t(head.length))
        return L"it is not a patch file, or its length is wrong";
    p->bytes = readRange(file, sizeof head, head.length, &size);
    if (p->bytes.empty()) return L"it can't be read";
    const std::vector<uint8_t> stock = readRange(g_gameFolder + target, head.offset, head.length, &size);
    if (stock.empty() || size != head.fileSize || fnv1a(stock.data(), stock.size()) != head.stock) return L"the game's file is not the one it was made for";
    int blocks = 0;
    const std::wstring wrong = wrongBlock(stock, p->bytes, head.offset, &blocks);
    if (!wrong.empty()) return wrong;
    PatchedFile* f = patchedFileAt(target);
    if (!f) return L"the game's file can't be opened";
    if (f->touched(head.offset, head.length)) return L"another patch changes the same bytes";
    const std::wstring checked = blocks ? std::to_wstring(blocks) + L" compressed blocks checked" : L"no compressed block checked";
    logf(L"patch %s: ready, %s 0x%llX +0x%X, %s", file.c_str(), target.c_str(), head.offset, head.length, checked.c_str());
    f->patches.push_back(std::move(p));
    return L"";
}

// The patches of every mod. Before the hooks go in. Where two overlap the first mod's stays.
void findPatches() {
    for (auto& mod : subfolders(g_looseRoot)) {
        std::vector<std::pair<std::wstring, std::wstring>> found;
        findMods(g_looseRoot + kSep + mod + kSep + L"patch", L"", found);
        for (auto& f : found) {
            const size_t slash = f.first.find_last_of(kSep);
            if (!endsWith(f.first, L".bin") || slash == 0) continue;
            const std::wstring why = addPatch(f.second, f.first.substr(0, slash));
            if (!why.empty()) logf(L"patch %s: not used: %s", f.second.c_str(), why.c_str());
        }
    }
    for (auto& f : g_patched) {
        uint64_t all = fnv1a(nullptr, 0);
        for (auto& p : f->patches) all = fnv1a(p->bytes.data(), p->bytes.size(), fnv1a(&p->head, sizeof p->head, all));
        // whole seconds, up to 194 days: a cache may keep the time in coarser units than 100 ns
        f->shift = static_cast<int64_t>(1 + all % (1u << 24)) * 10000000;
    }
}

// The mod a loose file is from: its folder in loose\.
std::string looseMod(const std::wstring& file) {
    const size_t at = g_looseRoot.size() + 1;
    return file.size() > at ? utf8(file.substr(at, file.find(kSep, at) - at)) : std::string();
}

// "common.rpf/data/version.txt" as the list has it: data/common/data/version.txt (a file of the archive the game opens as
// common:/); any other path below the game folder is files/<path>.
std::string servedName(std::string path) {
    for (auto& c : path) c = c == '\\' ? '/' : static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    const size_t at = path.find(".rpf/");
    return at < path.find('/') ? "data/" + path.substr(0, at) + path.substr(at + 4) : "files/" + path;
}

std::string jsonText(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        char b[8];
        if (static_cast<unsigned char>(c) < 0x20) snprintf(b, sizeof b, "\\u%04x", c), out += b;
        else out += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
    }
    return out + '"';
}

// vicerpf_mods-files.json beside the DLL: every file of the game this loader has another version of, with the mod it is
// from, so that another loader or a mod manager can name a file both change (README, "The list of files"). Written at
// each start, again once the title is hooked (what was turned off comes off it), and when the loose folder changes. What is
// inside a rebuilt archive is from vicerpf\files.txt, which vicerpf writes: `<path through the archives>\t<mod>` a line. It
// writes that after its own mods.json, so an older one is from before the mods changed and is left out.
void writeServed() {
    std::map<std::string, std::string> served;  // the first one that says a file is the one that is used
    std::lock_guard<std::mutex> lock(g_looseLock);
    const std::wstring list = g_dir + kSep + L"vicerpf" + kSep + L"files.txt";
    WIN32_FILE_ATTRIBUTE_DATA told, mods;
    const bool fits = GetFileAttributesExW(list.c_str(), GetFileExInfoStandard, &told) &&
                      GetFileAttributesExW((g_dir + kSep + L"vicerpf" + kSep + L"mods.json").c_str(), GetFileExInfoStandard, &mods) &&
                      CompareFileTime(&told.ftLastWriteTime, &mods.ftLastWriteTime) >= 0;
    if (FILE* f = fits ? _wfsopen(list.c_str(), L"rb", _SH_DENYNO) : nullptr) {
        char line[2048];
        while (fgets(line, sizeof line, f)) {
            char* tab = strchr(line, '\t');
            char* end = strchr(line, '\n');
            if (!tab || !end) continue;
            const std::string path(line, tab);
            // only what a file the loader has holds: an archive can be taken out of rpf\ by hand
            bool there = false;
            for (auto& m : g_mods) {
                std::string have = utf8(m.first.substr(1));
                for (auto& c : have) c = c == '\\' ? '/' : c;
                there = there || (path.compare(0, have.size(), have) == 0 && (path.size() == have.size() || path[have.size()] == '/'));
            }
            if (there) served.emplace(servedName(path), std::string(tab + 1, end));
        }
        fclose(f);
    }
    for (auto& m : g_mods) served.emplace(servedName(utf8(m.first.substr(1))), "");
    if (const LooseIndex* idx = g_index.load()) {
        if (!g_mountsOff) for (auto& f : idx->files) {
            const size_t colon = f.first.find(':');
            served["data/" + f.first.substr(0, colon) + f.first.substr(colon + 1)] = looseMod(f.second->dir);
        }
        for (auto& f : idx->whole) served.emplace(servedName(utf8(f.first.substr(1))), looseMod(f.second));
    }
    for (auto& f : g_stream) served.emplace("stream/" + utf8(lower(f.file.substr(f.file.find_last_of(kSep) + 1))), looseMod(f.file));
    for (auto& f : g_patched)
        for (auto& p : f->patches) served.emplace(servedName(utf8(f->path.substr(1))), looseMod(p->file));
    if (g_allOff) served.clear();
    std::string out = "{\n  \"schema\": \"served-files/1\",\n  \"loader\": \"vicerpf_mods.dll\",\n  \"files\": [";
    const char* comma = "\n";
    for (auto& f : served) {
        out += comma + ("    { \"file\": " + jsonText(f.first)) + (f.second.empty() ? "" : ", \"mod\": " + jsonText(f.second)) + " }";
        comma = ",\n";
    }
    out += "\n  ]\n}\n";
    // under another name first, so nobody reads half a list
    const std::wstring to = g_dir + kSep + L"vicerpf_mods-files.json", tmp = to + L".tmp";
    FILE* f = _wfsopen(tmp.c_str(), L"wb", _SH_DENYRW);
    bool ok = f && fwrite(out.data(), 1, out.size(), f) == out.size();
    if (f) ok = fclose(f) == 0 && ok;
    ok = ok && MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING);
    logf(ok ? L"the list of files: %zu in %s" : L"the list of files (%zu) could not be written: %s", served.size(), to.c_str());
}

uint8_t* g_base = nullptr;
using Entry = void* (*)(void*, void*, void*, void*);
Entry g_entry = nullptr;
std::atomic<bool> g_filesHooked{false};

// The function an import slot of the mapped image holds (filled by now), or null.
void* slotted(DWORD rva) {
    return rva ? *reinterpret_cast<void**>(g_base + rva) : nullptr;
}

void hookFiles() {
    if (g_filesHooked.exchange(true)) return;
    for (const wchar_t* dll : {L"kernelbase.dll", L"kernel32.dll"}) {
        void* own = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(dll), "CreateFileW"));
        if (own && own == slotted(g_slotW)) g_noLayer = true;
    }
    hook(slotted(g_slotW), reinterpret_cast<void*>(&hkCreateW), &g_createW, L"CreateFileW");
    hook(slotted(g_slot2), reinterpret_cast<void*>(&hkCreate2), &g_create2, L"CreateFile2");
    // the attributes of a rebuilt file, and every read of one, by ReadFile (VIctory, DirectStorage included) or
    // straight through NtReadFile (larp)
    if (!g_mods.empty() || g_index.load() || !g_patched.empty()) {
        HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        g_realAttributesW = reinterpret_cast<AttributesW>(GetProcAddress(kb, "GetFileAttributesW"));
        g_realAttributesExW = reinterpret_cast<AttributesExW>(GetProcAddress(kb, "GetFileAttributesExW"));
        hook(slotted(g_slotAttr), reinterpret_cast<void*>(&hkAttributesW), &g_attributesW, L"GetFileAttributesW");
        hook(slotted(g_slotAttrEx), reinterpret_cast<void*>(&hkAttributesExW), &g_attributesExW, L"GetFileAttributesExW");
        bool patching = !g_patched.empty();
        if (patching) {
            g_queueApc = reinterpret_cast<QueueApc>(GetProcAddress(nt, "NtQueueApcThread"));
            g_postPort = reinterpret_cast<PostPort>(GetProcAddress(nt, "NtSetIoCompletion"));
            patching = g_queueApc && g_postPort &&
                       hook(reinterpret_cast<void*>(GetProcAddress(nt, "NtClose")), reinterpret_cast<void*>(&hkNtClose), &g_ntClose, L"NtClose") &&
                       hook(reinterpret_cast<void*>(GetProcAddress(nt, "NtDuplicateObject")), reinterpret_cast<void*>(&hkDuplicate), &g_duplicate, L"NtDuplicateObject") &&
                       hook(reinterpret_cast<void*>(GetProcAddress(nt, "NtSetInformationFile")), reinterpret_cast<void*>(&hkSetInfo), &g_setInfo, L"NtSetInformationFile") &&
                       hook(reinterpret_cast<void*>(GetProcAddress(nt, "NtQueryInformationFile")), reinterpret_cast<void*>(&hkQuery), &g_query, L"NtQueryInformationFile");
        }
        const bool read = hook(reinterpret_cast<void*>(GetProcAddress(nt, "NtReadFile")), reinterpret_cast<void*>(&hkRead), &g_read, L"NtReadFile");
        hook(reinterpret_cast<void*>(GetProcAddress(kb, "CloseHandle")), reinterpret_cast<void*>(&hkClose), &g_close, L"CloseHandle");
        hook(reinterpret_cast<void*>(GetProcAddress(kb, "ReOpenFile")), reinterpret_cast<void*>(&hkReOpen), &g_reopen, L"ReOpenFile");
        const WindowsOpens opens = windowsOpens();
        const bool sends = g_titleFirst || opens == WindowsOpens::on;
        void* windows = reinterpret_cast<void*>(GetProcAddress(kb, "CreateFileW"));
        g_askDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (sends && windows && windows != slotted(g_slotW)) hook(windows, reinterpret_cast<void*>(&hkWindowsCreateW), &g_windowsCreateW, L"Windows' CreateFileW");
        void* windows2 = reinterpret_cast<void*>(GetProcAddress(kb, "CreateFile2"));
        if (sends && windows2 && windows2 != slotted(g_slot2)) hook(windows2, reinterpret_cast<void*>(&hkWindowsCreate2), &g_windowsCreate2, L"Windows' CreateFile2");
        if (opens == WindowsOpens::log) {
            if (windows && windows != slotted(g_slotW)) hook(windows, reinterpret_cast<void*>(&hkSeenCreateW), &g_seenCreateW, L"Windows' CreateFileW (log only)");
            if (windows2 && windows2 != slotted(g_slot2)) hook(windows2, reinterpret_cast<void*>(&hkSeenCreate2), &g_seenCreate2, L"Windows' CreateFile2 (log only)");
        }
        const bool beside = g_noLayer && g_exeFolderOnly && holdsGame(g_exeFolder);  // the .exe's own folder is the game's then
        g_opensDirect.store(g_noLayer && g_exeFolderOnly && !beside);
        if (beside) g_exeFolderOnly = false;
        g_patching.store(patching && read);
        if (!g_patched.empty() && !g_patching.load()) logf(L"patches turned off: a Windows function they need was not found or hooked");
    }
}

// Where to hook to run once the imports are bound. The title's entry point is MSVC's mainCRTStartup: sub rsp,28h;
// call (the security cookie); add rsp,28h; jmp to the C runtime's start-up. That start-up is hooked and the entry
// point's own bytes are left alone: bbc-mods' xinput1_4.dll compares those 14 bytes as the layer maps the image and
// quietly loads nothing when they differ (VicePeds issue 5; this follows VicePeds' patch to the loader, MIT, see
// THIRD_PARTY_NOTICES.md). Any other shape: the entry point itself.
uint8_t* startOf(uint8_t* entry) {
    static const uint8_t head[] = {0x48, 0x83, 0xEC, 0x28, 0xE8}, tail[] = {0x48, 0x83, 0xC4, 0x28, 0xE9};
    if (memcmp(entry, head, sizeof head) != 0 || memcmp(entry + 9, tail, sizeof tail) != 0) return entry;
    int32_t rel;
    memcpy(&rel, entry + 14, sizeof rel);
    return entry + 18 + rel;
}

// The title's entry point, or the start-up it goes on to: its imports are bound by now.
void* hkEntry(void* a, void* b, void* c, void* d) {
    hookFiles();
    return g_entry(a, b, c, d);
}

// Whether every rebuilt archive still carries a valid signature, so the game's check can stay on: vicerpf
// lists the archives it wrote in place (same length, same table of contents) in rpf\vicerpf-signed.txt, one
// `<path>\t<size>\t<write time as FILETIME>` a line. A rebuilt .rpf that is not listed, or whose size or write
// time differs from its line (rebuilt again since), needs the switch. Texture stores carry no signature.
// VICERPF_MODS_SIGNATURE=on or off overrides it.
bool allSigned() {
    wchar_t env[8] = {};
    if (GetEnvironmentVariableW(L"VICERPF_MODS_SIGNATURE", env, 8)) {
        bool on = lower(env) == L"on";
        logf(L"VICERPF_MODS_SIGNATURE=%s: signature check %s", env, on ? L"left on" : L"turned off");
        return on;
    }
    // a loose archive under the game's mounts is read as an archive, with its signature checked; other loose files are
    // read from disk, outside any archive, so they need no switch
    const LooseIndex* idx = g_index.load();
    if (idx && idx->archives) {
        logf(L"signature switch needed: %zu loose archives", idx->archives);
        return false;
    }
    std::vector<std::pair<std::wstring, std::pair<unsigned long long, unsigned long long>>> listed;
    if (FILE* f = _wfsopen((g_dir + kSep + L"rpf" + kSep + L"vicerpf-signed.txt").c_str(), L"rb", _SH_DENYNO)) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            char* t1 = strchr(line, '\t');
            char* t2 = t1 ? strchr(t1 + 1, '\t') : nullptr;
            if (!t2) continue;
            std::wstring path(line, t1);  // vicerpf writes the paths in ASCII
            listed.push_back({lower(std::wstring(1, kSep) + path), {_strtoui64(t1 + 1, nullptr, 10), _strtoui64(t2 + 1, nullptr, 10)}});
        }
        fclose(f);
    }
    size_t n = 0;
    for (auto& m : g_mods) {
        if (!endsWith(m.first, L".rpf")) continue;
        WIN32_FILE_ATTRIBUTE_DATA d;
        if (!GetFileAttributesExW(m.second.c_str(), GetFileExInfoStandard, &d)) continue;
        unsigned long long size = (static_cast<unsigned long long>(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
        unsigned long long time = (static_cast<unsigned long long>(d.ftLastWriteTime.dwHighDateTime) << 32) | d.ftLastWriteTime.dwLowDateTime;
        bool match = false, named = false;
        for (auto& l : listed) {
            if (l.first != m.first) continue;
            named = true;
            match = l.second.first == size && l.second.second == time;
        }
        if (!match) {
            logf(L"signature switch needed: %s is %s", m.first.c_str(), named ? L"listed in vicerpf-signed.txt, but changed since" : L"not listed in vicerpf-signed.txt (rebuilt, or a loose archive)");
            return false;
        }
        n++;
    }
    logf(L"signature check left on: every rebuilt archive (%zu) keeps its signature, as vicerpf-signed.txt says", n);
    if (idx && (!idx->files.empty() || !idx->whole.empty())) logf(L"loose files need no signature switch: they are read from disk, not from an archive");
    return true;
}

// bound: the title's imports are bound already (mappedGame), so the files are hooked now, not at its entry point.
void install(uint8_t* base, bool bound = false) {
    g_base = base;
    logf(L"game image at %p", base);
    readLayout(base);
    if (!g_entryRva) {
        logf(L"no entry point found: nothing hooked");
        g_allOff = true;
        return writeServed();
    }
    g_signatureOn = allSigned();
    if (!g_signatureOn) patchSignatureCheck(base);
    if (MH_Initialize() != MH_OK) {
        logf(L"MinHook did not start");
        g_allOff = true;
        return writeServed();
    }
    if (g_index.load()) findPatches();
    hookDevices(base);
    hookStreams(base);
    writeServed();
    if (g_index.load()) CloseHandle(CreateThread(nullptr, 0, watchLoose, nullptr, 0, nullptr));
    if (bound) {
        g_titleFirst = true;
        return hookFiles();
    }
    uint8_t* entry = base + g_entryRva;
    uint8_t* at = startOf(entry);
    MH_STATUS st = MH_CreateHook(at, reinterpret_cast<void*>(&hkEntry), reinterpret_cast<void**>(&g_entry));
    if (st == MH_OK) st = MH_EnableHook(at);
    if (at == entry) logf(L"entry point at %p: %S", entry, MH_StatusToString(st));
    else logf(L"entry point at %p left as it is; the start-up it goes on to, at %p: %S", entry, at, MH_StatusToString(st));
}

struct UNICODE_STR { USHORT Length, MaximumLength; PWSTR Buffer; };
struct NotifyData { ULONG Flags; const UNICODE_STR* FullDllName; const UNICODE_STR* BaseDllName; PVOID DllBase; ULONG SizeOfImage; };
using Callback = VOID(CALLBACK*)(ULONG reason, const NotifyData* data, PVOID ctx);
using Register = LONG(NTAPI*)(ULONG flags, Callback cb, PVOID ctx, PVOID* cookie);
std::atomic<bool> g_done{false};

// The layers map a patched copy of the title through the Windows loader as <layer>-image-<hash>.dll
// (VIctory and its forks such as foxhound; darner; larp and its forks such as VODKA, GIMZZY's and Nerr), with
// its entry point and imports cleared, and call it themselves once they have bound its imports. Layers rename
// the copy, so the title is also known by its CodeView record: game_<platform>_master.pdb.
const wchar_t* const kImagePrefixes[] = {L"victory-image-", L"darner-image-", L"larp-image-"};

bool namesGamePdbBody(const uint8_t* base, size_t size) {
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (size < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || size_t(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > size) return false;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    if (!dir.VirtualAddress || uint64_t(dir.VirtualAddress) + dir.Size > size) return false;
    auto e = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(base + dir.VirtualAddress);
    for (DWORD i = 0; i < dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY); i++, e++) {
        DWORD rva = e->AddressOfRawData, n = e->SizeOfData;
        if (e->Type != IMAGE_DEBUG_TYPE_CODEVIEW || !rva || n <= 24 || uint64_t(rva) + n > size || memcmp(base + rva, "RSDS", 4) != 0) continue;
        auto path = reinterpret_cast<const char*>(base + rva + 24);
        size_t len = strnlen(path, n - 24), at = len;
        while (at && path[at - 1] != '\\' && path[at - 1] != '/') at--;
        size_t fl = len - at;
        if (fl > 16 && _strnicmp(path + at, "game_", 5) == 0 && _stricmp(path + len - 11, "_master.pdb") == 0) return true;
    }
    return false;
}

bool namesGamePdb(const uint8_t* base, size_t size) {
#ifdef _MSC_VER
    __try {
        return namesGamePdbBody(base, size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    return namesGamePdbBody(base, size);
#endif
}

// The title among the modules that are loaded already, or null: this process's own executable (a PC build, whose ASI
// loader's proxy DLL loads this one before the entry point runs), or the copy of a layer that maps the title and binds
// its imports first and loads the mods after that. The list comes from the process's memory, so it is safe in DllMain.
uint8_t* mappedGame() {
    HMODULE loaded[2048];
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), loaded, sizeof loaded, &bytes)) {
        logf(L"the loaded modules could not be listed (error %lu)", GetLastError());
        return nullptr;
    }
    const size_t n = std::min<size_t>(bytes / sizeof(HMODULE), 2048);
    for (size_t i = 0; i < n; i++) {
        MODULEINFO m{};  // the size as Windows keeps it: a module may have wiped its own headers
        if (!GetModuleInformation(GetCurrentProcess(), loaded[i], &m, sizeof m) || m.SizeOfImage < (64u << 20)) continue;
        if (namesGamePdb(static_cast<const uint8_t*>(m.lpBaseOfDll), m.SizeOfImage)) return static_cast<uint8_t*>(m.lpBaseOfDll);
    }
    return nullptr;
}

VOID CALLBACK onDll(ULONG reason, const NotifyData* d, PVOID) {
    if (reason != 1 || g_done || !d->BaseDllName || !d->BaseDllName->Buffer || d->SizeOfImage < (64u << 20)) return;  // 1: loaded
    size_t len = d->BaseDllName->Length / sizeof(wchar_t);
    bool title = namesGamePdb(static_cast<const uint8_t*>(d->DllBase), d->SizeOfImage);
    for (const wchar_t* p : kImagePrefixes)
        title = title || (len >= wcslen(p) && _wcsnicmp(d->BaseDllName->Buffer, p, wcslen(p)) == 0);
    if (!title || g_done.exchange(true)) return;
    install(static_cast<uint8_t*>(d->DllBase));
}

}  // namespace

// Who else changes what the game reads, said once at the start: ragetools' or_loader.dll beside this one
// serves the files of the mods in the game's own mods folder through the game's file functions, so where both
// change one entry the game reads or_loader's (`vicerpf mod list --game` names those entries); VIctory's
// VICTORY_TITLE_PATCH patches the title's code, the signature switch perhaps among it.
void otherLoaders() {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_dir + kSep + L"*.dll").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (lower(fd.cFileName) == L"or_loader.dll")
                logf(L"or_loader.dll is here too: it serves the mods in the game's own mods folder, and where one of them changes a file a rebuilt archive here holds, the game reads or_loader's (`vicerpf mod list --game` names them)");
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    wchar_t patch[512];
    if (GetEnvironmentVariableW(L"VICTORY_TITLE_PATCH", patch, 512)) logf(L"VICTORY_TITLE_PATCH=%s: VIctory patches the title's code too", patch);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(inst, path, MAX_PATH);
    g_dir = path;
    g_dir.resize(g_dir.find_last_of(L"/\x5C"));
    // a second copy (two file names in the mods folder) would hook the game again and start the log over: it stands down
    wchar_t once[48];
    swprintf(once, 48, L"Local\\vicerpf_mods_%lu", GetCurrentProcessId());
    if (CreateMutexW(nullptr, FALSE, once) && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (FILE* f = _wfsopen((g_dir + kSep + L"vicerpf_mods-second-copy.log").c_str(), L"w, ccs=UTF-8", _SH_DENYNO)) {
            fwprintf(f, L"%s did nothing: another copy of vicerpf_mods is loaded already. Keep one in the mods folder.\n", path);
            fclose(f);
        }
        return TRUE;
    }
    g_log = _wfsopen((g_dir + kSep + L"vicerpf_mods.log").c_str(), L"w, ccs=UTF-8", _SH_DENYNO);
    findMods(g_dir + kSep + L"rpf", L"", g_mods);
    logf(L"vicerpf_mods: %zu rebuilt files under %s", g_mods.size(), (g_dir + kSep + L"rpf").c_str());
    for (auto& m : g_mods) logf(L"  %s", m.first.c_str());
    g_looseRoot = g_dir + kSep + L"loose";
    if (GetFileAttributesW(g_looseRoot.c_str()) & FILE_ATTRIBUTE_DIRECTORY && GetFileAttributesW(g_looseRoot.c_str()) != INVALID_FILE_ATTRIBUTES)
        findLoose(false), findStream();
    writeServed();
    otherLoaders();
    // shortcut: a PC build is untested until there is one
    uint8_t* game = mappedGame();
    if (game && !g_done.exchange(true)) {
        const bool mappedFirst = game != reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
        logf(mappedFirst ? L"the game was mapped before the mods were loaded" : L"the game is this process's own executable (a PC build)");
        if (!mappedFirst && g_gameDir.empty()) {
            wchar_t exePath[MAX_PATH * 4] = {};
            DWORD n = GetModuleFileNameW(nullptr, exePath, MAX_PATH * 4);
            if (n > 0 && n < MAX_PATH * 4) {
                std::wstring p = normParts(exePath);
                size_t slash = p.find_last_of(L"\x5C");
                if (slash != std::wstring::npos) {
                    std::wstring exeDir = p.substr(0, slash);
                    size_t slash2 = exeDir.find_last_of(L"\x5C");
                    std::wstring exeDirName = exeDir.substr(slash2 + 1);
                    const bool native = _wcsicmp(exeDirName.c_str(), L"native") == 0;
                    g_gameDir = native ? p.substr(0, slash2) : exeDir;
                    g_exeFolder = exePath;
                    for (int up = native ? 2 : 1; up; up--) g_exeFolder.resize(g_exeFolder.find_last_of(L'\\'));
                    g_exeFolderOnly = true;
                    logf(L"game folder key (PC build): %s", g_gameDir.c_str());
                }
            }
        }
        install(game, true);
        return TRUE;
    }
    // The other layers load mods before they map the title image
    auto reg = reinterpret_cast<Register>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"));
    PVOID cookie = nullptr;
    LONG s = reg ? reg(0, onDll, nullptr, &cookie) : -1;
    logf(L"loader notification: %s", s == 0 ? L"registered" : L"FAILED");
    return TRUE;
}
