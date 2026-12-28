#!/bin/bash
# install.sh unpacks one language of GOG's installer: the one asked for, else the Mac's own, else English.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
F="$(sed -n '/^gog_language() {$/,/^}$/p' "$ROOT/install.sh")"; [ -n "$F" ] || { echo "gog_language not found in install.sh"; exit 1; }
eval "$F"
defaults() { printf '%s\n' "$MAC"; }                          # stands in for the Mac's setting
is() { local got; got="$(gog_language "$1")"; [ "$got" = "$2" ] || { echo "FAIL: asked '$1', Mac '$MAC': $got, not $2"; exit 1; }; }
MAC=$'(\n    "fr-CA",\n    "en-US"\n)'; is "" fr-FR; is en en-US; is de de-DE; is es-ES es-ES; is it it-IT
MAC=$'(\n    "en-GB",\n    "fr-FR"\n)'; is "" en-US; is fr fr-FR
MAC=$'(\n    "ja-JP"\n)'; is "" en-US                         # its letters can't be drawn yet
MAC=$'(\n    de\n)'; is "" de-DE
MAC=""; is "" en-US
if gog_language xx 2>/dev/null; then echo "FAIL: an unknown language was accepted"; exit 1; fi
if gog_language ja 2>/dev/null; then echo "FAIL: Japanese was accepted"; exit 1; fi
grep -q 'innoextract --gog -s --language "\$GLANG_ID"' "$ROOT/install.sh" || { echo "FAIL: install.sh doesn't pass the language on"; exit 1; }
echo "GOG installer language: ok"
