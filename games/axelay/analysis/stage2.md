# Stage 2 on the Falcon: its own pictures, 25 a second at the most

Stage 2 is the side-scrolling stage that ends with the two-legged walker. It runs the game's translated
logic, with the hot routines replaced by 68030 code, and a renderer of its own: true colour, 256 x 224, one page.
The rest of the game keeps the normal renderer; the program changes over when the stage starts and ends.

All times are from the patched Hatari `v2.6.1-devel (Dec 23 2026)`, commit `a305097b` (F030Arcade's
`build-ucrt64`), not from a physical Falcon.

## Who does what

1. The game's ticks run (`rt_mark_s2` at each pass of the main loop, `$008CF2`).
2. The 68030 (`src/s2_pic.c`) keeps a *clean bitmap*: the locked background alone, without sprites. It
   follows VRAM, palette and scroll changes and draws only cells that are new or have changed. Everything else about
   the picture goes to the DSP as commands (`src/s2_dsp.h`).
3. The DSP (`falcon/dsp/s2obj.asm`) composes sprites, the other background, the stars, the text and
   the walker's rotated head on top of the locked background, compares with the last picture and sends a
   *run list* by SSI and DMA: "skip so many bytes, n pixels from the clean bitmap" or "n pixels as follows".
4. The 68030 (`falcon/s2_walk.s`) walks the list into the page on the screen, ahead of the beam.

This follows AGENTS.md (the DSP owns composition, the 68030 walks its result), with two exceptions that
remain on the 68030: drawing the locked background's new cells, and deciding which background is locked.

*Locked* means that the bitmap is scrolled by the Videl, so that this background costs nothing while it only
scrolls. BG1 or BG2 is locked, whichever covers more. The other one moves against it, so its pixels must be sent
again in every picture. That is what makes the open sections slow (below). Two rules go before coverage
(`choose_layer`):

- If the game adds a fixed colour (`$2132`, the brightness gradient of the green sections) to only one of the two,
  that one is locked, since only the locked layer can be shaded; unless it is BG2 and BG1 covers everything.
- When the walker's rotated head comes or goes, the choice is made at once: there is no room for the second layer's
  code beside the head's in the DSP (`s2_dsp_layer` sends it again afterwards).

A list can have 60,657 words (a picture in which every pixel is new), and a picture's commands 49,332. The buffers
hold 65,536 and 80,000 (`S2_LISTMAX`, `S2_QUEUE`). With the 40,000 words of before, s3000 hung.

The commands of the next picture go out while the last list is still being made: `falcon/s2_walk.s` queues them in
RAM and a host-port interrupt (HREQ, level 6, vector `$3fc`) feeds the DSP. **This interrupt has only been tried
in Hatari, never on a real Falcon.**

`falcon/s2_live.s` plans pictures and ticks: a picture every second V-blank if it can be done, and as many ticks as
fit, at most `AXLX_S2_PACE` (100) per 100 V-blanks.

## How fast must the game run?

Not 60 ticks a second everywhere: the SNES itself lags here. 60 ticks take it 104 frames at the walker (s15100 and
s16000), 86 in s10000 and 68 in s15600: about 34.6 ticks a second at the walker.

## Rows in pieces

The wall between ceiling and floor goes up and down on its own (s12000 to s14500). Both show the same
background, but ceiling and floor are not a whole number of cells away from the wall's scroll. Such rows
of cells are kept in up to four pieces, each with its own row of the map and line offset (`mix`). When the
wall moves by a line, the ceiling's lines are copied inside the bitmap, and the DSP moves its masks itself (`S2D_SLIDE`,
part of the second layer's code, so not beside a head). At every eighth line of the way the ceiling is at whole cells for
one picture; the rows stay in pieces then, or both changes would redraw them.

Until 2026-12-25 these rows were simply empty: no ceiling and no floor, about 10,000 wrong pixels a picture.
None of the 19 sections' captures shows it; only the captures taken *across* such a change did (`build/s2/ev`).

## Music

A new piece of music used to stop the game for 6.2 s in s13000: the driver's receive loop is a copy of
the SPC700's boot ROM and takes a byte per handshake, and the interpreter stepped through all of it.
`smkx_apu_upload()` (`src/smkx_apu.c`) recognises the loop by its code and copies the block; the unpacker
(`$0086D7`) is C (`src/axl_music.c`). 0.28 s remain. The 64 KB of sound memory are the same afterwards.

## Checking

- **Logic:** `tools/s9x_play.cpp` (snes9x as a library) saves the machine at 19 points of the stage and its memory 60 ticks later;
  `tools/s2_ticks.py` runs the Falcon program from the same states and compares WRAM, VRAM, CGRAM and OAM. The last
  three are identical in all 19. In WRAM three things differ: leftovers below the stack pointer; the sound mailbox
  (`$40`, `$42`, `$384`: when the SPC700 answers); and in four sections `$8A`. The game adds `$52` to it whenever the SNES
  reports too many sprites on a line (`$213E`, at `$02ACDC`), and begins the next picture's sprites elsewhere, so that
  not always the same ones are missing. The Falcon leaves none out and reports none.
- **Pictures on the PC:** `tools/s2_host2.c` runs `s2_pic.c` with a model of the DSP program on
  captured pictures and compares every pixel with snes9x. `-limit` drops sprites as the SNES does at 32 a line; without it the
  Falcon's pictures have *more* of the walker's leg than the SNES shows (up to 1,182 pixels in s15600).
- **The DSP program:** `tools/s2_dspsim.c` runs the assembled program and compares its lists with the model's.
- **In Hatari:** `tools/s2_live.py`: pictures and ticks a second, and the picture after 60 ticks. 15 of the 19 are right
  in every pixel. s5000, s13000 and s14000 differ in line 24 (84 to 120 pixels): the SNES's interrupt
  below the status line is still changing registers while that line is drawn, the Falcon changes them all at once. s15600
  has 936 pixels more of the walker's leg (the sprite limit).
- **Changes:** each section's picture straight after each other section's (342 pairs on the PC): at most 2 pixels wrong.

A difference in s12000 that looked like timing for a long time (239 bytes, another picture) was the translator:
`lda $FFE8,x` carries into the next bank, where the low addresses are WRAM. The search for a free shot of the second weapon
(`$0292E1`) read ROM instead, so that weapon never fired, and `$02934A` would have written into the ROM's copy
([translator-68030.md](translator-68030.md)).

Take captures across changes (music, raster splits, boss entry), not only from steady sections.

## Building

```sh
scripts/make_win.sh axlx AXLX=build/s2p AXLX_S2=1 AXLX_S2_DRAW=2 AXLX_S2_LIVE=1 AXLX_S2_PLAY=1 AXLX_S2_TICKS=0
```

starts the game as usual, but with stage 2 (`AXLX_S2_STAGE`) first. `AXLX_S2_SAFE=1`: the ship is never lost
(for tests). `AXLX_S2_LAYER=0` leaves out the moving background and the stars: faster, but up to 23,000 of the 57,344 pixels
are then wrong, so it is for measurements only.

## Measured

300 ticks from each state with everything on, 2026-12-25. A picture takes two V-blanks at least, so 25 a second is
the most there can be.

| State | Pictures/s | Ticks/s | List words a picture | |
|---|---:|---:|---:|---|
| s700 | 23.3 | 42.0 | 3,900 | the way in |
| s1600 | 23.7 | 27.5 | 6,620 | |
| s2400 | 23.8 | 25.0 | 3,163 | |
| s3000 | 24.1 | 24.1 | 2,139 | |
| s4000 | 13.9 | 13.9 | 19,279 | green field: two full layers against each other |
| s5000 | 15.7 | 15.7 | 15,743 | |
| s6000 | 17.6 | 17.6 | 12,879 | |
| s7000 | 22.6 | 23.2 | 8,084 | |
| s8000 | 20.1 | 21.3 | 10,032 | |
| s9000 | 23.1 | 24.7 | 7,143 | |
| s10000 | 22.2 | 22.2 | 8,134 | |
| s11000 | 18.5 | 18.5 | 11,307 | |
| s12000 | 18.1 | 18.1 | 13,206 | |
| s13000 | 22.8 | 23.6 | 5,230 | |
| s14000 | 17.3 | 18.3 | 3,922 | the wall between ceiling and floor moves |
| s14800 | 24.1 | 30.5 | 9,207 | the walker |
| s15100 | 24.0 | 25.6 | 12,644 | the walker |
| s15600 | 23.9 | 26.7 | 12,641 | the walker |
| s16000 | 23.5 | 36.9 | 11,864 | the walker |

Over 1,000 ticks: s12000 19.2, s13000 18.6, s14000 20.2, s14800 23.9, s15600 23.9, s16000 24.4 pictures a second.

What holds it back:

- **The green field:** the SSI brings 500,000 words a second. 19,000 to 31,000 words a picture take 38 to 62 ms, and
  the 68030 needs another 31 ms to walk them.
- **Changes of scene:** single pictures of 0.4 to 0.8 s when about 1,000 cells are new (in 1,000 ticks once from s12000,
  four times from s13000, three times from s14000).
- **The game's speed:** a tick takes 6.4 to 16.5 ms on average, depending on the state (mean 9.5). Where two do not fit
  beside a picture, the stage runs slower than on the SNES, which does 34.6 ticks a second at the walker and up to 60 elsewhere.
