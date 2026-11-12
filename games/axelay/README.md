# Axelay

An Atari Falcon 030 port of *Axelay* (US), part of F030SNES. It was started in
the separate repository F030Axelay on 2026-11-04 (from F030CT's template and
F030SCIV's LoROM code) and moved here the same day; that repository is frozen.
The game's 65816 program is translated to 68030 code from the ROM. No source
listing of Axelay exists, so code is found by tracing the ROM from its vectors
(`tools/axl_trace.py`, [analysis/trace-disassembly.md](analysis/trace-disassembly.md)),
plus the per-site lists in `tools/smkx/dispatch_targets.txt`.

Cartridge: LoROM, 1 MiB, no coprocessor. ROM MD5 `699bbdffab13c41fa8d4a9b3c25d60e7`.

## Status (2026-11-04)

- Plays the whole intro story (Konami logo, locket, city, mecha, planets,
  story text, the Axelay fly-in) and reaches the title screen, matching
  snes9x. Before the intro, the sound upload takes ~700 frames (about 80,000
  port handshakes): speed work, not a bug.
- After the title, the attract demo runs past frame 23,000 without a stop
  (fast-forwarded in the patched Hatari). The object handlers are listed
  from the game's tables; not yet checked picture by picture against snes9x.
- The fixes so far and how they were found: [analysis/axelay.md](analysis/axelay.md).

The DSP renderer and the list compositor are the copy the SNES ports share (games/sciv is the reference;
analysis/porting-notes.md, 2026-11-12). `AXLX_LC_FIXED=0` turns the compositor's fixed screen plan off (Mode 7 rows, colour math and HDMA layout splits then go to the
exact renderer); 1 by default.

## Build and run

Put `Axelay (USA).zip` (or the `.sfc`) into `assets/`. The program reads the
ROM at start as `AXELAY.SFC` from the current directory: next to the program
when started from the desktop, in the drive's root when started from `AUTO`.

On the Windows workstation (Git Bash, MSYS2):

```sh
make axl-trace                     # the tracer listing: build/axl_trace/
scripts/make_win.sh axlx           # translate + build build/axlx/AXLX.TOS
scripts/make_win.sh axlx AXLX_FRAMES=8000 AXLX_SNAP_EVERY=1000
PATH=/c/msys64/ucrt64/bin:$PATH python3 scripts/run_smkx.py --fast --timeout 600 --grep SMKX
scripts/make_win.sh build/ppu_snap CC="gcc -pipe"
build/ppu_snap build/axlx/hatari-drive/F00001F40.BIN build/axlx/axelay.sfc build/axlx/oklab555.bin out.ppm
```

`make_win.sh` passes the cross gcc, DOSBox Staging (DSP assembly), TMP/TEMP
and PYTHONHASHSEED as make variables (Git for Windows' make exports no
environment to recipes). The patched Hatari is F030Arcade's `build-ucrt64`
build; it needs `/c/msys64/ucrt64/bin` on PATH or it exits at once. The run
script stages the program in `build/axlx/hatari-drive/AUTO` with the ROM.

Reference pictures: snes9x's libretro core built with MSYS2 mingw64 (`make
platform=win` in `build/snes9x/src/libretro`, source from F030CT), then
`build/s9x_ref <core.dll> build/axlx/axelay.sfc OUT -every 60 1500`.

Keyboard as joypad: arrows = D-pad, X = B, Z = Y, S = A, A = X, Q = L, W = R,
Return = Start, Space = Select, Esc = quit. Scripted input:
`AXLX_INPUT="FRAME:PAD,..."`.
