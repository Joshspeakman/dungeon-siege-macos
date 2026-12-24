# Notices and credits

**Dungeon Siege** © its respective rights holders. This project contains no part of the game. The installer recompiles
the executable of a copy the user owns, after verifying its checksum, and the app reads the game's data from that copy.

In the downloaded app only, to build the game on the player's Mac (`recomp/setup/make_toolkit.sh`):
- **LLVM, Clang and LLD** (Apache-2.0 with LLVM exceptions), with Polly (the same), isl and IMath (both MIT) in them. https://llvm.org
- **Python** (PSF License 2), built by python-build-standalone, with OpenSSL, SQLite, Expat, libffi, mpdecimal, bzip2, XZ
  Utils, libuuid, HACL* and BLAKE2 in it. https://www.python.org, https://github.com/astral-sh/python-build-standalone
- **Capstone** (BSD). https://www.capstone-engine.org

The app has the full license texts in `Contents/Resources/Licenses` (Dungeon Siege menu > Licenses...);
`recomp/setup/licenses.py` puts them there and the release check fails without them.

Used at build time from source (installed into `recomp/.venv` with pip, not redistributed here):
- **Capstone** (BSD) — disassembly for the recompiler. https://www.capstone-engine.org/
- **Unicorn** (GPL-2.0) — x86 emulation, used only by the test suite to compare the recompiled code with the original.
  https://www.unicorn-engine.org/

Specifications and prior work this project learned from:
- Microsoft's published Open Specifications for DirectPlay 8 ([MC-DPL8CS], [MC-DPL8R], [MC-DPLHP]), from which the
  multiplayer's network protocol is implemented; `recomp/tests/dp8test.c` uses their example packets.
- **SiegeFX** (GPL-3.0) and **OpenSiege** (GPL-3.0), open-source reimplementations of the engine; no code was taken
  from them.
- `src/dsr/dsr_snapshot.bin` records the device capabilities that DirectDraw reports on Windows 11 with an NVIDIA
  driver, so that the game sees a consistent Direct3D 7 device.
- The launch window uses Copperplate, a font that ships with macOS (not distributed here), and draws its artwork from
  the player's own game files at run time.
