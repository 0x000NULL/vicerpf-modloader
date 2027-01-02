# vicerpf_mods

A mod for every Xbox layer. It makes GTA VI open rebuilt archives in place of its own, so mods don't need any change
to the game install.

Layers it has run under in the game (Xbox 1.0.2.1):

- larp: last on 2026-12-25 (the loader of v0.2.7, one loose file read). Before that 2026-12-23 (v0.2.6, new cars from
  loose files and a pack of their own, also after a save was loaded), 2026-12-21 (v0.2.5, a loose streamed model
  registered), 2026-12-20 (the header guard of v0.2.4, three rebuilt models read; the entry point left as it is) and 2026-12-19 (v0.2.2, vicerpf 0.7.0's release check: a mod installed from a zip, its three changed
  models read, no failed reads).
- VIctory-NVIDIA: 2026-12-16 (rebuilt texture stores read, 164 requests, none failed).
- VODKA: 2026-12-21 (0.8.1, the loader of v0.2.5, a loose streamed model registered; v0.2.4 crashed on the same file).
  Before that 2026-12-13 and 2026-12-19 (a rebuilt `common.rpf` opened in place of the game's).
- Coroq: 2026-12-25 (Coroq 1.5.1, the loader of v0.2.7, one loose file read, alone and together with ViceHook) and
  2026-12-26 (a rebuilt `data.rpf` read, with a newer loader than v0.2.7). Packs of their own and GTA V mods haven't
  been tried there. v0.2.6 and older can't find the game on Coroq.
- larp-more-better: 2026-12-25 (0.8.1, a rebuilt `data.rpf` and two loose archives read, no failed reads) and
  2026-12-26 (the same with 26 patches over all of `common.rpf`). The contributor of this support ran both, we haven't.
  v0.2.7 reads loose archives there, but a rebuilt one stops the title before its start screen. On 0.9.1 a
  rebuilt one stops the title on an assertion with v0.2.8, the contributor says. v0.2.10 has a change for 0.9.1. Nobody
  had run it on 0.9.1 yet when v0.2.10 came out.

darner, foxhound, GIMZZY's, Nerr and Kelvaroq load the title the same way as VIctory or larp, and the harness checks
the darner and larp forms on every push, but the loader hasn't been run in the game under them. GIMZZY's build runs
out of memory on our PC before it opens an archive, with or without mods. From 2026-12-18 on, vicerpf's in-game
checks run under larp only. ViceHook's
[docs/COMPAT.md](https://github.com/0x000NULL/vicehook/blob/main/docs/COMPAT.md) has the evidence files.

v0.2.11 finds the game folder when the title's exe is in another one and there's no layer to ask. Only the harness has
checked that, with a stand-in. We haven't run it under darner or VODKA Continued's Native renderer. The reporter of that
case ran their own version of the change in Native, and ours has more on top that they didn't run.

## Using it

You need [vicerpf](https://github.com/0x000NULL/vicerpf/releases) and the launcher you play with. Unpack vicerpf's
zip and open Command Prompt in that folder (type `cmd` in File Explorer's address bar). In PowerShell the
`%LOCALAPPDATA%` below doesn't work.

These steps use larp. For VIctory or darner, put `--layer victory` or `--layer darner` in place of `--layer larp`. For
VODKA, put `--mods` and the `mods` folder next to `vodka.exe` there: `--mods D:\VODKA\mods`.

1. Put the loader into the launcher's mods folder: `vicerpf mod loader --layer larp`. It asks first, downloads the
   release that vicerpf names and checks its SHA-256.
2. Install a mod: `vicerpf mod install D:\Games\GTA6 mymod.zip --layer larp`. `D:\Games\GTA6` is your game folder, the
   one with `game_scarlett_master.exe` in it.
3. Start the game like normal. `vicerpf_mods.log` in the mods folder says what the loader did.

To go back, run `vicerpf mod uninstall D:\Games\GTA6 mymod --layer larp`, or take `vicerpf_mods.dll` out of the mods
folder. The name can differ from the zip's: `vicerpf mod list --layer larp` shows it. The game's own files are never
changed.

You can also copy `vicerpf_mods.dll` from a
[release](https://github.com/0x000NULL/vicerpf-modloader/releases) into the mods folder by hand:

| Launcher | Mods folder |
|---|---|
| VIctory | `%LOCALAPPDATA%\victory\mods`, or `%VICTORY_HOME%\mods` if you set that |
| larp | `%LOCALAPPDATA%\larp\mods` |
| darner | `%LOCALAPPDATA%\darner\mods`, or `%DARNER_HOME%\mods` if you set that |
| VODKA | `mods` next to `vodka.exe` |
| Coroq | `%LOCALAPPDATA%\Coroq\mods` (v0.2.7 or newer) |
| larp-more-better | `mods` next to its `bin` folder (v0.2.8 or newer for rebuilt archives on 0.8.1; v0.2.8 stops with one on 0.9.1, and v0.2.10's change for that wasn't run there yet, see [What's been run](#whats-been-run)) |

Coroq needs v0.2.7 or newer. vicerpf 0.15.0 and newer download one that does, but we haven't tried `mod loader` with
Coroq's folder.
So for Coroq, get the DLL by hand. In Coroq, open the game's Mods tab and add it with "Add a mod...". If you copy it
into the folder instead, turn it on in that tab, because Coroq leaves a new file off. This step comes from Coroq's own
guide, we haven't tried it. Your loose files go in `%LOCALAPPDATA%\Coroq\mods\loose\<mod>`. One loose file has been
tried there with v0.2.7. One rebuilt archive has been tried too, with a test build made on the way to v0.2.8.

To try your own files:

1. Lay them out the same way the game has them, including nested archives:
   `mymod\common.rpf\data\version.txt`, `mymod\data.rpf\data\credits\credits.rpf\scroll_final\writing.zmt`.
2. Run `vicerpf mod init mymod --name mymod --game D:\Games\GTA6`. It writes the mod's `vicerpf-mod.json`.
3. Run `vicerpf mod install D:\Games\GTA6 mymod --layer larp`. Run it again after a change.

`vicerpf mod pack D:\Games\GTA6 mymod -o "%LOCALAPPDATA%\larp\mods\rpf"` does it without a `vicerpf-mod.json`. It
rebuilds each archive those files go into, once, with all of them. It starts from the game's own archives, so in the
archives it writes, the changes of your installed mods are gone, but `mod list` still shows those mods.
`vicerpf mod redeploy D:\Games\GTA6 --layer larp` brings them back. To undo a pack, delete the archives it wrote from
`mods\rpf`. A later `mod install` or `mod uninstall` that touches the same archive replaces or deletes the packed one.

## Building and releases

This repo was split out of [vicerpf](https://github.com/0x000NULL/vicerpf) on 2026-12-16, with its history. vicerpf
0.3.0 to 0.3.4 shipped this loader next to `vicerpf.exe` in their Windows x64 zips.

1. Build it: `cmake -S . -B build -A x64`, then `cmake --build build --config Release`.
2. Check it without the game, from a Command Prompt in this folder:
   `build\Release\harness.exe %CD%\build\Release victory-image-test.dll` (also with `larp-image-test.dll` and
   `darner-image-test.dll`). The harness needs the full path of the folder. CI runs the same on every push.
3. Push a release branch `rel-X.Y.Z`. The release workflow builds and signs `vicerpf_mods.dll`, writes its SHA-256 to
   `vicerpf_mods.dll.sha256`, attests both files with GitHub's build provenance and makes a draft release. Once that DLL
   has run in the game, put the tag `vX.Y.Z` on the same commit and publish the draft. Check a download with
   `gh attestation verify vicerpf_mods.dll --repo 0x000NULL/vicerpf-modloader`. From v0.2.5 on the DLL is also signed
   (Properties, Digital Signatures).

MinHook's license is in `THIRD_PARTY_NOTICES.md`.

## Which files get redirected

The game opens a file for reading. If its path below the game folder matches a file's path under `mods\rpf`, it
gets the rebuilt one. For example `G:\common.rpf` and `mods\rpf\common.rpf`, or `G:\.\data\ttdb\ui\ttdb_ui.ttpf` and
`mods\rpf\data\ttdb\ui\ttdb_ui.ttpf`. That covers archives, and the texture stores that `mod pack` rebuilds.

VIctory gives the title the game folder as a drive, so the whole path after the drive is compared. The store with the
same name in `pack\core_restofworld\data\ttdb\ui` is a different file. It doesn't get redirected. A path without a
drive is taken as relative to the game folder. The game opens a store twice, both times through `CreateFileW`. The
first time is as its DirectStorage file. The second is a plain handle that reads the header and chunk table and then
gets closed.

A mod can also add an archive the game folder doesn't have. The game asks for an archive's attributes before it opens
it, so the loader answers that from `mods\rpf` too, for the same paths. The stand-in check covers this. In the
game (under larp, 2026-12-22) props from two added archives drew.

The rebuilt files are listed once, when the loader is loaded. One of them might not open later, because an uninstall
or a rebuild removed or locked it while the game was running. Then the game is given its own file and the log says
so (`... did not open (error 2): the game's own G:\common.rpf is opened`).

A layer's `CreateFileW` may open the game's own paths (`G:\...`) and no others. Then a rebuilt file that is there doesn't
open through it (error 3), and the loader tries two more ways. Where Windows' `CreateFileW` is hooked too, it asks the
layer for the game's path, and the hook gives the layer the rebuilt file. The log says `so it was asked for` and the path.
If that isn't the rebuilt file, or there is no such hook, the loader opens it with Windows' own function, and the log says
`so it is opened through Windows' own function`. Only when that fails too does the game get its own file. This is checked
with a stand-in (`harness.exe --onlyg` and `--own`). It hasn't been tried in the game yet.

A layer with a drive of its own may do worse than refuse: it turns a path it doesn't know into one in its game folder and
opens the game's own file there, with no error. So the loader compares the file it gets with the rebuilt one (volume and
file index). If it's another one, the same two ways are tried, and the log says `the layer opens another file by that path`.
If Windows can't say, the file counts as the rebuilt one. This is checked with a stand-in too (`--byname`), not in the game.

An `.rpf` that is empty or starts with zeros, as a copy that stopped leaves, isn't used at all, and the log says so.

## Loose files

A mod can also be a folder of plain files that are not packed into anything: `mods\loose\<mod>\<mount>\<path>`.
Nothing gets rebuilt. The game reads them where it would have read its own.

- `mods\loose\mymod\common\data\version.txt` is read in place of `common:/data/version.txt`, which is inside
  `common.rpf`. Any of the game's mounts works the same way: `common`, `platform`, `update`.
- An archive the game mounts through a changeset (weapon metadata, the language archives) can't be loose. The game
  crashes at start, even with its own file. Put those in a rebuilt archive in `rpf\`. The log has a line for each
  loose `.rpf` under `platform` that is there at start.
- `mods\loose\mymod\g\common.rpf` is a whole file below the game folder. It's opened in place of the game's
  `common.rpf` the same way a rebuilt one in `rpf\` is.
- When two mods have the same file, the one whose folder name comes first wins and the log names the other. A file in
  `rpf\` wins over a loose one below the game folder.
- The loose folder is watched while the game runs. A second after it last changes, the loader reads it again, and
  files added, changed or taken out count for what the game opens from then on. What the game already read stays as
  it is until a restart. The game must start with a `loose` folder there, even an empty one. While the signature
  check is on, a loose `.rpf` that turns up later waits for the next start, since the game can't take it.

How: the game asks `fiDevice::GetDevice` which device holds a path before it opens it. The loader hooks that. For a
read of a path a mod has, it hands back a `fiDeviceRelative`, which is the game's own class for a folder mounted under
another name. It sits over the game's local disk device and points at the mod's folder for that mount. Every
other path, and every write, goes to the game as before. GetDevice, the local device, `fiDeviceRelative::FixName` and
its vtable are all found by pattern in the title. If one isn't found, loose files under the game's mounts stay off
and the log says so. Whole files below the game folder still work then.

Loose files don't need the signature switch, because they're read from disk and not out of an archive. The check
stays on unless a rebuilt archive or a loose `.rpf` needs it. The game's paths are 255 bytes at most, so a file whose
full path is longer is left out and logged. That goes for the streamed files below too.

A loose file is opened by its own path in the mods folder. A layer that takes the game's paths only refuses that, and VODKA
looks for one on a real drive G: in the game folder. Then the loader opens it with Windows' own function, and the log says
so (`so it is opened through Windows' own function`). This is checked with stand-ins (`--mapped-onlyg` and `--vodka`). It
hasn't been tried in the game, so the mods folder is safer on another drive than G: there.

Checked without the game in `test\` (`HARNESS_LOOSE=files`, `archive`, `rescan`, `stream` and `startup`). `harness.exe --title <folder>
<game_scarlett_master.exe>` checks the patterns against the real 1.0.2.1 title. It maps a copy with nothing in it
run, the way VIctory does. That needs the game files, so CI doesn't run it.

## Loose streamed files

Models, texture dictionaries, archetype files (`.ztyp`), map files (`.zmap`) and the other files the game streams go
in `mods\loose\<mod>\stream\`, in any folders below it. A file there with the same name and type as one in the game's
archives is used in its place. A file no archive has is added, so the game can stream it by its name. A new prop
needs both its model and an archetype for it in a loose `.ztyp`.

A loose resource is its 16-byte `RSC8` header and then the entry, not compressed. `vicerpf cat --loose <entry>` writes
one from the game's files, and `vicerpf mod pack --loose` writes the changed ones of a mod (a model from its `.glb`, an
archetype file from its `.xml`). The loader checks the header at start and leaves out a file whose header doesn't
match its length. Compressed forms don't load: a deflated `.ztyp` crashed the game.

A file the game can't use is left out, and the game keeps its own. The log says `not used` and why:

- the file is empty
- the game's file is a resource and the loose one is a plain file, or the other way around. An entry saved without
  `--loose` looks like that. So does a copy that lost its start. A new name isn't checked for this, because there is no
  file of the game to compare it with. A name the game has only in a pack it opens after the start-up packs counts as new
  here, so check those files yourself
- the game refused it, because it was made for another version of the game. A new name is `not added` then

How: the game registers each streamed file of an archive with `RegisterStreamingFile(out, handle)`. The loader puts
every loose file into the game's raw streamer first, the way the game's own one-file registration does. The game then
says each file's type, its 32-bit hash and the 64-bit key of its name. When an archive registers a file of the same
type and hash or key, it gets the loose file's handle instead. Archives give their models no 32-bit hash, so models
match by the key. A loose file that no archive has is registered when the game has registered all its start-up packs, so
a game file of its name in those packs is replaced. Before the start-up packs, a new file can still go in by the
2 second rule below. The loose file is used then too. In a pack the game opens later, its file of that name
is left out and the loose one stays. The game reads the cars after that, and it drops a car whose model
isn't registered yet. A type the start-up packs have no file of waits until the game has registered one, and then none for
2 seconds. The functions and the raw streamer are found by pattern. If one isn't found, streamed files stay off and the
log says so. Without the start-up packs' function they still work by the 2 second rule, but a new car's model comes too
late. A loose file is registered once: when the game brings a file of its name again, in a later pack or when a save is
loaded a second time, it gets the index it had. The game may drop the file before that load. Then a loose file that was
added as new goes in again when the start-up packs are in, and one that replaced a game file goes in again when the game
brings that file. For this the start-up packs' function and the lookup of the game's file lists have to be found, and the
log says so if one wasn't. In the game (under larp, 2026-12-22 and 2026-12-23) new cars spawned
and drove, also after a save was loaded. The game kept the loose files in the load whose log we checked, so putting
dropped files back has only been seen in the test harness.
Nothing in the game asks for an archetype file that no archive has. So when a session loads, right after the game asks for
its own permanent `.ztyp` files, the loader asks for each new loose one the same way and tells the game to keep its
models. The log says `asking the game to load it`. It does this each time the game runs that step, and leaves out a
`.ztyp` that replaces one of the game's. The two functions are found by pattern. If one isn't found, the log says
`a new .ztyp isn't loaded by itself` and the rest works as before. In the game (under larp, 2026-12-30) a new prop
spawned by its name, and again after a save was loaded once. The loader had asked only once, before that load. It is for
props and other models you spawn by name. A map in a pack that needs an archetype file wants it in the same pack.
Streamed files are read once, at start. When two mods have a file of the same name, the first mod's is used.

In the game (1.0.2.1 under larp, 2026-12-18): a sign replaced by a loose copy three times its size drew at that size,
and a new prop, a model and its archetype added loose, spawned under its own name.

## Patched ranges

A change of a few bytes inside a very large file needs no copy of it. `mods\loose\<mod>\patch\<file>\<any name>.bin`, with
`<file>` its path below the game folder (`patch\levels.rpf\water.bin`), holds new bytes for one range of that file. The
game opens and reads its own file, and the loader puts the new bytes over the ones just read. Nothing on disk changes.

A `.bin` is a 40-byte header (little-endian) and then the new bytes:

| Offset | Type | What |
| --- | --- | --- |
| 0 | 8 bytes | `VPATCH01` |
| 8 | u64 | where the range starts in the game's file |
| 16 | u64 | the size of the game's file |
| 24 | u32 | the length of the range, 64 MB at most |
| 28 | u32 | 0 |
| 32 | u64 | FNV-1a 64 of the game's bytes in the range |

`tools/makepatch.py` makes them (Python 3, nothing else to install):

```
python tools/makepatch.py diff <game's file> <changed copy> <folder>
python tools/makepatch.py range <game's file> <offset> <new bytes> <out.bin> [--zlib <room>]
python tools/makepatch.py check <game's file> <file.bin>...
```

`diff` compares a changed copy of the same size with the game's file. `range` needs no copy, and with `--zlib` it
compresses a block to exactly the size the game's one has. If zlib can't do that, it uses Zopfli where that is
installed (`pip install zopfli`). `check` says whether the loader would take a patch, overlaps with others aside.

The new bytes replace the old ones one for one, as the file holds them. For a compressed entry that means the compressed
block, whose stream must be exactly as long as the old one, with no zeros after it. The game stops over any other. At start
the loader checks each patch against the game's file. One made for other bytes is left out, and the log says why. So is one
that starts at a compressed block and whose own block doesn't take the same number of bytes, or doesn't unpack to the same
number. The blocks right after it in the range are checked too. A patch that starts inside a block can't be checked this
way, and that is what `diff` makes most of the time. The log then says `no compressed block checked`, and the patch is used.
Where two patches overlap, the first
mod's is used. A rebuilt file in `rpf\` or a whole one in `g\` is opened instead of the game's, so patches for that file
do nothing. Patches are read once, at start.

The log says `ready` for each patch taken and `used` for its first 20 reads. What it can't do:

- A handle the loader didn't see opened, such as one that another process duplicated into the game, reads the game's bytes
  until its write time is asked for (below). The game's own duplicates (`DuplicateHandle`) are followed.
- 4,096 open handles of patched files are followed at a time. One more reads the game's bytes, and the log says so.
- With an overlapped read that has no event, another thread waiting on the file handle itself can wake just before the new
  bytes are in. The thread that made the read, events, callbacks and completion ports are told only after.
- Reads through a file mapping aren't seen.
- A handle that can write reads the game's bytes.
- `CancelIoEx` for one overlapped read doesn't find a read that touches a patch: that read finishes as if the cancel came
  too late.

An asynchronous (overlapped) read that touches a patch is made without the game's event, callback or completion port, and
waited for. The new bytes go in, and then the game is told in the way it asked for. Other reads aren't held up.

VODKA keeps unpacked blocks in `dstorage` in its cache folder, under the file's name, size, write time and offset, and uses
them without reading the archive. A block kept from before would hide a patch. So the loader gives a patched file another
write time, by 1 second to 194 days earlier, which follows from its patches. It does this in `NtQueryInformationFile`, and
the file itself isn't changed. Only a handle whose reads are patched, or that can't read, is given that time, as a block of
the game's own bytes kept under it would hide the patch from then on. A handle that the loader didn't see opened is followed
from the moment it is asked for its time. One that can't be, or that can write, gives the real time. Blocks kept without the patches, or with other ones, aren't found then. The cost is that none
of the file's kept blocks are used, so they are all unpacked again. In a cache that is at its size limit (8 GB) VODKA kept no
new ones, so that happens in every session. A cache folder of its own for the patched setup avoids it.

In the game (1.0.2.1 under VODKA, 2026-12-23): four ranges of `levels.rpf`, in `water.zmt` and `carparks.zmt`, were all
used, with the game's own blocks of three of them in the cache. A read-only scan of the game's memory found the new values
and none of the old. Under larp (2026-12-25 and 2026-12-27) one patch of `water.zmt` was used, see
[What's been run](#whats-been-run). The check of compressed blocks is in v0.2.8. In the run of 2026-12-27 it checked that
patch and let it through. No patch that it refuses has been tried in the game yet.

`makepatch.py` was changed after the patches for these runs were made. The way it now fills a compressed block to the exact
size has only been checked offline. No patch it made that way has been run in the game yet.

## For plugins

`vicerpf_mods.dll` exports the loose streamed files the game registered, so a plugin can list them. ViceHook uses it
to list the custom clip dictionaries (type 67). Get it with `GetProcAddress(GetModuleHandleW(L"vicerpf_mods.dll"),
"vicerpf_stream_files")`. A loader older than this export gives null.

```c
struct vicerpf_stream_file {  // 280 bytes, x64
    char     name[256];  // offset 0: the file name without folder or extension, UTF-8, 0-ended (cut at 255 bytes)
    uint32_t hash;       // 256: the game's 32-bit hash of the name (0 for a model: the game keys those by key)
    uint32_t type;       // 260: the game's streaming type (67 a clip dictionary)
    uint64_t key;        // 264: the game's 64-bit key of the name
    uint32_t index;      // 272: the streaming index the game reads it by
    uint32_t flags;      // 276: 1 it replaced a game file of its name, 2 it was added as new (3: added, then a game file of its name came)
};
uint32_t vicerpf_stream_files(struct vicerpf_stream_file* out, uint32_t max);
```

It fills up to `max` records into `out` and returns how many files there are, so `max` 0 counts them. It can be
called from any thread at any time. It lists only files the game has registered, so it gives 0 before that. A file
refused at start, or one still waiting to be added, isn't listed. When the game drops files at a save load, their old
indexes are listed until its start-up packs are in again, so read the list after the load, not during it. If the log says
the start-up packs' function or the streaming stores' lookup was not found, an old index stays until the game registers
the file again. Check the size is 280 before you read records, and refuse a loader with another layout.

## The log

`mods\vicerpf_mods.log` lists the rebuilt files it found, the hooks and each redirect. It also lists every `.rpf`
and `.ttpf` the game opens (the first 400).

Keep one copy of the loader in the mods folder. From v0.2.5 on, a second copy under another name does nothing and writes
`mods\vicerpf_mods-second-copy.log` to say so. A copy of v0.2.4 or older doesn't know to stand down: it hooks the game
again beside the new one and starts this log over. Delete old copies, whatever they are called.

It also records every read of a rebuilt archive, with its offset and length (the first 200,000). It hooks
`NtReadFile`, which `ReadFile` calls, so it sees larp's DirectStorage reads too: larp opens the files through the
title's `CreateFileW`, gives each read a handle of its own with `ReOpenFile` (hooked, so the new handle counts as
the file's), and reads with `NtReadFile`. `vicerpf mod reads <game folder>` turns those into the
entries the game read. It names the ones mods changed. It doesn't see VIctory's DirectStorage reads. VIctory serves
those with `NtReadFile` on handles it reopens itself, and resources are read that way. To log them, run the game with `victory play ... --set VICTORY_DSTORAGE_LOG=<file>`.
That records every request: file, offset, source size, destination size, options, result. A zlib request has to end
inside its source bytes and fit the destination.

## How it hooks

VIctory maps the title image. The loader sees that with `LdrRegisterDllNotification`. VIctory then resolves the
title's imports and calls its entry point. VIctory's copy has its entry point and import directory cleared. So the
loader reads both from the original `.exe` named on the process command line. It reads the command line from the
PEB, because the title's `GetCommandLineW` is VIctory's and returns the title's own. A hook on the entry point runs
once the imports are bound. It hooks the `CreateFileW` and `CreateFile2` that the title imports. Those are VIctory's
own, and its DirectStorage `OpenFile` goes through them too. When there are rebuilt files, it also hooks the
`GetFileAttributesW` and `GetFileAttributesExW` that the title imports. The command line is split by hand, because shell32's
`CommandLineToArgvW` returns nothing during a DLL load notification.

darner and larp, and the forks of each, do the same thing. They map a copy of the title with its entry point and
import directory cleared, as `darner-image-*.dll` and `larp-image-*.dll`. They load the mods first, bind the original
import slots, and call the entry point themselves. larp's DirectStorage `OpenFile` calls its own `CreateFileW`, which
is the one the title imports. A layer that renames the copy is still found. The loader also knows the title by its
CodeView record, `game_<platform>_master.pdb`.

The title can also be mapped and bound before the loader is loaded. So the loader first goes through the modules that
are in the process already. If one of them has that record, it hooks right away and doesn't wait for a new one. Coroq
needs this, because it maps the title before it loads the mods. The harness checks this with a stand-in: `harness.exe
--mapped`. The title can be the process's own exe too. larp-more-better 0.9.1 runs it that way, and a PC build would do
the same. `harness.exe --own` checks that with a stand-in exe, in the game folder and in a folder of its own.

larp-more-better 0.8.1 maps the title first too, and its DirectStorage opens the archives itself, through Windows'
`CreateFileW` and not the one the title imports. With the title's hook alone it read the original archive at the
rebuilt one's offsets: a zlib chunk failed and the title stopped on an assertion. 0.9.1 does the same with the title as
its own exe, and v0.2.8 didn't cover that. So where the title is there before the mods, Windows' `CreateFileW`
(kernelbase) is hooked too when there are rebuilt or patched files, and so is its `CreateFile2`, which doesn't go through
the first one. Both redirect the same paths and follow the handles of patched files. Only a path below the game folder counts, so a store of the same name in a pack, or an archive of the
same name in another folder, is opened itself. The title's exe doesn't always say which folder that is: 0.9.1 keeps its
exe in one folder and opens the archives from another. So the loader opens `G:\common.rpf` and `G:\appdata0.rpf` through
the layer's own `CreateFileW` and looks at which folder they come from. Both have to come from the same one, and the
log names it (`the layer opens the game's files from`). If they don't, the log says the folder `can't be told`. Then the
folder of the title's `.exe` on the command line counts, and with none there, opens straight through Windows by a full
path are left alone. VODKA Continued's Native renderer also runs the title as its own exe from a folder of its own, but
there the title's `CreateFileW` is Windows' own, so there's no layer to ask. The folder is then taken from the first
`appdata0.rpf` or `common.rpf` the game opens, if that folder has both and isn't in the mods folder. The log says `the
game opens its files from`. When the exe's own folder has both, that folder counts and nothing is taken from the opens. The title's `CreateFileW` is
Windows' own when its import is kernelbase's or kernel32's, and a game folder on a drive Windows knows by another letter
works the same way.

An open that comes through the Windows hook is named `open (Windows)` in the log. For a path that isn't the game
folder's, the log says `left alone`, for the first 20. `harness.exe --mapped` checks both. Under Coroq 1.5.1 the rebuilt
archive was opened through the title's `CreateFileW` only, so this hook redirected nothing there.

A launcher can also load the mods first and still open the archives itself, straight through Windows. Windows' functions
aren't hooked there, so it reads the original archive at the rebuilt one's offsets. Set `VICERPF_MODS_WINDOWS=log` before
you start the launcher to see if yours does. It changes no open. The log then has one line for each archive of the game's
that was opened that way although a mod has one for it, with the module that opened it (`open (Windows) ... by ...: the
game's own file, and a mod has one for it`). With `VICERPF_MODS_WINDOWS=on` those opens get the rebuilt files, as they do
where the title is there first. Without the setting nothing is hooked there. Three limits: only opens after the title's
start-up are seen, only the first 50 paths are logged, and a launcher that calls `NtCreateFile` itself isn't seen.
`harness.exe --windows` checks the setting left out, `log` and `on` with a stand-in. It hasn't been tried in the game
yet.

With no layer to ask, a redirected open is `open` with `->` below it, and any other is `open` alone. Where the import is
kernelbase's there is only the title's own hook, so the log has neither of those two lines. Two limits there: what the game opens by a full path before the
first `appdata0.rpf` or `common.rpf` is its own file, and the `patch` files aren't used (`the game folder isn't known`).

The hook doesn't go on the entry point's own bytes. The title's entry point is MSVC's `mainCRTStartup`: `sub rsp,28h`,
a call, `add rsp,28h`, then a jump on to the C runtime's start-up (0x56A1EC8 jumping to 0x56A1D54 in 1.0.2.1). The
loader hooks that start-up and leaves the 14 bytes at the entry point as they are. Other loaders check those bytes
before they hook the entry themselves: bbc-mods' `xinput1_4.dll` loaded nothing when they had changed. An entry point
of any other shape is hooked as before. This comes from VicePeds' patch to the loader (MIT, see
`THIRD_PARTY_NOTICES.md`); thanks to VicePeds for finding it.

Another loader can hook `RegisterStreamingFile` before this one does. The function then starts with a jump, so its usual
bytes aren't found. The loader now looks for the rest of the function, puts its hook on top of the other one, and both
get every call. The log names the other file: "RegisterStreamingFile was hooked before this loader, by ...". It works for a
5-byte `E9` jump and a 14-byte `FF 25` one. The harness checks both. In the game we have tried the `E9` one, under larp
with hooks of our own, not with another loader's.

A mods folder on a real drive G: is meant to work under VODKA too. The harness checks it with a VODKA stand-in (a
drive G: and VODKA's path rewrite). The loader has run in the game under VODKA, but not with the mods folder on a drive
G:. The title opens its own files as `G:\...`, and VODKA's `CreateFileW` turns every `G:\` path into one below the
game folder, so a rebuilt file on drive G: wasn't found (error 3). A rebuilt file on drive G: is now opened with Windows' own `CreateFileW`, by the drive's volume path
(`\\?\Volume{...}\`) when it has one. Rebuilt files on other drives still go through the title's `CreateFileW`, as
before. This also comes from VicePeds' patch.

A damaged or cut-off `.exe` on the command line doesn't stop the game. The loader checks the headers it reads from it
(the `MZ` and `PE` signatures, and that the 64-bit header is inside the file) and guards the read. If they don't hold,
it hooks nothing, logs "the executable's headers do not read: nothing hooked", and the game runs on its own archives.
Before, such a file faulted inside the DLL notification, before the title started. The guard also follows VicePeds'
patch.

## The archive signature

Mounting an archive checks chunk 6 unless bit 0 of the mounting device's flags is set (`mov al,[rdx+8]; test al,1;
sete dl; jmp <open>`, 0x1408EC200 in Xbox 1.0.2.1). If the check fails, the open fails. The game then stops in System
Init on an assertion (`int3`). A rebuilt archive keeps the old signature, which doesn't match anymore. So the loader
finds those bytes by pattern in the original executable. It changes `sete dl` to `xor dl,dl` in memory before the
title starts. After that no archive's signature is checked until the game closes. Nothing on disk changes.

Since v0.2.0 it leaves the check on when it can. vicerpf writes an archive in place when every change keeps its
entry's size: the table of contents doesn't change, so the signature still holds. It lists those archives in
`rpf\vicerpf-signed.txt`, each with its size and write time. When every rebuilt `.rpf` in the folder matches its
line, the loader leaves the check alone and logs `signature check left on`. Otherwise it patches the check as
before and logs which file needed it (not listed, or changed since). Texture stores carry no signature, so they
don't count. `VICERPF_MODS_SIGNATURE=on` or `off` overrides it.

When the check is already off (VIctory's `VICTORY_TITLE_PATCH` can patch the same bytes, and so can another
loader), the log says so instead of reporting unexpected bytes. When ragetools' `or_loader.dll` is in the same
folder, the log says so too: it serves the mods in the game's own `mods` folder, and where one of them changes a
file a rebuilt archive holds, the game reads or_loader's. `vicerpf mod list --game` names those files.

## The list of files

At each start, and when the loose folder changes, the loader writes `vicerpf_mods-files.json` beside itself. It lists
every file of the game that a mod here changes, and the mod. Another loader or a mod manager can read it and say when
two mods change the same file.

```json
{
  "schema": "served-files/1",
  "loader": "vicerpf_mods.dll",
  "files": [
    { "file": "data/common/data/version.txt", "mod": "better signs" },
    { "file": "files/data/ttdb/ui/hud.ttpf", "mod": "better signs" },
    { "file": "stream/prop_bench.zdr", "mod": "benches" }
  ]
}
```

`file` is in lower case with `/` between its parts. It starts with where the game finds the file:

- `data/<name>/` is inside one of the archives in the game folder: `data/common/data/version.txt` is `data/version.txt`
  in `common.rpf`, which the game opens as `common:/data/version.txt`.
- `files/` is a file in the game folder, or deeper inside one of its archives.
- `stream/` is a loose streamed file, by its name.

`mod` is the mod's folder in `loose`, or the name vicerpf installed it under. It's left out when the loader only knows
that the file was rebuilt. Where two mods here have the same file, only the one the game gets is listed. When several
mods patch parts of one file, the game gets all of them, but only the first mod is named. A rebuilt
archive's own changes are listed when vicerpf installed them: it writes them to `vicerpf\files.txt` in the mods folder.
A streamed file the game refuses later is still on the list; the log says it was refused.

When the loader can't find the game's functions for loose or streamed files, it turns those off and takes them off the
list. When it can't read the game's headers, it hooks nothing and the list is empty. Files stay on the list when only
patches are turned off, or when the hook for streamed files or on the game's start fails. The log says it then.

## What's been run

All of this is Xbox 1.0.2.1. The first four entries are under VIctory, the next seven under larp, then
two under Coroq and three under larp-more-better. The larp-more-better ones are the contributor's, the others are ours.

- 2026-12-01: a rebuilt archive with one changed ordinary file (`data\version.txt`) loaded. The details are below.
- 2026-12-02: two launches crashed on resources written by the old writer (vicerpf up to 0.2.1). A later launch that
  day, with data.rpf, audio.rpf and textures.rpf rebuilt by the current writer, ran for about 13 minutes with 813,549
  DirectStorage requests, and none failed. The game read the rebuilt text table, PSIN file and texture dictionaries,
  and drew a texture that was edited while it ran. [Mods](https://github.com/0x000NULL/vicerpf/blob/main/docs/REFERENCE.md#mods) has the
  details and what wasn't shown.
- A fourth launch, on archives rebuilt by `mod install` of two mods, stayed on the start screen because the screen
  was locked. It had 9,767 requests and none failed, and both mods' texts and the edited PSIN values were in the
  game's memory.
- A fifth launch (2026-12-02 23:01 to 23:12), on data.rpf, audio.rpf and textures.rpf rebuilt by `mod install` of two
  mods, had 132,873 requests and none failed. The mods' edited labels and the textures made from PNG (zlib chunks,
  from the pack `mod install` made) were on screen in the pause menu. The XML-made PSIN file was read whole and its
  edited values were in the game's memory. The mods folder was the way it had been after uninstalling both.
- 2026-12-20, under larp (13:08): the loader of ebf5d2c with V10's billboards rebuilt, and a stand-in plugin of ours
  that reads the title's 14 entry bytes the way bbc-mods' `xinput1_4.dll` does. The bytes matched the game's own as
  the image mapped and 5, 30 and 60 s later, and the start-up they jump to was hooked ("entry point at ... left as it
  is; the start-up it goes on to, at ...: MH_OK"). The game read all three rebuilt models.
- 2026-12-20, under larp (13:44): the loader of d8008a2 (with the guard on the `.exe`'s headers) and V10's billboards
  as sized resource files. The entry point was left as it is, and the game read and drew all three rebuilt models.
- 2026-12-22 and 2026-12-23, under larp: the loader of v0.2.6. A new car whose model is a loose file was in the game's
  car list. With v0.2.5 the same files left it out. New cars spawned and drove, also after a copied save was loaded with
  the loose files in place. Props from two archives the game folder doesn't have drew with an earlier build of it
  (02bcb47).
- 2026-12-25, under larp: the loader of fce91c7 (v0.2.7's code), one start. One loose file, the game's `water.zmt`
  with one height changed from 28.691 to 35.691. The game had the changed height.
- 2026-12-25, under larp, on a copied save: v0.2.7 with the patched ranges, one start. One patch of `levels.rpf` changed
  seven heights in `water.zmt`. The game was asked for one of them and gave 35.691 instead of 28.691. The log said `ready`
  and `used`, and five places the patch doesn't change had the game's own heights.
- 2026-12-25, under larp, on a copied save: v0.2.7 with the change for a hooked `RegisterStreamingFile`, one start. Two
  plugins of our own hooked the function too, one before the loader and one after it. One new model and one replaced one
  from `loose` were registered, and the new one spawned. The game's own model did too.
- 2026-12-27, under larp, on a copied save: the signed v0.2.8, one start. The patch file was the one
  of 2026-12-25. The log said one compressed block was checked, and the game gave 35.691 for the changed height and its
  own for five others. One new and one replaced prop from `loose` spawned, with one plugin's hook below the loader's and one
  on top of it.
- 2026-12-25, under Coroq 1.5.1, built from its source: the same loader and the same loose file. There were three starts:
  without the loader, with the loader alone, and with the loader and ViceHook. With the loader the game opened the loose
  file and had the changed height, both times. It closed normally each time. The loader and the `loose` folder were in
  `%LOCALAPPDATA%\Coroq\mods`. We started Coroq directly and named the DLL in its `COROQ_MODS` setting, and Coroq loaded it
  as a normal mod. So its own launcher and its Mods tab haven't been tried. Packs of their own and GTA V mods haven't been
  tried on it either.
- 2026-12-26, under Coroq 1.5.1, built from its source, on a copied save: a build newer than v0.2.7, with the Windows
  `CreateFileW` hook. `data.rpf` was rebuilt with four changed texts. There were two starts, without the loader and with
  it, and both reached the world and closed normally. With the loader the game opened the rebuilt archive twice, both
  times through the title's own `CreateFileW` and not through the new hook, and the changed texts were in its memory.
  Nobody looked at them on the screen. So this run shows that a rebuilt archive loads under Coroq. It doesn't test the
  new hook, and we didn't run v0.2.7 with a rebuilt archive there.
- 2026-12-25, under larp-more-better 0.8.1, on a copied save, run by the contributor and not by us: `data.rpf` rebuilt
  by `mod pack` with one longer text, so the entries after it moved, and two loose archives in story000. With the
  Windows `CreateFileW` hook the game loaded into the world and stood there for 90 s, and no DirectStorage request
  failed. With v0.2.7 and the same files two requests on `data.rpf` failed (zlib) and the title stopped before its
  start screen. With v0.2.7 and only the two loose archives it loaded into the world and read both. Nobody looked at
  the changed text on the screen.
- 2026-12-26, under larp-more-better 0.8.1, on a copied save, run by the contributor and not by us: the version whose
  hook also follows patched files opened through Windows' `CreateFileW`, with a rebuilt `data.rpf`, two loose archives
  and 26 patches that cover all of `common.rpf`. The game loaded into the world and stood there for 90 s without a
  failed read, and the log says `used` for all 26 patches. The patches held the same bytes as the game's file, so
  nothing visible changed. The version before wasn't run with them, so it isn't known how many reads it would have
  missed.
- Reported on 2026-12-28, under larp-more-better 0.9.1, run by the contributor and not by us: a rebuilt `common.rpf`. v0.2.8 read the
  original file at the rebuilt one's offsets, a DirectStorage request went past the end of the file and the title stopped
  on an assertion. With the contributor's own version of the fix 164 reads came from the rebuilt archive and none failed.
  Their log also shows the archives being opened from another folder than the one the exe is in. The version here, in
  v0.2.10, matches paths more strictly than theirs and looks for that folder. It hadn't been run on 0.9.1 when v0.2.10 came out.

For the run of 2026-12-01, with a rebuilt `common.rpf`, the log shows

```
archive signature switch RVA 0x8EC200
archive signature check off at 00007FFB4AA3C200
entry point at 00007FFB4F7F1EC8: MH_OK
CreateFileW at 00007FF66BA23440: MH_OK
open G:\common.rpf
  -> C:\Users\...\AppData\Local\victory\mods\rpf\common.rpf
open G:\movies.rpf
...
```

and the game mounted every other archive after it and ran for about ten minutes. (It then ran out of memory, which
unmodded runs on that machine also do.) Without the signature switch, the same archive stopped the game one second
in. The game used the changed entry. A read-only scan of its memory a minute in found
`Americas XboxSeriesX Master (LLVM) 930.048.020-vicerpf-mod` (its build string) and a `Game Version Ext` of
`930.048.020-vicerpf-mod`. That text doesn't exist anywhere on disk except compressed in the rebuilt archive. (The
version isn't shown on screen.)

## Tests

The stand-in check is in `test\`. With `game` as the current folder, the harness opens `common.rpf` (also as
`C:common.rpf`, a path with a drive), `other.rpf`, `.\data\ttdb\ui\x.ttpf` and `pack\p\data\ttdb\ui\x.ttpf` through a
DLL named `victory-image-test.dll`. What it checks:

- the first one and the store have to read the rebuilt copies
- the others have to read their own
- `gone.rpf`, whose rebuilt copy is removed after the loader listed it, has to read the game's own
- `GetFileAttributesW` and `GetFileAttributesExW` have to give the rebuilt copy's attributes, size and times, also for
  `added\new.rpf`, which only the mods folder has. For a file that is nowhere, a folder and the game's own files they
  have to give what Windows gives, with its last error. None of it may be logged as an open
- `third.rpf`, whose rebuilt copy is empty, has to read the game's own or the loose one
- the stand-in's copy of the signature switch has to be patched; with `HARNESS_SIGNED=all`, which lists the
  rebuilt archives in `rpf\vicerpf-signed.txt`, it has to be left as it is, and with `HARNESS_SIGNED=stale`
  (a line with another size) patched again
- with `HARNESS_LOOSE=stream`, `vicerpf_stream_files` has to list the replaced and the added file, with their flags,
  type, key and index, and keep to `max`. An empty file, a plain file over a resource and a resource of another
  version have to be left out, with the game's own registered. Then the stand-in drops every file, as a save load may:
  each loose file the archive brings again has to get a new index, also when something else took its name first
- with `HARNESS_LOOSE=startup`, the same files come in through the stand-in's start-up packs' function, and the new
  one has to be registered when it returns. After a drop, a file added as new has to come back even if the archive that
  also had one of its name doesn't. With stores that answer for no name, the files have to stay listed, each
  has to keep its index, and a new one isn't added twice
- with `HARNESS_OTHER=near` or `far`, the harness hooks `RegisterStreamingFile` before the loader does, with an `E9` or
  an `FF 25` jump. The same files have to be registered, and the harness's hook has to see each of them
- the stand-in's entry point (`test\entry.asm`, in the title's shape) has to keep the bytes its file has, and the
  start-up it jumps to has to be hooked instead
- with `--vodka`, the folder is made drive G: and the title imports `CreateFileW` and the two attribute functions from
  `fakevodka.dll`, which sends every `G:\` path below the game folder, as VODKA's `CreateFileW` does: `G:\common.rpf`
  has to read the rebuilt copy on G:, and its attributes have to be that copy's.
  It's skipped where G: is in use already, and CI requires it to pass
- with `--onlyg`, the title's `CreateFileW` takes `G:\` paths and no others, and the mods folder is on a real drive.
  `common.rpf` and an archive only the mods folder has have to read the rebuilt copies, opened with Windows' own function.
  One that is deleted while the game runs has to read the game's own, and only then may the log say so. `--own` has the
  same layer with Windows' `CreateFileW` hooked, where the layer has to be asked for the game's path first, and one that
  looks at the rebuilt file but gives the game's own, which has to be noticed. It also has opens by Windows' `CreateFile2`,
  a title that imports kernel32's `CreateFileW`, and a drive letter made for the game folder
- with `--byname`, that layer turns any path into one in its game folder instead, so it opens the game's own `common.rpf` for
  the rebuilt one's path. The rebuilt copy has to be read, and the log has to say that another file came back
- with `--mapped-onlyg`, `--mapped` runs with the layer that takes `G:\` paths and no others. The loose file has to
  be read there too
- with `--windows`, the mods are loaded first and a launcher opens the archives straight through Windows, by `CreateFileW`
  and by `CreateFile2`. Without `VICERPF_MODS_WINDOWS` it has to get the game's own files, and nothing is hooked. With `log` it has to
  get the same ones, with one line for each path and none for the title's own opens. With `on` it has to read the rebuilt
  and the patched file, and another folder's `common.rpf` has to stay itself
- with `--badexe`, a copy of the stand-in with its `e_lfanew` far past the file's end is the `.exe` on the command
  line: the loader has to hook nothing and say so, and the title has to read its own `common.rpf`. v0.2.3 crashes
  here
- with `--twice`, a second copy of the loader is loaded under another name: it has to do nothing and say so in
  `vicerpf_mods-second-copy.log`, the first copy's log has to keep its start, and `common.rpf` has to read the
  rebuilt copy
- with `--types`, the stand-in loads a session, and the loader has to ask it for the one new `.ztyp`, with its streaming index,
  after the game asked for its own. It has to do so again at a second load, and with the new index after the game dropped its
  files. A `.ztyp` that replaces the game's, one a later pack has too, a new model and a file that isn't registered any more
  must not be asked for. With `--types-off`, the stand-in has no such request function: nothing is asked for and the log
  says so. With `--types-late`, the first `.ztyp` of the game comes after the start-up packs, and the new one has to be
  asked for in that load already
- with `--patch`, reads of a patched file at every offset and length, one after another and through a reopened handle,
  have to give the new bytes. The file on disk and a file without a patch have to stay as they are, and a patch that
  overlaps another, was made for other bytes or isn't a patch file has to be refused. So has one whose compressed block is
  shorter than the game's, damaged, or of another unpacked size. The patched file has to have
  another write time, the same by every way of asking, and other files their own. Overlapped reads, cached and straight
  from the disk, have to have the new bytes when their event, file handle, callback, completion port or thread pool says so.
  A read whose file is closed meanwhile has to be told of too. Duplicated handles have to read the new bytes, and another
  file that gets a closed handle's value has to keep its own bytes and write time. A handle has to have the other write time
  and the new bytes, or neither: also one the loader didn't see opened, one that can write, and one more than it can follow.
  Handles closed by `NtClose` have to make room for others. Threads that read one opening from its own position have to
  get each part of the file once, with the new bytes in their place, and never the game's bytes of a patched range when
  another thread moves that position
- `python test/inflate_check.py <harness.exe>` compares the loader's unpacker (`inflate.h`) with Python's zlib, on good, cut
  and damaged streams. Both have to say the same of each one

The second argument names the stand-in the way another layer names the title (`larp-image-test.dll`,
`darner-image-test.dll`). A third argument, `<folder>\game\title.exe`, checks the original-executable path too. The
harness copies the stand-in there. The loader reads the title's layout and game folder from it. The files are also
opened by their full paths (`C:\...\game\common.rpf`, `\\?\C:\...`), the way Larp and VODKA open them. CI runs all
six.

## Build

You need Visual Studio 2022 and CMake 3.21+:

```
cmake -S . -B build -A x64
cmake --build build --config Release
build\Release\harness.exe %CD%\build\Release     # PASS: common.rpf read MOD (with a drive MOD), other.rpf read OTHER, the store read STORE, the pack's store of that name read PACKSTORE, a rebuilt file removed after load read GAMEGONE, signature check off
build\Release\harness.exe %CD%\build\Release larp-image-test.dll %CD%\build\Release\game\title.exe     # ...; by full path: common.rpf read MOD, the store (\\?\) read STORE, the pack's store read PACKSTORE
```
