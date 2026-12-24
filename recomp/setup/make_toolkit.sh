#!/bin/bash
# make_toolkit.sh <out.tar.xz>: the compiler and Python an app carries so setup needs nothing else on the player's Mac.
# Open source only: LLVM (Apache 2.0 with LLVM exception), CPython (PSF) and the libraries in it, Capstone (BSD). A new version
# or package here needs its licence text in licenses/ (licenses.json; check_release.py looks inside the archive).
set -euo pipefail
OUT="$1"; CACHE="${TOOLKIT_CACHE:-$HOME/ProjectBuilds/_toolkit/cache}"; mkdir -p "$CACHE"
LLVM=LLVM-23.1.5-macOS-ARM64.tar.zst; LLVM_URL=https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.5/$LLVM
PY=cpython-3.12.16+20261026-aarch64-apple-darwin-install_only_stripped.tar.gz; PY_URL=https://github.com/astral-sh/python-build-standalone/releases/download/20261026/$PY
[ -f "$CACHE/$LLVM" ] || curl -fL -o "$CACHE/$LLVM" "$LLVM_URL"
[ -f "$CACHE/$PY" ] || curl -fL -o "$CACHE/$PY" "$PY_URL"
T="$(mktemp -d "${TMPDIR:-/tmp}/toolkit.XXXXXX")"; trap 'rm -rf "${T:?}"' EXIT
mkdir -p "$T/llvm"
zstd --long=31 -dc "$CACHE/$LLVM" | tar -xf - -C "$T/llvm" --strip-components=1 \
  --include='*/bin/clang' --include='*/bin/clang-[0-9]*' --include='*/bin/lld' --include='*/bin/ld64.lld' \
  --include='*/lib/clang/*/include/stdint.h' --include='*/lib/clang/*/include/stddef.h' --include='*/lib/clang/*/include/__stddef_*' \
  --include='*/lib/clang/*/include/stdarg.h' --include='*/lib/clang/*/include/__stdarg_*' \
  2>/dev/null || true
[ -x "$T/llvm/bin/clang" ] && [ -x "$T/llvm/bin/ld64.lld" ] || { echo "the compiler didn't unpack"; exit 1; }
tar -xf "$CACHE/$PY" -C "$T"
"$T/python/bin/python3" -m pip install -q --disable-pip-version-check --target "$T/python/lib/python3.12/site-packages" capstone==5.0.7
find "$T/python" -name '__pycache__' -type d -prune -exec rm -rf {} +
# what setup never uses: the tests, the windows (Tcl/Tk), pip, the headers, and the library python3 has its own copy of
P="${T:?}/python"; L="$P/lib/python3.12"
rm -rf "${P:?}/share" "${P:?}/include" "${P:?}/lib/pkgconfig" "${P:?}/lib/libpython3.12.dylib" "${L:?}/test" "${L:?}/idlelib" "${L:?}/tkinter" "${L:?}/turtledemo" \
  "${L:?}/lib2to3" "${L:?}/ensurepip" "${L:?}/site-packages/pip"
find "$P/lib" -maxdepth 1 \( -name 'tcl*' -o -name 'tk*' -o -name 'itcl*' -o -name 'libtcl*' -o -name 'thread*' \) -exec rm -rf {} +
find "$L/site-packages" -maxdepth 1 -name 'pip-*.dist-info' -exec rm -rf {} +; rm -f "$L"/lib-dynload/_tkinter.*; find "$P/bin" ! -type d ! -name 'python3.12' ! -name 'python3' -exec rm -f {} +
"$P/bin/python3" -I -c 'import capstone, ctypes, hashlib, json, lzma, sqlite3, ssl, struct, subprocess, tarfile, zlib; assert capstone.cs_version()[0] == 5'
find "$P" -name '__pycache__' -type d -prune -exec rm -rf {} +
tar --uid 0 --gid 0 --uname "" --gname "" -C "$T" -cf - llvm python | xz -T0 -6 > "$OUT"   # (without the account name of the Mac it is made on)
ls -la "$OUT" | awk '{printf "toolkit: %.0f MB\n", $5 / 1048576}'
