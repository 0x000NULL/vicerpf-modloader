"""Checks the docs against the repo. Offline: it fetches nothing.

    python tools/doccheck.py            fail when a doc is out of step with the code
    python tools/doccheck.py selftest   check that the checks fail when they should

What it looks for, in every tracked .md file:
  - a relative link whose file is missing, or whose #anchor has no heading
  - a `path/in/the/repo` in backticks that is not there (a path in another project goes in tools/doccheck-allow.txt)
  - rows of a table cut off from their header by a blank line (they show as plain text)
And in README.md:
  - each VICERPF_ or HARNESS_ environment variable it names is read in vicerpf_mods.cpp or test/
  - the byte size it gives for the exported struct is the one the code asserts
  - each function vicerpf_mods.cpp exports is named in it
A thing that is meant to stay out of the docs goes in tools/doccheck-allow.txt: `kind name  why`, kind path.
"""
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SEPARATOR = re.compile(r"^\|?\s*:?-{3,}:?\s*(\|\s*:?-{3,}:?\s*)*\|?\s*$")


def md_files(root):
    out = subprocess.run(["git", "-C", str(root), "ls-files", "*.md"], capture_output=True, text=True).stdout.split()
    return [root / f for f in out] if out else sorted(p for p in root.glob("**/*.md") if "target" not in p.parts)


def text(p):
    return p.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def allowed(root):
    out = set()
    for line in text(root / "tools/doccheck-allow.txt").split("\n") if (root / "tools/doccheck-allow.txt").exists() else []:
        w = line.split()
        if len(w) >= 2 and not line.startswith("#"):
            out.add((w[0], w[1]))
    return out


def slug(h):
    h = re.sub(r"[^\w\s-]", "", h.replace("`", "").strip().lower())
    return re.sub(r"\s", "-", h)


def anchors(p, cache={}):
    if p not in cache:
        seen, out, fence = {}, set(), False
        t = text(p)
        for line in t.split("\n"):
            fence ^= line.lstrip().startswith("```")
            m = None if fence else re.match(r"#{1,6}\s+(.*)", line)
            if m:
                s = slug(m.group(1))
                n = seen.get(s, 0)
                seen[s] = n + 1
                out.add(s if n == 0 else "%s-%d" % (s, n))
        out |= set(re.findall(r'<a\s+(?:name|id)="([^"]+)"', t))
        cache[p] = out
    return cache[p]


def files_check(root, files, allow):
    """Problems with links, paths and tables."""
    bad = []
    tops = {p.name for p in root.iterdir() if p.name not in (".git", "target")}
    for f in files:
        rel, fence = f.relative_to(root).as_posix(), False
        lines = text(f).split("\n")
        for n, line in enumerate(lines, 1):
            fence ^= line.lstrip().startswith("```")
            if fence:
                continue
            for u in re.findall(r"\[[^\]]*\]\(([^)\s]+)", line):
                if re.match(r"(https?:|mailto:)", u):
                    continue
                path, _, anc = u.partition("#")
                tgt = f if not path else (f.parent / path).resolve()
                if path and not tgt.exists():
                    bad.append("%s:%d: link to %s, which is not there" % (rel, n, u))
                elif anc and tgt.suffix == ".md" and anc.lower() not in anchors(tgt):
                    bad.append("%s:%d: no heading for #%s in %s" % (rel, n, anc, tgt.name))
            for s in re.findall(r"`([A-Za-z0-9_.\-/\\]+)`", line):
                s = s.replace("\\", "/")
                if "/" not in s or s.split("/")[0] not in tops or ("path", s) in allow:
                    continue
                if not (root / s.rstrip("/")).exists() and not (f.parent / s.rstrip("/")).exists():
                    bad.append("%s:%d: the path `%s` is not in the repo" % (rel, n, s))
        i, fence = 0, False
        while i < len(lines):
            fence ^= lines[i].lstrip().startswith("```")
            if not fence and lines[i].startswith("|"):
                j = i
                while j < len(lines) and lines[j].startswith("|"):
                    j += 1
                if j - i < 2 or not SEPARATOR.match(lines[i + 1]):
                    bad.append("%s:%d: table rows with no header row above them (a blank line inside the table?)" % (rel, i + 1))
                i = j
                continue
            i += 1
    return bad


def code_check(root):
    """Problems between README.md and the code."""
    bad, readme = [], text(root / "README.md")
    code = text(root / "vicerpf_mods.cpp") + "\n".join(text(p) for p in sorted((root / "test").glob("*.cpp")))
    for v in sorted(set(re.findall(r"\b((?:VICERPF|HARNESS)_[A-Z0-9_]+)\b", readme))):
        if v not in code:
            bad.append("README.md names %s, which no code reads" % v)
    m = re.search(r"static_assert\(sizeof\(vicerpf_stream_file\) == (\d+)", code)
    for n in re.findall(r"//\s*(\d+) bytes, x64", readme):
        if not m or m.group(1) != n:
            bad.append("README.md says the struct is %s bytes, the code asserts %s" % (n, m and m.group(1)))
    plugins = re.search(r"(?ms)^#+ For plugins\b.*?(?=^## |\Z)", readme)
    for name in re.findall(r"__declspec\(dllexport\)[^;{(]*?(\w+)\s*\(", text(root / "vicerpf_mods.cpp")):
        if not re.search(r"\b%s\b" % name, plugins.group(0) if plugins else ""):
            bad.append("vicerpf_mods.cpp exports %s, which README.md's For plugins part doesn't name" % name)
    return bad


def check(root):
    root = pathlib.Path(root)
    return files_check(root, md_files(root), allowed(root)) + code_check(root)


def selftest():
    with tempfile.TemporaryDirectory() as d:
        root = pathlib.Path(d)
        (root / "test").mkdir()
        (root / "vicerpf_mods.cpp").write_text('getenv("VICERPF_MODS_SIGNATURE"); static_assert(sizeof(vicerpf_stream_file) == 280, "x");'
                                                 '__declspec(dllexport) uint32_t told(int a) {} __declspec(dllexport) uint32_t untold (int a) {}', encoding="utf-8")
        (root / "test/harness.cpp").write_text('L"HARNESS_LOOSE"', encoding="utf-8")
        (root / "README.md").write_text("# R\n\n## Two words\n\n[ok](#two-words) [bad](#nope) [gone](x.md) `test/harness.cpp` `test/none.cpp`\n"
                                        "`VICERPF_MODS_SIGNATURE=on` `HARNESS_LOOSE=files` `HARNESS_MISSING=1`\nstruct s {  // 281 bytes, x64\n`untold`\n"
                                        "| a | b |\n|---|---|\n| 1 | 2 |\n\n| 3 | 4 |\n\n## For plugins\n\n`told`\n", encoding="utf-8")
        got = "\n".join(check(root))
        for must in ("#nope", "x.md", "none.cpp", "HARNESS_MISSING", "281 bytes", "README.md:13", "exports untold"):
            assert must in got, (must, got)
        for no in ("two-words", "VICERPF_MODS_SIGNATURE", "HARNESS_LOOSE", "harness.cpp`", "exports told"):
            assert no not in got, (no, got)
    print("doccheck selftest: ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["selftest"]:
        selftest()
        sys.exit(0)
    problems = check(ROOT)
    for p in problems:
        print("doccheck:", p)
    print("doccheck:", "FAIL, %d problem(s)" % len(problems) if problems else "PASS")
    sys.exit(1 if problems else 0)
