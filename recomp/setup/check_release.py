#!/usr/bin/env python3
"""check_release.py <App.app> <game folder> <game.json>: fails if a release has something it must not, or lacks a licence.

No game files by name, no pictures, sound or video but the app's icon (game.json "own_media" names others the project made).
No file may contain stretches of the game's own executable code, or name the home folder or the source folder of the Mac it
was built on (those in toolkit.tar.xz included), and that archive may not name the account as its files' owner. Everything
compiled runs on the macOS the app is for. Every third-party part has its licence text in the app (licenses.py)."""
import json, os, struct, sys, tarfile
import licenses

app, game, cfgp = sys.argv[1:4]
cfg = json.load(open(cfgp))
BAD = (".exe", ".dll", ".mpq", ".lng", ".bik", ".smk", ".wav", ".m3d", ".asi", ".tank", ".dsmap", ".dsres")
HOME = os.path.expanduser("~")
SOURCE = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
BUILDER = sorted({p.encode() for p in (HOME, os.path.realpath(HOME), SOURCE)})
ALLOW_LIST = os.path.join("Resources", "setup", "lists")


def ci(folder, rel):
    here = folder
    for part in rel.split("/"):
        names = {n.lower(): n for n in os.listdir(here)}
        here = os.path.join(here, names[part.lower()])
    return here


def macho_text(d):
    """A Mach-O's (thin, 32- or 64-bit, or the first slice of a fat file) __TEXT,__text: (file offset, size), or None."""
    magic = struct.unpack_from(">I", d, 0)[0]
    if magic in (0xcafebabe, 0xcafebabf):                       # fat: the first architecture (its fat_arch offset field)
        off = struct.unpack_from(">I", d, 16)[0]
        t = macho_text(d[off:])
        return (t[0] + off, t[1]) if t else None
    m = struct.unpack_from("<I", d, 0)[0]
    if m not in (0xfeedface, 0xfeedfacf):
        return None
    is64 = m == 0xfeedfacf
    ncmds = struct.unpack_from("<I", d, 16)[0]
    p = 32 if is64 else 28
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", d, p)
        if cmd in (0x1, 0x19):                                   # LC_SEGMENT, LC_SEGMENT_64
            nsect = struct.unpack_from("<I", d, p + (64 if is64 else 48))[0]
            q = p + (72 if is64 else 56)
            for _ in range(nsect):
                sect, seg = d[q:q + 16].rstrip(b"\0"), d[q + 16:q + 32].rstrip(b"\0")
                if seg == b"__TEXT" and sect == b"__text":
                    if is64:
                        sz, off = struct.unpack_from("<QI", d, q + 40)
                    else:
                        sz, off = struct.unpack_from("<II", d, q + 36)
                    return off, sz
                q += 80 if is64 else 68
        p += size
    return None


def code_samples(path):
    """A few 48-byte stretches of the file's first executable section (a Windows PE, or a Mac Mach-O: Homeworld)."""
    d = open(path, "rb").read()
    t = macho_text(d)
    if t:
        raw, size = t
        return [d[raw + size * k // 9: raw + size * k // 9 + 48] for k in range(1, 9)]
    pe = struct.unpack_from("<I", d, 0x3c)[0] if len(d) > 0x40 else 0
    if d[:2] != b"MZ" or d[pe:pe + 4] != b"PE\0\0":     # neither PE nor Mach-O (a DOS/4GW LE program: Theme Park): the whole file
        return [d[len(d) * k // 9: len(d) * k // 9 + 48] for k in range(1, 9)]
    n = struct.unpack_from("<H", d, pe + 6)[0]
    opt = struct.unpack_from("<H", d, pe + 20)[0]
    for i in range(n):
        o = pe + 24 + opt + 40 * i
        if struct.unpack_from("<I", d, o + 36)[0] & 0x20000000:
            size, raw = struct.unpack_from("<II", d, o + 16)
            return [d[raw + size * k // 9: raw + size * k // 9 + 48] for k in range(1, 9)]
    return []


def minos(d):
    """the oldest macOS a thin 64-bit Mach-O runs on, as (major, minor), or None"""
    if struct.unpack_from("<I", d, 0)[0] != 0xfeedfacf:
        return None
    p = 32
    for _ in range(struct.unpack_from("<I", d, 16)[0]):
        cmd, size = struct.unpack_from("<II", d, p)
        if cmd in (0x32, 0x24):                                  # LC_BUILD_VERSION, LC_VERSION_MIN_MACOSX
            v = struct.unpack_from("<I", d, p + (12 if cmd == 0x32 else 8))[0]
            return v >> 16, v >> 8 & 255
        p += size
    return None


def media(head):
    """a picture, sound or video by its first bytes"""
    return head[:4] in (b"\x89PNG", b"GIF8", b"OggS", b"RIFF", b"DDS ", b"fLaC", b"II*\0", b"MM\0*") or head[:3] in (b"\xff\xd8\xff", b"ID3") \
        or head[:2] in (b"BM", b"\xff\xfb") or head[4:8] == b"ftyp"


samples = [s for rel in [cfg["exe"]] + [l["file"] for l in cfg.get("libs", [])] for s in code_samples(ci(game, rel))]
samples = [s for s in samples if len(set(s)) > 12]              # real code, not padding
problems = []
for base, _, names in os.walk(app):
    if os.path.join(base, "").find(ALLOW_LIST) >= 0:
        continue
    for name in names:
        p = os.path.join(base, name)
        if name.lower().endswith(BAD) or (name.startswith("lift_") and name.endswith((".c", ".o"))) or name == "libgame.dylib" and "stub" not in base:
            problems.append("game file by name: " + p)
            continue
        if os.path.islink(p):
            continue
        d = open(p, "rb").read()
        if any(s in d for s in samples):
            problems.append("contains the game's code: " + p)
        if any(b in d for b in BUILDER):
            problems.append("names a folder of the Mac it was built on: " + p)
        if media(d[:12]) and not any(name in s.get("own_media", []) for s in licenses.settings(cfg)):
            problems.append("a picture, sound or video: " + p)
target = tuple(int(x) for x in os.environ.get("MACOSX_DEPLOYMENT_TARGET", "14.0").split(".")[:2])
oldest = []
for name, d, _ in licenses.binaries(app):
    if d is not None:
        m = minos(d)
        oldest.append(m or (0, 0))
        if m is None or m > target:
            problems.append("%s needs macOS %s, the app is for %d.%d" % (name, "%d.%d" % m if m else "(unknown)", *target))
toolkit = os.path.join(app, "Contents", "Resources", "setup", "toolkit.tar.xz")
if os.path.exists(toolkit):
    with tarfile.open(toolkit, "r|xz") as t:
        owners = set()
        for e in t:
            owners |= {e.uname, e.gname}
            if e.isfile():
                d = t.extractfile(e).read()
                if any(b in d for b in BUILDER):
                    problems.append("names a folder of the Mac it was built on: toolkit.tar.xz: " + e.name)
    if os.path.basename(HOME) in owners:
        problems.append("toolkit.tar.xz names the account it was made on as its files' owner")
problems += licenses.problems(app, cfg)
for p in problems:
    print("RELEASE CHECK FAILED:", p)
print(f"release check: {len(samples)} code samples, {len(oldest)} compiled files for macOS {target[0]}.{target[1]} or older, "
      f"{len(os.listdir(licenses.folder(app))) if os.path.isdir(licenses.folder(app)) else 0} licence files, {len(problems)} problems")
sys.exit(1 if problems else 0)
