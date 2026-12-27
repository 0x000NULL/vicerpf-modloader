"""inflate.h against Python's zlib: python test/inflate_check.py <harness.exe>

Good streams of every kind, streams with other bytes after them, cut ones and damaged ones. For each the loader's unpacker
has to say the same as zlib: whether it is whole, the bytes it takes and the bytes it gives.
"""
import pathlib
import random
import struct
import subprocess
import sys
import tempfile
import zlib

LIMIT = 1 << 20  # checkInflate's in harness.cpp


def says(data):
    d = zlib.decompressobj()
    try:
        out = d.decompress(data, LIMIT + 1)
    except zlib.error:
        return "0 0 0"
    return "0 0 0" if not d.eof or len(out) > LIMIT else f"1 {len(data) - len(d.unused_data)} {len(out)}"


def cases(r):
    texts = [b"", b"a", b"a" * 70000, bytes(range(256)) * 300, b"some text, " * 900, r.randbytes(40000), b"ab" * 33000 + r.randbytes(300)]
    texts += [bytes(r.choice(b"etaoin shrdlu") for _ in range(r.randrange(1, 30000))) for _ in range(12)]
    texts += [bytes(r.randrange(r.randrange(1, 257)) for _ in range(r.randrange(1, 3000))) for _ in range(60)]
    texts += [b"\0" * LIMIT, b"\0" * (LIMIT + 1)]
    good = []
    for t in texts:
        for level in (0, 1, 6, 9):
            for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FILTERED, zlib.Z_HUFFMAN_ONLY, zlib.Z_RLE, zlib.Z_FIXED):
                c = zlib.compressobj(level, zlib.DEFLATED, r.choice((9, 12, 15)), r.choice((1, 8, 9)), strategy)
                half = len(t) // 2
                good.append(c.compress(t[:half]) + c.flush(r.choice((zlib.Z_NO_FLUSH, zlib.Z_PARTIAL_FLUSH, zlib.Z_SYNC_FLUSH, zlib.Z_BLOCK))) + c.compress(t[half:]) + c.flush())
    for z in good:
        yield z
        yield z + r.randbytes(r.randrange(1, 40))
        yield z + bytes(9)
        yield z[:-1]
        yield z[:r.randrange(len(z))]
    small = [z for z in good if len(z) < 3000]
    for _ in range(30000):  # near the start, where the code lengths are, more often than not
        z = bytearray(r.choice(small))
        for _ in range(r.choice((1, 1, 1, 2, 4))):
            z[r.randrange(min(len(z), r.choice((8, 90, 3000))))] ^= 1 << r.randrange(8)
        yield bytes(z)
    for _ in range(20000):  # made up from a right header on: single codes, empty tables, wrong lengths
        yield b"\x78\x9c" + bytes([r.choice((4, 5, 12, 13, r.randrange(256)))]) + r.randbytes(r.randrange(80))


def main(harness):
    every = list(cases(random.Random(20261227)))
    with tempfile.TemporaryDirectory() as t:
        file = pathlib.Path(t) / "streams"
        file.write_bytes(b"".join(struct.pack("<I", len(z)) + z for z in every))
        got = subprocess.run([str(pathlib.Path(harness).resolve()), "--inflate", str(file)], capture_output=True, text=True, check=True).stdout.split("\n")[:-1]
    want = [says(z) for z in every]
    if len(got) != len(want):
        sys.exit(f"FAIL: {len(got)} answers for {len(want)} streams")
    bad = [(i, w, g) for i, (w, g) in enumerate(zip(want, got)) if w != g]
    for i, w, g in bad[:10]:
        print(f"stream {i}, {len(every[i])} bytes, {every[i][:24].hex()}: zlib says {w}, inflate.h {g}")
    whole = sum(w != "0 0 0" for w in want)
    print(f"{'FAIL' if bad else 'PASS'}: {len(every)} streams, {whole} of them whole, {len(bad)} answers differ from zlib's")
    return bool(bad)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1]))
