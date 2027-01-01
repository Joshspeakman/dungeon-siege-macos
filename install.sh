#!/bin/bash
# install.sh --game-dir <GOG "Dungeon Siege" folder> [--app-dir DIR] [--data-dir DIR] [--in-place]
# install.sh --gog-installer <setup_dungeon_siege_*.exe>      (GOG offline installer; needs: brew install innoextract)
#            [--language en|fr|de|es|it]  which of the installer's languages to unpack; without it, the Mac's own when the
#                                      installer has it, otherwise English
# install.sh --steam [folder]          the Steam edition (app 39190), downloaded on the Mac through Steam's console
#                                      (steam://open/console, then: download_depot 39190 39191); without a folder,
#                                      Steam's download location is used. It is copied into the data folder. A build
#                                      from it plays with GOG copies (it presents the GOG 1.11.1 identity in
#                                      multiplayer; DS_STEAM_IDENTITY=steam keeps Steam's own).
# install.sh --yesterhaven <folder|DungeonSiegeYesterhaven.exe>  adds Gas Powered Games' free Yesterhaven multiplayer
#                                      adventure (Yesterhaven.dsmap and Yesterhaven.dsres, found anywhere under <folder>,
#                                      or taken out of its installer); on its own or with the above. Without it, an
#                                      install downloads Yesterhaven's installer from the Internet Archive (hash-checked)
#                                      when the Mods folder doesn't have it yet, and the launcher's banner (Dungeon
#                                      Siege's key art from Steam's store); --no-downloads skips both.
# install.sh --expansion <folder>      adds Legends of Aranna from your own copy (Expansion.dsres, Expansion.dsmap and
#                                      ExpVoices.dsres, plus XPRes.dsres/XPMap.dsmap if present, found anywhere under
#                                      <folder>, e.g. the installed game's DSLOA folder or the disc); only the data is
#                                      used, never DSLOA.exe. Choose "Legends of Aranna" in the launcher.
# install.sh --mods <folder>           adds every mod archive (.dsres/.dsmap that is not the game's or the expansion's
#                                      own) found anywhere under <folder> to the Mods list (tick them in the launcher;
#                                      known ones start ticked). Mods this project may redistribute (mods/) are always
#                                      added. Credits: docs/MODS.md.
# install.sh --benchmark <DSBenchmark.EXE>  adds Gas Powered Games' Dungeon Siege Benchmark from its installer (only its
#                                      two archives are taken out; the installer is not run). Choose "Benchmark" in
#                                      the launcher's Game row; results go to <data>/Benchmarks. See docs/BENCHMARK.md.
# install.sh --collection <folder>     everything from one backup folder: the GOG game (offline installer or game
#                                      folder), Legends of Aranna, Yesterhaven and mods, saves and launcher settings;
#                                      the game is copied into the data folder, so the backup can be put away again.
# install.sh --save-collection <folder>  writes that backup folder from this Mac's current setup.
# install.sh --nightly                 installs "Dungeon Siege Nightly.app" next to the stable app: the newest
#                                      experimental work (the repository's nightly branch, fetched from GitHub and
#                                      built in build/nightly; this checkout is left as it is). It shares the data
#                                      folder (saves, settings, mods) with the stable app. Run it again to update.
#
# With no game option, the game folder of an app already installed is used again (reinstall or update).
#
# Builds the natively recompiled Dungeon Siege from your own copy of the GOG 1.11.1 game and installs
# "Dungeon Siege Native.app" (no Wine, no Rosetta). The game folder is only read: settings, saves and logs go to the
# data folder (default ~/Games/DungeonSiegeNative). Needs the Xcode command line tools and python3 (the recompiler
# installs capstone and unicorn with pip into recomp/.venv).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
GAME=""; GOG_EXE=""; YH=""; LOA=""; MODS=""; BENCH=""; NODL="${DS_NO_DOWNLOADS:-}"; COL=""; SAVECOL=""; APPS="$HOME/Applications"; DATA="$HOME/Games/DungeonSiegeNative"
NIGHTLY=""; AS_NIGHTLY=""; STEAM=""; GLANG=""; ARGS=()
STEAM_SHA=c408ef77b39484d8ad82ba17859cf1e60b24d3baf6d429283a52b886d67f33ab
STEAM_DEPOT="$HOME/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS/steamapps/content/app_39190/depot_39191"
IN_PLACE=""
while [ $# -gt 0 ]; do
  case "$1" in --in-place) IN_PLACE=1; ARGS+=("$1"); shift; continue;; esac
  case "$1" in --nightly) NIGHTLY=1; shift; continue;; --as-nightly) AS_NIGHTLY=1; shift; continue;; esac
  ARGS+=("$1"); [ $# -gt 1 ] && case "$1" in --*) case "$2" in --*) ;; *) ARGS+=("$2");; esac;; esac
  if [ "$1" = --steam ]; then if [ $# -gt 1 ] && [ "${2#--}" = "$2" ]; then STEAM="$2"; shift 2; else STEAM="$STEAM_DEPOT"; shift; fi; continue; fi
  case "$1" in
    --game-dir) GAME="$2"; shift 2;; --gog-installer) GOG_EXE="$2"; shift 2;; --language) GLANG="$2"; shift 2;; --app-dir) APPS="$2"; shift 2;; --data-dir) DATA="$2"; shift 2;;
    --no-downloads) NODL=1; shift;; --yesterhaven) YH="$2"; shift 2;; --expansion) LOA="$2"; shift 2;; --mods) MODS="$2"; shift 2;; --benchmark) BENCH="$2"; shift 2;;
    --collection) COL="$2"; shift 2;; --save-collection) SAVECOL="$2"; shift 2;;
    *) echo "unknown option $1"; exit 1;;
  esac
done
# GOG's offline installer holds the game in six languages, whose files have the same names: unpacked together, the last
# one (Japanese) replaces the others. gog_language [asked for]: the one to unpack, as innoextract names it.
gog_language() {
  local l="${1:-}"
  [ -n "$l" ] || l="$(defaults read -g AppleLanguages 2>/dev/null | sed -n 's/^[^A-Za-z]*\([a-z][a-z]\).*/\1/p' | head -1 || true)"
  case "$l" in
    fr*) echo fr-FR;; de*) echo de-DE;; es*) echo es-ES;; it*) echo it-IT;; en*) echo en-US;;
    *) if [ -n "${1:-}" ]; then echo "--language takes en, fr, de, es or it" >&2; return 1; fi; echo en-US;;
  esac
}
GLANG_ID="$(gog_language "$GLANG")" || exit 1
# the stable app, or (--as-nightly, used by --nightly) the nightly one next to it
APP_NAME="Dungeon Siege Native"; APP_SHOWN="Dungeon Siege"; APP_ID=native; APP_LOG=DungeonSiegeNative
[ -n "$AS_NIGHTLY" ] && { APP_NAME="Dungeon Siege Nightly"; APP_SHOWN="Dungeon Siege Nightly"; APP_ID=nightly; APP_LOG=DungeonSiegeNightly; }
# the game folder an installed app uses (for reinstalls and updates without options)
installed_game() {     # the game folder an installed app was set up with
  local a L v x; for a in "Dungeon Siege Native" "Dungeon Siege Nightly"; do
    L="$APPS/$a.app/Contents/MacOS/launcher"; [ -f "$L" ] || continue
    v="$(grep -m1 '^DEF_GAME=' "$L" | cut -d= -f2-)"           # current launchers: shell-quoted (printf %q)
    if [ -n "$v" ]; then eval "x=$v"; printf '%s\n' "$x"; return 0; fi
    sed -n 's/^GAME="\${DS_GAME_DIR:-\(.*\)}"; DATA=.*/\1/p' "$L" | head -1; return 0   # older ones: inline
  done; return 0
}
# --nightly: fetch the nightly branch into build/nightly and let its own install.sh install the nightly app
if [ -n "$NIGHTLY" ] && [ -z "$AS_NIGHTLY" ]; then
  command -v git >/dev/null || { echo "git is needed for --nightly"; exit 1; }
  W="$HERE/build/nightly"; echo "== fetching the nightly branch"
  git -C "$HERE" fetch -q origin nightly
  git -C "$HERE" worktree prune
  if [ -e "$W/.git" ]; then git -C "$W" checkout -q -f --detach origin/nightly
  else mkdir -p "$HERE/build"; git -C "$HERE" worktree add -q -f --detach "$W" origin/nightly; fi
  echo "== nightly: $(git -C "$W" log -1 --format='%h %s')"
  [ -e "$W/recomp/.venv" ] || [ ! -d "$HERE/recomp/.venv" ] || ln -s "$HERE/recomp/.venv" "$W/recomp/.venv"   # share the tools
  if [ -z "$GAME$GOG_EXE$COL$STEAM" ]; then G="$(installed_game)"; [ -n "$G" ] && ARGS+=(--game-dir "$G"); fi
  exec "$W/install.sh" --as-nightly ${ARGS[@]+"${ARGS[@]}"}
fi
# Yesterhaven: the map and its resources go to the Mods list (<data>/mods; ticked by default, for both games); the
# launcher links ticked mods into the data folder's view of the game folder, which the game sees as its own Maps and
# Resources folders. The game folder itself is not touched.
yesterhaven() {
  if [ -f "$YH" ]; then        # its installer: the two archives taken out of it (recomp/tools/extract_installer.py checks it)
    mkdir -p "$DATA/mods"; python3 "$HERE/recomp/tools/extract_installer.py" "$YH" "$DATA/mods" | sed 's/^/   /'
    echo "== Yesterhaven added to the Mods list: host a multiplayer game and choose it under Map Settings"; return
  fi
  local m r; m="$(find "$YH" -iname Yesterhaven.dsmap -print -quit 2>/dev/null)"; r="$(find "$YH" -iname Yesterhaven.dsres -print -quit 2>/dev/null)"
  [ -n "$m" ] && [ -n "$r" ] || { echo "Yesterhaven.dsmap and Yesterhaven.dsres not found under $YH"; exit 1; }
  for f in "$m" "$r"; do   # Dungeon Siege archives ("DSigTank") made for Yesterhaven
    [ "$(head -c 8 "$f")" = DSigTank ] && head -c 4096 "$f" | LC_ALL=C tr -d '\000' | LC_ALL=C grep -a Yesterhaven >/dev/null || { echo "$f is not a Yesterhaven archive"; exit 1; }
  done
  mkdir -p "$DATA/mods"
  cp "$m" "$DATA/mods/Yesterhaven.dsmap"; cp "$r" "$DATA/mods/Yesterhaven.dsres"
  echo "== Yesterhaven added to the Mods list: host a multiplayer game and choose it under Map Settings"
}
# Mods: every Dungeon Siege archive under the folder that is not part of the game or the expansion goes to <data>/mods
# (the launcher's Mods list); the project's own redistributable mods (mods/ in this repository) too
mods() {
  local src="$1" f n count=0; mkdir -p "$DATA/mods"
  while IFS= read -r -d '' f; do
    n="$(basename "$f")"
    case "$(printf %s "$n" | tr '[:upper:]' '[:lower:]')" in
      language.dsres|logic.dsres|objects.dsres|terrain.dsres|sound.dsres|voices.dsres|devlogic.dsres|world.dsmap|mpworld.dsmap) continue;;
      expansion.dsres|expansion.dsmap|expvoices.dsres|xpres.dsres|xpmap.dsmap) continue;;
    esac
    [ "$(head -c 8 "$f")" = DSigTank ] || continue
    cp "$f" "$DATA/mods/$n"; echo "   mod: $n"; count=$((count + 1))
  done < <(find "$src" \( -iname '*.dsres' -o -iname '*.dsmap' \) -type f -print0 2>/dev/null)
  echo "== $count mod archive(s) from $src added to the Mods list (tick them in the launcher)"
}
# Free add-ons fetched at install: Yesterhaven, Gas Powered Games' free multiplayer adventure, from the Internet Archive's
# copy of its installer (not redistributed by this project: downloaded from there and checked), unless it's already in
# the Mods folder or --no-downloads / DS_NO_DOWNLOADS=1
YH_URL=https://archive.org/download/DungeonSiegeYesterhaven/DungeonSiegeYesterhaven.exe
free_mods() {
  [ -z "$NODL" ] || return 0
  [ -f "$DATA/mods/Yesterhaven.dsmap" ] && [ -f "$DATA/mods/Yesterhaven.dsres" ] && return 0
  local f="$DATA/downloads/DungeonSiegeYesterhaven.exe"; mkdir -p "$DATA/downloads" "$DATA/mods"
  if [ ! -f "$f" ]; then
    echo "== downloading Yesterhaven (53 MB) from the Internet Archive"
    curl -fsSL --retry 2 -o "$f.part" "$YH_URL" && mv "$f.part" "$f" || { rm -f "$f.part"; echo "   (download failed; add it later with --yesterhaven)"; return 0; }
  fi
  python3 "$HERE/recomp/tools/extract_installer.py" "$f" "$DATA/mods" | sed 's/^/   /' \
    && echo "== Yesterhaven added to the Mods list (Gas Powered Games' free multiplayer adventure)" \
    || echo "   ($f is not the expected installer; add Yesterhaven later with --yesterhaven)"
}
# The launcher's banner: Dungeon Siege's key art from Steam's public store CDN (app 39190), for the launch window on this
# Mac only (not redistributed by this project); without it the window shows its title plaque. Skipped by --no-downloads.
ART_URL=https://cdn.cloudflare.steamstatic.com/steam/apps/39190/library_hero.jpg
launcher_art() {
  [ -z "$NODL" ] || return 0
  local f="$DATA/art/banner.jpg"; [ -s "$f" ] && return 0
  mkdir -p "$DATA/art"
  if curl -fsSL --retry 2 -o "$f.part" "$ART_URL" && [ "$(head -c 3 "$f.part" | xxd -p)" = ffd8ff ] && [ "$(wc -c < "$f.part")" -gt 50000 ]; then
    mv "$f.part" "$f"; echo "== the launcher's banner: Dungeon Siege's key art, from Steam's store"
  else rm -f "$f.part"; echo "   (the launcher's banner couldn't be downloaded; the window shows its title plaque)"; fi
}
bundled_mods() { [ -d "$HERE/mods" ] && find "$HERE/mods" -iname '*.dsres' -o -iname '*.dsmap' | grep -q . && mods "$HERE/mods" >/dev/null && echo "== the project's bundled mods added to the Mods list" || true; }
# Legends of Aranna: its archives go to <data>/expansion, a read-only layer the game sees over its own folder when the
# expansion is chosen in the launcher (other .dsres files next to them, such as mods, are left out)
expansion() {
  local f n src; mkdir -p "$DATA/expansion/Resources" "$DATA/expansion/Maps"
  for n in Expansion.dsres ExpVoices.dsres Expansion.dsmap XPRes.dsres XPMap.dsmap; do
    src="$(find "$LOA" -iname "$n" -print -quit 2>/dev/null)"
    if [ -z "$src" ]; then
      case "$n" in XP*) continue;; *) echo "$n not found under $LOA"; exit 1;; esac
    fi
    [ "$(head -c 8 "$src")" = DSigTank ] || { echo "$src is not a Dungeon Siege archive"; exit 1; }
    case "$n" in *.dsmap) f="$DATA/expansion/Maps/$n";; *) f="$DATA/expansion/Resources/$n";; esac
    cp "$src" "$f"
  done
  echo "== Legends of Aranna installed in $DATA/expansion: choose it in the launcher's Game row"
}
# The Dungeon Siege Benchmark: its two archives, taken out of GPG's installer (recomp/tools/extract_installer.py checks
# it), go to <data>/benchmark, kept apart from the mods: the launcher links them in only for a benchmark run
benchmark() {
  [ -f "$BENCH" ] || { echo "no such file: $BENCH"; exit 1; }
  python3 "$HERE/recomp/tools/extract_installer.py" "$BENCH" "$DATA/benchmark" | sed 's/^/   /'
  echo "== the Dungeon Siege Benchmark is installed: choose \"Benchmark\" in the launcher's Game row"
}
GOG_SHA=41f14b145e030f2decd95e9f434ccd1de0729ba13d1c5628c4bd9536ee938a02
DOCS="$DATA/drive_c/Users/player/Documents"
# --save-collection: the game folder, the expansion's archives, the mods, saves and launcher settings, in one folder
if [ -n "$SAVECOL" ]; then
  G="$(installed_game)"
  [ -n "$G" ] && [ -f "$G/DungeonSiege.exe" ] || { echo "the installed app's game folder was not found; install first"; exit 1; }
  mkdir -p "$SAVECOL"; echo "== saving the collection in $SAVECOL"
  rsync -a "$G/" "$SAVECOL/Dungeon Siege/"
  [ -d "$DATA/expansion" ] && rsync -a "$DATA/expansion/" "$SAVECOL/Legends of Aranna/"
  [ -d "$DATA/mods" ] && rsync -a "$DATA/mods/" "$SAVECOL/Mods/"
  for d in "Dungeon Siege" "Dungeon Siege LOA"; do [ -d "$DOCS/$d" ] && rsync -a "$DOCS/$d/" "$SAVECOL/Saves/$d/"; done
  for f in launcher.plist camera.txt; do [ -f "$DATA/$f" ] && mkdir -p "$SAVECOL/Settings" && cp "$DATA/$f" "$SAVECOL/Settings/"; done
  cat > "$SAVECOL/README.txt" <<EOF
Dungeon Siege Native collection, saved $(date '+%Y-%m-%d'). To set up a Mac from it:
  git clone <this project> && cd dungeon-siege-macos && ./install.sh --collection "/path/to/this folder"
Contents: the GOG game ("Dungeon Siege"), Legends of Aranna's archives, mods, saves and settings ("Saves",
"Settings"). Keep it private: it holds your own copies of the games.
EOF
  du -sh "$SAVECOL" | sed 's/^/== collection size: /'
  exit 0
fi
# --collection: find everything in the backup folder
if [ -n "$COL" ]; then
  [ -d "$COL" ] || { echo "no such folder: $COL"; exit 1; }
  inst="$(find "$COL" -maxdepth 3 -iname 'setup_dungeon_siege*.exe' -print -quit 2>/dev/null)"
  exe=""; while IFS= read -r -d '' f; do case "$(shasum -a 256 "$f" | cut -d' ' -f1)" in "$GOG_SHA"|"$STEAM_SHA") exe="$f"; break;; esac; done \
    < <(find "$COL" -maxdepth 4 -iname 'DungeonSiege.exe*' -type f -print0 2>/dev/null)
  if [ -n "$exe" ]; then         # a game folder: copied into the data folder, so the app does not depend on the backup
    mkdir -p "$DATA"; echo "== copying the game from $(dirname "$exe") into $DATA/gog-game"
    rsync -a --exclude 'DungeonSiege.exe.*' "$(dirname "$exe")/" "$DATA/gog-game/"
    case "$(shasum -a 256 "$DATA/gog-game/DungeonSiege.exe" 2>/dev/null | cut -d' ' -f1)" in "$GOG_SHA"|"$STEAM_SHA") ;; *) cp "$exe" "$DATA/gog-game/DungeonSiege.exe";; esac
    GAME="$DATA/gog-game"
  elif [ -n "$inst" ]; then GOG_EXE="$inst"
  else echo "no Dungeon Siege 1.11.1 (GOG offline installer, GOG or Steam game folder) found in $COL"; exit 1; fi
  [ -n "$(find "$COL" -maxdepth 4 -iname Expansion.dsres -print -quit 2>/dev/null)" ] && LOA="$COL"   # its archives are found by name
  MODS="$COL"
  for d in "Dungeon Siege" "Dungeon Siege LOA"; do      # saves and settings, unless this Mac already has its own
    if [ -d "$COL/Saves/$d" ] && [ ! -d "$DOCS/$d" ]; then mkdir -p "$DOCS"; rsync -a "$COL/Saves/$d/" "$DOCS/$d/"; echo "== restored $d saves and settings"; fi
  done
  for f in launcher.plist camera.txt; do
    if [ -f "$COL/Settings/$f" ] && [ ! -f "$DATA/$f" ]; then mkdir -p "$DATA"; cp "$COL/Settings/$f" "$DATA/"; fi
  done
fi
if [ -n "$YH$LOA$MODS$BENCH" ]; then
  [ -z "$YH" ] || yesterhaven
  [ -z "$LOA" ] || expansion
  [ -z "$MODS" ] || mods "$MODS"
  [ -z "$BENCH" ] || benchmark
  bundled_mods; free_mods; launcher_art
  [ -n "$GAME$GOG_EXE$STEAM" ] || exit 0
fi
if [ -n "$STEAM" ]; then          # the Steam download, copied into the data folder (Steam may clean up its download area)
  [ -f "$STEAM/DungeonSiege.exe" ] || { echo "no DungeonSiege.exe in $STEAM; download it in Steam's console: download_depot 39190 39191"; exit 1; }
  [ "$(shasum -a 256 "$STEAM/DungeonSiege.exe" | cut -d' ' -f1)" = "$STEAM_SHA" ] || { echo "$STEAM/DungeonSiege.exe is not Steam's Dungeon Siege 1.11.1"; exit 1; }
  mkdir -p "$DATA"; echo "== copying the Steam edition from $STEAM into $DATA/steam-game"
  rsync -a "$STEAM/" "$DATA/steam-game/"; GAME="$DATA/steam-game"
fi
if [ -n "$GOG_EXE" ]; then       # unpack the installer into the data folder; the app reads the game from there
  [ -f "$GOG_EXE" ] || { echo "no such file: $GOG_EXE"; exit 1; }
  command -v innoextract >/dev/null || { echo "innoextract is needed for --gog-installer: brew install innoextract"; exit 1; }
  # unpacked beside the last good unpacking and swapped in only when innoextract has finished, so a failed or
  # interrupted unpacking leaves that one as it was
  X="$DATA/gog-extract"; rm -rf "$X.new"; mkdir -p "$X.new"; echo "== unpacking $GOG_EXE ($GLANG_ID; --language en, fr, de, es or it chooses another)"
  # GOG's offline installer can come in parts (setup_….exe plus setup_…-1.bin, …): innoextract reads the .bin parts
  # from beside the .exe by their names, so only the .exe is given; nothing needs joining.
  innoextract --gog -s --language "$GLANG_ID" -d "$X.new" "$GOG_EXE" || {
    rm -rf "$X.new"
    b="${GOG_EXE%.exe}"; missing=""; [ -f "$b-1.bin" ] || missing=" ($(basename "$b")-1.bin is not there)"
    echo "unpacking failed$missing: the installer's .bin parts have to be in the same folder as the .exe, with the"
    echo "names GOG gave them; give install.sh only the .exe. If they are there, download them again (a part may be incomplete)."
    exit 1; }
  rm -rf "$X"; mv "$X.new" "$X"
  GAME="$(dirname "$(find "$X" -name DungeonSiege.exe -print -quit)")"
  [ -f "$GAME/DungeonSiege.exe" ] || { echo "DungeonSiege.exe not found in the installer"; exit 1; }
fi
[ -n "$GAME" ] || GAME="$(installed_game)"
[ -n "$GAME" ] || { echo "usage: install.sh --game-dir <Dungeon Siege folder> | --gog-installer <setup_dungeon_siege_*.exe> | --steam [folder]"; exit 1; }
for tool in clang python3; do command -v $tool >/dev/null || { echo "$tool is missing: install the Xcode command line tools (xcode-select --install)"; exit 1; }; done
[ "$(uname -m)" = arm64 ] || { echo "the native build is for Apple Silicon Macs"; exit 1; }
EXE="$GAME/DungeonSiege.exe"; [ -f "$GAME/DungeonSiege.exe.orig" ] && EXE="$GAME/DungeonSiege.exe.orig"
for cand in "$GAME/DungeonSiege.exe.orig-fpscap" "$GAME/DungeonSiege.exe.orig" "$GAME/DungeonSiege.exe"; do
  [ -f "$cand" ] && case "$(shasum -a 256 "$cand" | cut -d' ' -f1)" in "$GOG_SHA"|"$STEAM_SHA") EXE="$cand"; break;; esac
done
echo "== recompiling $EXE (a few minutes)"
"$HERE/recomp/build.sh" "$EXE"
"$HERE/recomp/tools/build_app.sh" "$HERE/recomp/work/full" >/dev/null

# absolute and without a trailing slash before they are compared (is the game already the data folder's copy?) and
# kept (the launcher and the updater use them from any working directory)
mkdir -p "$DATA" "$APPS"; DATA="$(cd "$DATA" && pwd)"; APPS="$(cd "$APPS" && pwd)"; GAME="$(cd "$GAME" && pwd)"
A="$APPS/$APP_NAME.app"; echo "== installing $A"
# the new app is put together beside the installed one (N) and only swapped in once it is complete, so an install or
# update that stops part way (a full disk, a failed copy, the window closed) leaves the app that was there as it was
N="$A.new"; rm -rf "$N"; trap 'rm -rf "$N"' EXIT
mkdir -p "$N/Contents/MacOS" "$N/Contents/Resources"
cp "$HERE/recomp/work/full/app/DungeonSiegeNative" "$HERE/recomp/work/full/app/shaders.metal" "$HERE/recomp/work/full/app/dsr_snapshot.bin" "$N/Contents/MacOS/"
cp "$HERE/recomp/work/DungeonSiege.exe" "$N/Contents/Resources/DungeonSiege.exe"
# The game is copied into the data folder (game-files) and the app reads it from there, so the folder it was installed
# from is no longer needed and can be deleted. On a Mac the copy is an APFS clone: it takes no extra space. Updates and
# reinstalls keep using the copy. --in-place reads the given folder instead (nothing is copied).
if [ -z "$IN_PLACE" ]; then case "$GAME/" in "$DATA"/*) ;; *)
  GF="$DATA/game-files"; echo "== copying the game from $GAME into $GF"
  mkdir -p "$DATA"; rm -rf "$GF.part"
  if [ "$(uname -s)" = Darwin ]; then cp -cRL "$GAME" "$GF.part" 2>/dev/null || { rm -rf "$GF.part"; cp -RL "$GAME" "$GF.part"; }
  else cp -RL --reflink=auto "$GAME" "$GF.part"; fi
  rm -rf "$GF"; mv "$GF.part" "$GF"
  echo "== the app reads the game from $GF: $GAME is no longer needed (delete it to free the space)"; GAME="$GF";;
esac; fi
Q_APPS=$(printf '%q' "$APPS")
Q_GAME=$(printf '%q' "$GAME"); Q_DATA=$(printf '%q' "$DATA")      # shell-quoted: any folder name is only data
# updates from the launcher: the branch this app follows (main, or nightly for Nightly), the commit it was built from and
# the checkout it was installed from; its updater fetches the branch into a worktree there and rebuilds the app from it
U_BRANCH=main; U_DIR=stable; [ -n "$AS_NIGHTLY" ] && { U_BRANCH=nightly; U_DIR=nightly; }
U_REPO="$(git -C "$HERE" rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)"; U_REPO="${U_REPO%/.git}"
U_BUILT="$(git -C "$HERE" rev-parse HEAD 2>/dev/null || true)"
if [ -n "$U_REPO" ] && [ -n "$U_BUILT" ] && git -C "$U_REPO" remote get-url origin >/dev/null 2>&1; then
  cat > "$N/Contents/MacOS/update" <<UPDATE
#!/bin/bash
# $APP_NAME updater (generated by install.sh): "update --check" prints the newest commit of $U_BRANCH on GitHub;
# "update" fetches it into a worktree of the checkout this app was installed from and rebuilds the app from it
set -euo pipefail
REPO=$(printf '%q' "$U_REPO"); BRANCH=$U_BRANCH; W="\$REPO/build/$U_DIR"
export GIT_TERMINAL_PROMPT=0                              # never wait for a password prompt
if [ "\${1:-}" = --check ]; then git -C "\$REPO" ls-remote origin "refs/heads/\$BRANCH" | cut -f1; exit 0; fi
echo "== fetching \$BRANCH from GitHub"
git -C "\$REPO" fetch -q origin "\$BRANCH"
git -C "\$REPO" worktree prune
if [ -e "\$W/.git" ]; then git -C "\$W" checkout -q -f --detach "origin/\$BRANCH"
else mkdir -p "\$REPO/build"; git -C "\$REPO" worktree add -q -f --detach "\$W" "origin/\$BRANCH"; fi
echo "== \$BRANCH: \$(git -C "\$W" log -1 --format='%h %s')"
[ -e "\$W/recomp/.venv" ] || [ ! -d "\$REPO/recomp/.venv" ] || ln -s "\$REPO/recomp/.venv" "\$W/recomp/.venv"   # share the tools
exec "\$W/install.sh" --game-dir $Q_GAME --data-dir $Q_DATA --app-dir $Q_APPS $( [ -n "$IN_PLACE" ] && echo "--in-place" )$( [ -n "$AS_NIGHTLY" ] && echo " --as-nightly" )
UPDATE
  chmod +x "$N/Contents/MacOS/update"
fi
cat > "$N/Contents/MacOS/launcher" <<LAUNCH
#!/bin/bash
# $APP_NAME launcher (generated by install.sh)
DEF_GAME=$Q_GAME
DEF_DATA=$Q_DATA
GAME="\${DS_GAME_DIR:-\$DEF_GAME}"; DATA="\${DS_NATIVE_DATA:-\$DEF_DATA}"; DOCS="\$DATA/drive_c/Users/player/Documents"
mkdir -p "\$DOCS"
mkdir -p "\$DATA"
L="\$DATA/$APP_LOG.log"                                   # keep the log small: previous one as .old
[ -f "\$L" ] && [ "\$(stat -f %z "\$L")" -gt 5000000 ] && mv -f "\$L" "\$DATA/$APP_LOG.old.log"
B="\$(cd "\$(dirname "\$0")" && pwd)"
export DS_LOG_FILE="\$L"                                    # crash reports attach this app's own log
[ -x "\$B/update" ] && export DS_UPDATER="\$B/update" DS_UPDATE_BRANCH=$U_BRANCH DS_BUILT_COMMIT=$U_BUILT   # the launcher's Updates row
exec "\$B/DungeonSiegeNative" --exe "\$B/../Resources/DungeonSiege.exe" --game "\$GAME" --data "\$DATA" 2>>"\$DATA/$APP_LOG.log"
LAUNCH
chmod +x "$N/Contents/MacOS/launcher"
# The app's executable is the game itself (macOS recognises a game, and turns on Game Mode, only for a bundle whose
# executable is the program): it reads these settings when opened (the launcher script above is for the terminal)
P="$N/Contents/Resources/launch.plist"; plutil -create xml1 "$P"
plutil -insert game -string "$GAME" "$P"; plutil -insert data -string "$DATA" "$P"; plutil -insert log -string "$APP_LOG" "$P"
plutil -insert exe -string DungeonSiege.exe "$P"; plutil -insert branch -string "$U_BRANCH" "$P"; plutil -insert built -string "$U_BUILT" "$P"
cat > "$N/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>$APP_NAME</string>
  <key>CFBundleDisplayName</key><string>$APP_SHOWN</string>
  <key>CFBundleIdentifier</key><string>io.github.dungeon-siege-macos.$APP_ID</string>
  <key>CFBundleExecutable</key><string>DungeonSiegeNative</string>
  <key>CFBundleIconFile</key><string>icon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>1.11.1</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
  <key>GCSupportsGameMode</key><true/>
  <key>LSMinimumSystemVersion</key><string>13.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSLocalNetworkUsageDescription</key><string>Dungeon Siege looks for and hosts multiplayer games on your local network.</string>
</dict></plist>
PLIST
I="$(mktemp -d)"
if python3 "$HERE/recomp/tools/extract_icon.py" "$EXE" "$I/ds.ico" 2>/dev/null && sips -s format png "$I/ds.ico" --out "$I/ds.png" >/dev/null 2>&1; then
  sips -z 512 512 "$I/ds.png" --out "$I/ds512.png" >/dev/null
  if [ -n "$AS_NIGHTLY" ] && clang -fobjc-arc -framework AppKit "$HERE/recomp/tools/nightly_icon.m" -o "$I/nightly_icon" 2>/dev/null \
     && "$I/nightly_icon" "$I/ds512.png" "$I/n.png" && sips -z 512 512 "$I/n.png" --out "$I/ds512.png" >/dev/null; then :; fi   # dark tile, NIGHTLY band
  sips -s format icns "$I/ds512.png" --out "$N/Contents/Resources/icon.icns" >/dev/null 2>&1 || true
fi
rm -rf "$I"
codesign --force --deep --sign - "$N" >/dev/null 2>&1 || true
rm -rf "$A.old"                                               # the swap: the old app goes only now
[ ! -e "$A" ] || mv "$A" "$A.old"
if ! mv "$N" "$A"; then [ ! -e "$A.old" ] || mv "$A.old" "$A"; echo "could not put the new app in place: the one that was there is kept"; exit 1; fi
rm -rf "$A.old"
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f "$A" 2>/dev/null || true
bundled_mods; free_mods; launcher_art
echo "== done: $A (data in $DATA)"
