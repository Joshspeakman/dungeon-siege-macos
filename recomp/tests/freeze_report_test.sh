#!/usr/bin/env bash
# What a freeze report says about locks and swallowed errors, on the real runtime with stand-in game code; no game
# files required. SEH=<file> tries another seh.c.
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d "${TMPDIR:-/tmp}/ds1-freeze.XXXXXX"); trap 'rm -rf "${T:?}"' EXIT
python3 "$R/tools/gen_imptab.py" "$T/imptab.c" "$R"/runtime/win32/*.c
P=()
for f in "$R/tests/swallowed_error_test.c" "$R/runtime/rt.c" "$R"/runtime/win32/*.c "$T/imptab.c"; do
    s="$f"; case "$f" in */seh.c) s="${SEH:-$f}";; esac
    clang -c -O1 -g -Wno-everything -I "$R/runtime" -I "$R/runtime/win32" -o "$T/$(basename "$f" .c).o" "$s" & P+=($!)
done
for p in "${P[@]}"; do wait "$p"; done
clang -o "$T/t" "$T"/*.o -Wl,-undefined,dynamic_lookup -framework CoreText -framework CoreGraphics -framework CoreFoundation -framework AudioToolbox -lz
"$T/t"
[ -z "${SEH:-}" ] || exit 0
OUT=$("$T/t" "$T" 2>/dev/null | tail -1); echo "== $(basename "$OUT")"; sed -n '/^LOCKS HELD/,/^LOADED/p' "$OUT"
want() { grep -qE -- "$1" "$OUT" || { echo "FAIL: not in the report: $1"; exit 1; }; }
no() { ! grep -qE -- "$1" "$OUT" || { echo "FAIL: in the report: $1"; exit 1; }; }
want 'held 32 deep by Windows thread 0x'
want ' 1: .*x86 00404040'; want ' 2: .*x86 00404050'; want ' 3: .*x86 00404080'; want 'and 9 more the same, frames 2 to 10'; want 'levels above 12 not recorded'
no '00404060'; no '00404020'
want 'error c0000094 .*5 times'; want 'was held \(2 deep\)'; no '406d1388'
want 'error e0000004 '; want 'error e0000005 '                        # one swallowed while cleaning up for the other: both listed
want 'error c0000005 in f_test_read'; want 'the last was a read of x86 address'; want '3 inside the handler of another error'
OUT=$("$T/t" "$T" many 2>/dev/null | tail -1)                         # a full list keeps the newest
want 'error e0010027 '; no 'error e0010000 '; want 'earlier ones not listed'
echo "freeze report: locks and swallowed errors listed"
