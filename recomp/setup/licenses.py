#!/usr/bin/env python3
"""licenses.py install <App.app> <game.json>: puts the licence of everything the app ships into Contents/Resources/Licenses,
with a list (Read Me.txt). check_release.py fails a release that has something without one (problems()).

What is shipped is written down in two places. setup/licenses/licenses.json has what is the same in every port: the port's
own licence and the tools in toolkit.tar.xz (their texts are beside it). game.json "licenses" has what this game's app links
or carries besides: {"name", "what", "license", "text": a file, from recomp/, "dir": its folder in recomp/third_party}.
"third_party_unused" names the folders there that no part of the app comes from. An app with several games (suite.json) has
the lists of all of them, and suite.json's own.

The app's menu (<Game> > Licenses...) opens the folder: setup_ui.m."""
import io, json, os, re, sys, tarfile

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))          # recomp/

# Bytes that give a library away in a compiled file -> the name it is listed under. A library linked without a line here
# isn't noticed: add one with the library.
MARKS = [
    (b"Failed to create ZSTD_CCtx", "LLVM"), (b"LLVM ERROR: ", "LLVM"), (b"Py_InitializeFromConfig", "Python"),
    (b"OPENSSL_init_ssl", "Python libraries"), (b"SQLite format 3", "Python libraries"), (b"expat_2.", "Python libraries"),
    (b"libbzip2: internal error", "Python libraries"), (b"__libmpdec_version__", "Python libraries"),
    (b"Tcl_CreateInterp", "Tcl/Tk"), (b"capstone_", "Capstone"), (b"cs_disasm_iter", "Capstone"),
    (b"MOJOSHADER_", "MojoShader"), (b"spirv_cross", "SPIRV-Cross"), (b"mp3dec_decode_frame", "minimp3"),
    (b"SDL_CreateWindow", "SDL"), (b"SDL_Init", "SDL"), (b"N7glslang", "glslang"), (b"ShInitialize", "glslang"), (b"vkGetMoltenVKConfiguration", "MoltenVK"), (b"avcodec_", "FFmpeg"),
    (b"fluid_synth", "FluidSynth"), (b"stbi_load", "stb"), (b"ma_device_init", "miniaudio"), (b"alcOpenDevice", "OpenAL Soft"),
    (b"FT_Init_FreeType", "FreeType"), (b"libpng error", "libpng"), (b"JPEGLIB", "libjpeg"), (b"vorbis_info_init", "Vorbis"), (b"libusb_", "libusb"),
    (b"lua_newstate", "Lua"), (b"curl_easy_init", "curl"), (b"enet_host_create", "ENet"), (b"zlib 1.", "zlib"), (b" deflate 1.", "zlib"), (b" inflate 1.", "zlib"),
]
# Libraries inside one of those: bytes that give them away -> the name it is listed under, and how the library's own
# heading (a line between two of "=====") begins in that text.
PARTS = [
    (b"-polly-", "LLVM", "Polly"), (b"/External/isl/", "LLVM", "isl"), (b"sioimath", "LLVM", "IMath"), (b"ZSTD_CCtx", "LLVM", "Zstandard"),
    (b"XXH3", "LLVM", "xxHash"), (b"llvm_blake3", "LLVM", "BLAKE3"), (b"llvm_regcomp", "LLVM", "Regular expressions"),
    (b"ConvertUTF", "LLVM", "Unicode conversion"), (b"OPENSSL_init_ssl", "Python libraries", "OpenSSL"),
    (b"SQLite format 3", "Python libraries", "SQLite"), (b"expat_2.", "Python libraries", "Expat"), (b"ffi_call", "Python libraries", "libffi"),
    (b"mpd_qadd", "Python libraries", "mpdecimal"), (b"libbzip2: internal error", "Python libraries", "bzip2"),
    (b"lzma_code", "Python libraries", "XZ Utils"), (b"__uuid_generate_time", "Python libraries", "libuuid"),
    (b"Hacl_Hash", "Python libraries", "HACL*"), (b"blake2b_", "Python libraries", "BLAKE2"),
]
SYSTEM = ("/usr/lib/", "/System/")


def settings(cfg):
    """the settings files the app is made from: this game's, or a suite's own and every game's in it"""
    s = os.path.join(HERE, "setup", "suite.json")
    if not os.path.exists(s):
        return [cfg]
    suite = json.load(open(s))
    return [suite] + [json.load(open(os.path.join(HERE, "setup", g["json"]))) for g in suite["games"]]


def components(cfg):
    """(the app's own list, the toolkit's): dicts as in licenses.json"""
    m = json.load(open(os.path.join(HERE, "setup", "licenses", "licenses.json")))
    own = {c["name"]: c for c in m["app"] + [c for s in settings(cfg) for c in s.get("licenses", [])]}
    return list(own.values()), m["toolkit"]


def folder(app):
    return os.path.join(app, "Contents", "Resources", "Licenses")


def file_name(c):
    return re.sub(r"[/:]", "-", c["name"]) + ".txt"


def install(app, cfg):
    out = folder(app)
    os.makedirs(out, exist_ok=True)
    own, tools = components(cfg)
    index = ["Software in this app and the licenses it comes under. Each has a file of its own in this folder.", ""]
    for title, cs in (("In the app", own), ("In the setup tools, which build the game on your Mac", tools)):
        index += [title, ""]
        for c in cs:
            text = open(os.path.join(HERE, c["text"]), encoding="utf-8").read()
            with open(os.path.join(out, file_name(c)), "w", encoding="utf-8") as f:
                f.write(text)
            index += ["  %s: %s" % (c["name"], c["what"]), "    %s (%s)" % (c["license"], file_name(c)), ""]
    index += ["The source of the app: https://github.com/" + settings(cfg)[0]["release_repo"], ""]
    with open(os.path.join(out, "Read Me.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(index))


def is_macho(head):
    return head[:4] in (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf")


def binaries(app):
    """(name, bytes, in the toolkit?) of every compiled file in the app, those inside toolkit.tar.xz included"""
    for base, _, names in os.walk(app):
        for n in sorted(names):
            p = os.path.join(base, n)
            if os.path.islink(p):
                continue
            if n == "toolkit.tar.xz":
                with tarfile.open(p, "r|xz") as t:
                    for e in t:
                        if e.isfile() and e.size > 32:
                            f = t.extractfile(e); head = f.read(4)
                            if is_macho(head):
                                yield "toolkit.tar.xz: " + e.name, head + f.read(), True
                        if e.isdir() and e.name.endswith(".dist-info"):
                            yield "toolkit.tar.xz: " + e.name, None, True
                continue
            with open(p, "rb") as f:
                head = f.read(4)
                if is_macho(head):
                    yield os.path.relpath(p, app), head + f.read(), False


def problems(app, cfg):
    own, tools = components(cfg)
    out = []
    names = {c["name"] for c in own}, {c["name"] for c in tools}
    for c in own + tools:                                        # every text is there, whole
        src, dst = os.path.join(HERE, c["text"]), os.path.join(folder(app), file_name(c))
        if not os.path.exists(src) or not open(src, "rb").read().strip():
            out.append("no licence text for %s: %s" % (c["name"], c["text"]))
        elif not os.path.exists(dst) or open(dst, "rb").read() != open(src, "rb").read():
            out.append("the app's Licenses folder has no (or another) text for " + c["name"])
    if not os.path.exists(os.path.join(folder(app), "Read Me.txt")):
        out.append("the app's Licenses folder has no Read Me.txt")
    tp = os.path.join(HERE, "third_party")                       # every folder of third-party code is accounted for
    listed = {c.get("dir") for c in own} | {d for s in settings(cfg) for d in s.get("third_party_unused", [])}
    for d in sorted(os.listdir(tp)) if os.path.isdir(tp) else []:
        if os.path.isdir(os.path.join(tp, d)) and d not in listed:
            out.append('recomp/third_party/%s is in neither "licenses" nor "third_party_unused" of game.json' % d)
    n = 0
    texts = {c["name"]: "\n" + open(os.path.join(HERE, c["text"]), encoding="utf-8").read() for c in own + tools
             if os.path.exists(os.path.join(HERE, c["text"]))}
    for name, data, tool in binaries(app):                       # nothing compiled holds a library that isn't listed
        if data is None:                                         # a Python package in the toolkit
            pkg = os.path.basename(name).split("-")[0]
            if pkg.lower() not in {x.lower() for x in names[1]}:
                out.append("%s: a Python package without a licence in the list" % name)
            continue
        n += 1
        for lib in sorted({lib for mark, lib in MARKS if mark in data} - names[tool]):
            out.append("%s contains %s, which has no licence in the list" % (name, lib))
        for mark, lib, part in PARTS:
            if lib in names[tool] and mark in data and "=====\n" + part not in texts.get(lib, ""):
                out.append("%s contains %s, whose licence is not in %s" % (name, part, file_name({"name": lib})))
    if n < 2:
        out.append("only %d compiled files were looked at: the app or its toolkit is missing" % n)
    return out


if __name__ == "__main__":
    if len(sys.argv) != 4 or sys.argv[1] != "install":
        sys.exit(__doc__)
    install(sys.argv[2], json.load(open(sys.argv[3])))
