"""Makes the .bin files of a mod's patch folder: new bytes for ranges of the game's own files (README, "Patched ranges").

    python tools/makepatch.py diff <game's file> <changed copy> <folder>
        one .bin for each range where the two differ. They have to be the same size.
    python tools/makepatch.py range <game's file> <offset> <new bytes> <out.bin> [--zlib <room>]
        one .bin that puts the file <new bytes> at <offset>. With --zlib the bytes are compressed first, to a stream of
        exactly <room> bytes, the size the block has in the game's file. Zopfli is used for a block zlib can't get
        small enough, where it is installed (pip install zopfli).
    python tools/makepatch.py check <game's file> <file.bin>...
        whether the loader would take each .bin for this file. It doesn't look for overlaps between them.
A .bin that starts at a compressed block has to hold a block of the same length and unpacked size, as the loader refuses
any other.
    python tools/makepatch.py selftest

Offsets and sizes are decimal, or hexadecimal with 0x. The game's file is only read. The .bin files go in
mods\\loose\\<mod>\\patch\\<the file's path below the game folder>\\.
"""
import pathlib
import struct
import sys
import tempfile
import zlib

HEADER = struct.Struct("<8sQQIIQ")  # PatchHeader in vicerpf_mods.cpp
MAGIC = b"VPATCH01"
MOST = 64 << 20  # the longest range the loader takes
STEP = 1 << 20
GAP = 64         # changes closer than this go in one .bin
UNPACKED = 256 << 20  # a block that unpacks to more isn't checked


class Stop(Exception):
    pass


def fnv1a(data):
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def read_at(path, offset, n):
    with open(path, "rb") as f:
        f.seek(offset)
        return f.read(n)


def unpack(data, most):
    """The bytes the zlib stream at the start of DATA takes and gives, or None: no whole one there, or it gives more than MOST."""
    stream = zlib.decompressobj()
    try:
        out = stream.decompress(data, most + 1)
    except zlib.error:
        return None
    return (len(data) - len(stream.unused_data), len(out)) if stream.eof and len(out) <= most else None


def wrong_block(old, new, offset):
    """What is wrong with a compressed block in NEW, or None: wrongBlock in vicerpf_mods.cpp. OLD: the game's bytes there."""
    at = 0
    while at < len(old):
        was = unpack(memoryview(old)[at:], UNPACKED)
        if was is None:
            break
        got = unpack(memoryview(new)[at:at + was[0]], was[1])
        if got != was:
            what = "is not a whole zlib stream" if got is None else f"takes {got[0]} bytes and unpacks to {got[1]}"
            return f"its block at 0x{offset + at:X} {what}. The game's takes {was[0]} bytes and unpacks to {was[1]}, and both have to be the same: use range --zlib"
        at += was[0]
    return None


def write_patch(game, offset, new, out):
    """One .bin for the bytes NEW at OFFSET of GAME. Gives a line that says what it holds."""
    size = game.stat().st_size
    if not new or len(new) > MOST:
        raise Stop(f"a range has to be 1 byte to {MOST} bytes long, not {len(new)}")
    if offset < 0 or offset + len(new) > size:
        raise Stop(f"{len(new)} bytes at 0x{offset:X} reach past the end of {game.name} ({size} bytes)")
    old = read_at(game, offset, len(new))
    if old == new:
        raise Stop(f"{game.name} already has these bytes at 0x{offset:X}")
    wrong = wrong_block(old, new, offset)
    if wrong:
        raise Stop(f"the loader wouldn't use this patch: {wrong}")
    if out.exists() and out.samefile(game):
        raise Stop(f"{out} is the game's file itself: the .bin needs a name of its own")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(HEADER.pack(MAGIC, offset, size, len(new), 0, fnv1a(old)) + new)
    return f"{out}: {len(new)} bytes at 0x{offset:X}"


def differences(a, b):
    """[start, end) of each range where files A and B differ."""
    start = end = None
    at = 0
    with open(a, "rb") as fa, open(b, "rb") as fb:
        while True:
            x, y = fa.read(STEP), fb.read(STEP)
            if not x:
                break
            if x != y:
                for p in range(0, len(x), 4096):
                    if x[p:p + 4096] == y[p:p + 4096]:
                        continue
                    for i in range(p, min(p + 4096, len(x))):
                        if x[i] == y[i]:
                            continue
                        here = at + i
                        if start is not None and (here - end >= GAP or here - start >= MOST):
                            yield start, end
                            start = None
                        if start is None:
                            start = here
                        end = here + 1
            at += len(x)
    if start is not None:
        yield start, end


def diff(game, changed, folder):
    if game.stat().st_size != changed.stat().st_size:
        raise Stop("the two files differ in size. A patch can only replace bytes, not add or remove any")
    if folder.is_dir() and any(folder.glob("*.bin")):
        raise Stop(f"{folder} already has .bin files. Take them out first: where two overlap, only one is used")
    lines = [write_patch(game, start, read_at(changed, start, end - start), folder / f"{start:012X}.bin") for start, end in differences(game, changed)]
    if not lines:
        raise Stop("the two files are the same")
    return "\n".join(lines)


def empty_blocks(n):
    """N bytes of deflate blocks without data, to go in front of the first block. None for 1 to 4 and 8 bytes."""
    # An empty stored block is 5 bytes. 1, 2 or 3 empty fixed blocks (10 bits each) in front of it make 6, 7 or 9.
    if n < 5 or n == 8:
        return None if n else b""
    fives, rest = divmod(n, 5)
    if rest == 3:  # 13 is 6 and 7
        return empty_blocks(6) + empty_blocks(7) + empty_blocks(n - 13)
    fixed, used = {0: (0, 0), 1: (1, 1), 2: (2, 2), 4: (3, 4)}[rest]  # how many, and the bytes they add
    bits = sum(0b010 << 10 * i for i in range(fixed))  # BFINAL 0, BTYPE 01, end of block 0000000
    return bits.to_bytes(used, "little") + b"\0\0\0\xFF\xFF" + b"\0\0\0\xFF\xFF" * (fives - 1)


def fill(z, room):
    """The zlib stream Z made exactly ROOM bytes long, or None where it can't be."""
    blocks = empty_blocks(room - len(z)) if len(z) <= room else None
    return None if blocks is None else z[:2] + blocks + z[2:]


def zlib_streams(data):
    for flush in (None, zlib.Z_BLOCK, zlib.Z_PARTIAL_FLUSH):  # the last two end it 1 to 3 bytes longer
        for level in (9, 8, 7, 6):
            for memory in (9, 8):
                for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FILTERED):
                    c = zlib.compressobj(level, zlib.DEFLATED, 15, memory, strategy)
                    yield c.compress(data) + (c.flush(flush) if flush is not None else b"") + c.flush()


def zopfli_streams(data):
    try:
        import zopfli.zlib
    except ImportError:
        return
    for rounds in (15, 200, 1000):
        for most in (15, 5, 1):  # blocks at most: other sizes to try
            yield zopfli.zlib.compress(data, numiterations=rounds, blocksplittingmax=most)


def squeeze(data, room):
    """DATA as a zlib stream of exactly ROOM bytes. The game compares the two, so no padding after it."""
    least = None
    for streams in (zlib_streams, zopfli_streams):
        for z in streams(data):
            whole = fill(z, room)
            if whole is not None:
                d = zlib.decompressobj()
                if d.decompress(whole) != data or not d.eof or d.unused_data or len(whole) != room:
                    raise Stop("the new block doesn't unpack to the new bytes")
                return whole
            least = len(z) if least is None else min(least, len(z))
    why = f"doesn't fit in {room} bytes" if least > room else f"can't be made exactly {room} bytes long"
    try:
        import zopfli.zlib
    except ImportError:
        raise Stop(f"the new block {why} with zlib. Zopfli packs tighter: pip install zopfli")
    raise Stop(f"the new block {why}, with Zopfli either")


def patch_range(game, offset, new, out, room=None):
    if room is not None:
        stream = zlib.decompressobj()
        try:
            old = stream.decompress(read_at(game, offset, room))
        except zlib.error:
            raise Stop(f"there is no zlib block at 0x{offset:X} of {game.name}")
        if not stream.eof:
            raise Stop(f"the zlib block at 0x{offset:X} of {game.name} is longer than {room} bytes")
        if stream.unused_data:
            raise Stop(f"the zlib block at 0x{offset:X} of {game.name} is {room - len(stream.unused_data)} bytes long, not {room}")
        if len(old) != len(new):
            raise Stop(f"the block there holds {len(old)} bytes and the new one {len(new)}. They have to be the same")
        new = squeeze(new, room)
    return write_patch(game, offset, new, out)


def check(game, file):
    """None when the loader would take FILE for GAME, or why not."""
    raw, whole = read_at(file, 0, HEADER.size), file.stat().st_size  # the header only: FILE may be anything, of any size
    if whole <= HEADER.size or raw[:8] != MAGIC:
        return "it is not a patch file"
    _, offset, size, length, zero, stock = HEADER.unpack(raw)
    if zero or length != whole - HEADER.size or length > MOST:
        return "its header is wrong"
    if size != game.stat().st_size:
        return f"it is made for a file of {size} bytes, and this one has {game.stat().st_size}"
    old = read_at(game, offset, length)
    if len(old) != length or fnv1a(old) != stock:
        return "it is made for other bytes than this file has there"
    return wrong_block(old, read_at(file, HEADER.size, length), offset)


def selftest():
    def stops(what, f, *args):
        try:
            f(*args)
        except Stop:
            return
        raise SystemExit(f"selftest FAILED: {what} was not refused")

    def expect(what, ok):
        if not ok:
            raise SystemExit(f"selftest FAILED: {what}")

    def patched(game, folder):
        data = bytearray(game.read_bytes())
        for f in sorted(folder.glob("*.bin")):
            raw = f.read_bytes()
            offset = HEADER.unpack_from(raw)[1]
            data[offset:offset + len(raw) - HEADER.size] = raw[HEADER.size:]
        return bytes(data)

    with tempfile.TemporaryDirectory() as t:
        t = pathlib.Path(t)
        game, changed, new = t / "game.rpf", t / "changed.rpf", t / "new"
        # the layout, byte for byte
        game.write_bytes(b"0123456789")
        patch_range(game, 4, b"xyz", t / "one.bin")
        want = b"VPATCH01" + bytes([4] + [0] * 7 + [10] + [0] * 7 + [3] + [0] * 7) + fnv1a(b"456").to_bytes(8, "little") + b"xyz"
        expect("the layout", (t / "one.bin").read_bytes() == want and fnv1a(b"a") == 0xAF63DC4C8601EC8C)
        expect("a good patch", check(game, t / "one.bin") is None)
        stops("a range past the end", patch_range, game, 8, b"xyz", t / "no.bin")
        stops("a range without a change", patch_range, game, 0, b"012", t / "no.bin")
        good = (t / "one.bin").read_bytes()
        for what, raw in (("a header alone", good[:HEADER.size]), ("a cut header", good[:20]), ("a cut patch", good[:-1]), ("a patch with more after it", good + b"!")):
            (t / "bad.bin").write_bytes(raw)
            expect(what, check(game, t / "bad.bin") is not None)
        # the game's file as the .bin, by its own name or another one
        (t / "link.rpf").hardlink_to(game)
        for name in ("game.rpf", "link.rpf"):
            stops("the game's file as the .bin", patch_range, game, 4, b"xyz", t / name)
            expect("the game's file is left as it is", game.read_bytes() == b"0123456789")
        (t / "link.rpf").unlink()
        # differences at the start, the end, over a read's edge, close together and apart
        old = bytes(i * 7 % 251 for i in range(2 * STEP + 5000))
        now = bytearray(old)
        for i in (0, 10, 5000, STEP - 1, STEP, STEP + 63, 2 * STEP + 4999):
            now[i] ^= 0xFF
        game.write_bytes(old)
        changed.write_bytes(now)
        diff(game, changed, t / "d")
        expect("diff gives the changed file", patched(game, t / "d") == now)
        expect("diff joins what is close", len(list((t / "d").glob("*.bin"))) == 4)
        expect("a patch for other bytes", check(changed, t / "d" / f"{0:012X}.bin") is not None)
        expect("a patch for another size", check(game, t / "one.bin") is not None)
        expect("a file that is no patch", check(game, changed) is not None)
        stops("a folder in use", diff, game, changed, t / "d")
        stops("equal files", diff, game, game, t / "e")
        changed.write_bytes(now[:-1])
        stops("another size", diff, game, changed, t / "e")
        # a compressed block
        block = b"some text, " * 400
        z = zlib.compress(block, 1)
        room = len(z)
        game.write_bytes(b"head" + z + b"tail")
        patch_range(game, 4, block.replace(b"text", b"TEXT"), t / "z" / "z.bin", room)
        after = patched(game, t / "z")
        stream = zlib.decompressobj()
        expect("a compressed block", stream.decompress(after[4:]) == block.replace(b"text", b"TEXT") and stream.eof and stream.unused_data == b"tail")
        stops("a block of another size", patch_range, game, 4, block + b"!", t / "no.bin", room)
        stops("less room than the block has", patch_range, game, 4, block, t / "no.bin", room - 8)
        stops("more room than the block has", patch_range, game, 4, block, t / "no.bin", room + 1)
        stops("a place without a block", patch_range, game, 0, block, t / "no.bin", room)
        # a block the loader refuses: too short, with zeros after it, damaged, or of another unpacked size. Also the second one
        other = zlib.compress(b"another block, " * 90)
        game.write_bytes(b"head" + z + other + b"tail")
        same = squeeze(block.replace(b"text", b"TEXT"), room)
        for what, new in (("a short block", same[:-1]), ("zeros after a block", zlib.compress(block, 9) + bytes(room - len(zlib.compress(block, 9)))),
                          ("a damaged block", same[:-1] + bytes([same[-1] ^ 1])), ("another unpacked size", squeeze(block[:-1], room)), ("a damaged second block", same + other[:-1] + b"!")):
            if what == "a short block":  # it covers only a part of the block, so there is nothing to compare
                expect(what, wrong_block(z[:-1], new, 4) is None)
                continue
            stops(what, patch_range, game, 4, new, t / "no.bin")
            old = game.read_bytes()[4:4 + len(new)]
            (t / "bad.bin").write_bytes(HEADER.pack(MAGIC, 4, game.stat().st_size, len(new), 0, fnv1a(old)) + new)
            expect(what, "block at 0x" in (check(game, t / "bad.bin") or ""))
        patch_range(game, 4, same + zlib.compress(b"ANOTHER BLOCK, " * 90), t / "two.bin")
        expect("two good blocks", check(game, t / "two.bin") is None)
        # a stream has to end where its room does, whatever the gap
        z = next(zlib_streams(block))
        for gap in range(300):
            whole = fill(z, len(z) + gap)
            expect(f"which gaps can be filled, {gap}", (whole is None) == (gap in (1, 2, 3, 4, 8)))
            if whole is not None:
                stream = zlib.decompressobj()
                expect(f"a gap of {gap}", len(whole) == len(z) + gap and stream.decompress(whole) == block and stream.eof and not stream.unused_data)
        expect("a stream that is too long", fill(z, len(z) - 1) is None)
        text = b"".join(b"%d," % (i * i % 9973) for i in range(9000))
        z = next(zlib_streams(text))
        for gap in (1, 2, 3, 4, 8):  # needs another setting
            stream = zlib.decompressobj()
            expect(f"another setting for a gap of {gap}", stream.decompress(squeeze(text, len(z) + gap)) == text and stream.eof and not stream.unused_data)
        stops("a block that doesn't fit", squeeze, text, 100)
    print("selftest: PASS")


def main(args):
    path = pathlib.Path
    if args == ["selftest"]:
        selftest()
    elif len(args) == 4 and args[0] == "diff":
        print(diff(*map(path, args[1:])))
    elif args[:1] == ["range"] and (len(args) == 5 or len(args) == 7 and args[5] == "--zlib"):
        room = int(args[6], 0) if len(args) == 7 else None
        print(patch_range(path(args[1]), int(args[2], 0), path(args[3]).read_bytes(), path(args[4]), room))
    elif len(args) >= 3 and args[0] == "check":
        bad = 0
        for f in args[2:]:
            why = check(path(args[1]), path(f))
            print(f"{f}: {'good' if why is None else 'NOT used: ' + why}")
            bad += why is not None
        return 1 if bad else 0
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (Stop, OSError, ValueError) as e:
        sys.exit(f"Stopped: {e}")
