# Mode 7: what reaching 25 pictures/s requires

2026-09-26. Investigation of the current four-plane, 256x224 renderer.
25 pictures/s means a complete picture every 40 ms, including preparation,
transfers and presentation in steady state. This investigation does **not**
establish that an exact full-resolution renderer can meet that target.

The current DSP needs a substantial redesign. The newest TILE0 cache is
useful, but the frozen one-/two-player pictures still take 212/201 ms with
output. Even the Mode 7 sample loops alone exceed 40 ms in the instruction
budget below. Optimising only shifts, waits or c2p will not close this gap.

## Reproducible baseline

All timings here are **emulated**, using only
`../../../F030Arcade/third_party/hatari/build/src/hatari`,
`v2.6.1-497-g639fadf6`, compiled 2026-09-22 21:37:14. Binary SHA-256:
`b3279c6de6893a666e8e3c87b65eb4cf69f10f296a098b39272f7757731f1f7d`.
The profiler reports 32,084,988 DSP clocks/s; 40 ms is 1,283,400 clocks.
These are not physical Falcon measurements or sustained game frame rates.

The working tree was already modified. Sources were frozen in
`build/m7-audit-20260926/`, with `manifest.json`; no production renderer
source was edited by this investigation. Concurrent work added `T0V`,
`t0_set` and the shorter TILE0 loop after the first capture, so that source
was frozen and tested separately under `current-cache/`.

| Frozen source | `ppu.asm` SHA-256 |
| --- | --- |
| Initial capture, already using multiply-based shifts | `628660425bc3463b9cc40534982b1a8c5db9741272429bb67ce62c51a27a3149` |
| Concurrent TILE0 cache, captured separately | `5dc62831bc648cb443a233c6bf43a3d6b0d99a641831617cf1ac3359ee30f9ba` |

Snapshots in `build/racesnap/`:

- `R1P.BIN`: `765c6277e72dc45a21638db63aa9f5e323918ab0835f7481b07cc478743f485d`.
- `R2P.BIN`: `eac2330e6aa45d4b01e8c8675b687a901814f1dc629eac7c32c8f72962563208`.

PPUTEST was built with `PT_SNAP` and `PT_PROF`, using a local benchmark
copy with all four feature-removal variants enabled and an additional
`pt_prof_end` marker immediately after the first frame's PING. Profiles
start at `pt_prof_start` and stop at this marker, excluding VRAM upload,
CPU stream construction and the slow CPU reference comparison.

| Test (ms) | Initial 1P | Initial 2P | TILE0 cache 1P | TILE0 cache 2P |
| --- | ---: | ---: | ---: | ---: |
| Full picture, SSI output | 227.968 | 220.182 | 211.588 | 201.067 |
| Full picture, output disabled | 204.140 | 195.625 | 186.979 | 176.614 |
| Output disabled, no sprites | 144.166 | 147.656 | 127.213 | 128.880 |
| Output disabled, no BG1 | 121.276 | 121.406 | 121.328 | 121.432 |
| Output disabled, neither | 65.026 | 77.864 | 65.572 | 77.942 |

The full output frames all have **zero differing plane words** against
`ppu_render`/`ppu_planar`. The snapshot benchmark does not compare histogram
bins; its random-frame counterpart does. Random DSP tests, gameplay,
uploads in flight and a physical Falcon were not rechecked here.

These are single frozen-frame tests, not averages. The first no-output
frame includes table initialisation (127,298 profiled clocks, about 4 ms);
the subsequent SSI frame is warm. All commands in this benchmark use the
**host port**; “with SSI” describes output, not production DMA command
input. Do not infer SSI input bandwidth or live picture rate from it.
Feature-removal differences are not additive stage timings.

Logs: `build/smkx/m7audit-{r1p,r2p}-stderr.log` and
`build/smkx/m7audit-current-cache-{r1p,r2p}-stderr.log`.
Profiles: `build/m7-audit-20260926/{r1p,r2p}-profile.txt`.

## Where the clocks go

The initial no-output profiles contain 6,409,036 / 6,140,554 clocks after
excluding the host receive wait at P:$006A. The complete measured window
contains 6,549,940 / 6,276,928 clocks. This is a roughly fivefold compute
gap to 40 ms, before accounting for output service.

| Address regions, initial source | 1P equivalent ms | 2P equivalent ms |
| --- | ---: | ---: |
| Shared Mode 7 / BG-cell overlay | 76.86 | 75.04 |
| Winner selection and compose setup | 27.17 | 28.51 |
| c2p group loop | 23.77 | 23.77 |
| Sprite list, slivers, decode, clearing | 31.04 | 21.62 |
| VRAM read/unpack helpers, shared by BG and sprites | 7.63 | 6.80 |
| Mode 7 setup, validation and segment planning | 17.08 | 13.80 |
| BG setup and row cache, excluding overlay | 4.49 | 8.80 |

These are disjoint address-region sums, not inclusive call costs. The
remaining clocks include initialisation, frame dispatch and other glue.

**Overlay trap:** `rn_cells` and `m7ins` occupy the same internal P region
starting at $0097. A whole-frame address profile combines different
instructions there. Its disassembly can even show a current immediate
operand as an instruction that executed earlier. Keep this region grouped
unless profiling one overlay at a time. Do not label its entire cost as
Mode 7 sampling. Similarly, stop before the CPU reference renders: the DSP
then spends a long time waiting for commands.

The hot loops are already in internal P; only 2 of its 512 words are free.
Internal relocation of these same loops is not an optimisation. A dedicated
race program would free generic BG code and the borrowed interrupt vectors.

## Exact reuse, measured from the input

`tools/m7_sampling_audit.c` replays the existing frame loop, runs
`m7_plan`, and compares every segment's fetched pixel against
`ppu_m7_pixels`. It counts source-address reuse and sprite coverage; it
does not approximate sampling or predict cache execution cost.

| Frozen view | Mode 7 pixels | TILE0 pixels | Adjacent same texel address | Groups without opaque OBJ | Rows with C=0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1P perspective | 21,504 | 10,647 | 9,983 | 1,203 / 1,344 | 0 / 84 |
| 1P map | 26,880 | 8,228 | 0 | 1,376 / 1,680 | 105 / 105 |
| 2P upper | 21,504 | 11,250 | 9,972 | 1,162 / 1,344 | 0 / 84 |
| 2P lower | 21,504 | 9,680 | 9,975 | 1,165 / 1,344 | 0 / 84 |

Thus 85.3% / 86.6% of Mode 7 groups need no sprite winner comparison.
Perspective views repeat exact texel addresses on about 46% of pixels;
the downsampled 1P map does not. Caching the last texel must therefore be
conditional, not an unconditional per-pixel tax. Inside-map cell reuse is
about 95% in these perspective views but only 38% in the 1P map.

Only 7.8% / 6.7% of Mode 7 pixels are covered by an opaque priority-1..3
sprite, so skipping sampling behind front sprites alone is a small gain.
OBJ0 still requires BG transparency. Tile 0 is not a solid colour in
either capture: its 64 texels contain CGRAM entries 7, 8 and 9.

Additional validation: all 876 available `build/smkx/**/F*.BIN` captures
were accepted; 17,025,792 Mode 7 pixels compared, zero differences. These
include duplicate frames and non-race scenes, and do not add course/item
coverage beyond the existing captures. Detailed CSVs are in the audit
build directory. Their overall TILE0 share is only 14.4%: the two frozen
pictures are not representative of every camera position.

## What to implement next

1. **A fused race Mode 7 path is the main experiment.** Sample, select the
   winning CGRAM index, map it and accumulate four output planes without
   the current `LB0 -> IB -> four colour-table reads` sequence. Dispatch
   16-pixel groups by an opaque sprite mask; most groups take a direct
   background path. Retain the general renderer for unsupported rows or
   states. The separate winner/c2p passes currently cost about 51-52 ms;
   fusion must perform their necessary operations more cheaply, not merely
   move them inside another loop. Preserve raw colour-zero transparency,
   OBJ0 ordering and the winning CGRAM index for the histogram.

2. **Specialise source traversal.** Keep the new TILE0 cache. For INSIDE
   runs, reuse the map tile base until the source cell changes, and reuse
   exact texels only where the increments make it profitable. Add a C=0
   sampler for the 1P map: calculate the vertical tile row/fine row once
   per line. These are guarded cases of the reference transform, not
   lower-resolution rendering. Keep wrap, TILE0/FILL, flips, negative
   increments and per-line matrix changes exact.

   Initial loops cost approximately 44 DSP clocks per INSIDE pixel and
   56 per TILE0 pixel, including indexed-address/immediate instruction
   costs but excluding setup. The cache's TILE0 loop costs about 22.
   Applied to the audited pixels, even the new loops consume approximately
   **53.4 ms (1P) / 44.6 ms (2P)** by themselves at this Hatari's clock.
   This is an instruction-count estimate, independent of the ambiguous
   overlaid profile. The fused sampler must also become much cheaper.

3. **Prepare sprites once per OAM segment and cache decoded rows.**
   `obj_draw` currently scans the sprite list every row; `sl_draw` reads
   packed VRAM through `vwn`/`xl_read` and expands the same graphics again.
   Build row membership or enter/leave events once per OAMSET, keep OAM
   ordering and the 32-sprite/34-sliver limits, and cache raw decoded
   character rows/opaque masks by VRAM generation. Apply palette and
   priority separately. A race program can store the active sprite pages
   directly instead of unpacking every read from spare Mode 7 word bits.

4. **Overlap output with drawing and test the 32 MHz crossbar route.**
   Output is currently polled from `cp_loop`. A bounded transmit ring can
   drain while the next row is drawn. Reserve SSI vectors, protect ring
   ownership and include interrupt service in compute cost. CT's ring is
   a reference, not a free transplant into SMK's occupied vectors.

   The current payload is 28,672 plane bytes + 512 histogram bytes =
   29,184 bytes. The old budget's 32,256 bytes is obsolete. Ideal wire
   times are **37.10 ms at 25.175 MHz** and **29.18 ms at 32 MHz**, from
   master clock / 4 / 8. Atari specifies the 1 MB/s SSI/DMA limit in the
   [Developer Support Package, Hardware p.21](https://www.atarimania.com/documents/Atari-Falcon030-Developer-Support-Package.pdf#page=49).
   These are bounds, not measured transfers. Raising the crossbar clock
   does not raise the DSP compute clock; four tracks are already selected.
   Input handshake throughput and simultaneous play/record need their own
   deterministic benchmark. Do not add full wire time to fully overlapped
   compute, or subtract it from the polled measurement as if overlap
   already existed.

5. **Close the separate 68030 budget.** This capture's fast stream builder
   alone takes about 21 ms, excluding palette work, game code and uploads.
   The most recent recorded live CPU render cost is about 51 ms/picture
   (`analysis/translator.md`); it was not retimed here. A compact race
   command containing the matrix arrays, view state and OAM segments can
   remove most CPU per-line replay. Palette clustering must also get
   cheaper or follow an explicitly chosen update policy: unchanged CGRAM
   alone does not imply unchanged histogram weights. Current code already
   polls completion during game work and can submit again immediately;
   recommending those features as new fixes would be stale advice.

## Small experiment and acceptance gates

A frozen-source experiment hoisting the three small TILE0 masks into
modifier registers reduced full-output times to 224.973 / 216.171 ms,
with zero differing plane words: just 3.0 / 4.0 ms. It remains under
`build/m7-audit-20260926/tile0/`, not in the production renderer. The
concurrent cache supersedes it. An earlier failed variant also put the
24-bit multiply constants in modifier registers; those are only 16 bits.
Its nonzero pixel differences were rejected, not counted as a speed-up.

For repeatable isolated builds, put the assembly glue in the same isolated
directory as its `incbin` assets. Vasm resolved source-relative assets
before the supplied `-I` directory here; an initial probe silently linked
the original kernel and the wrong snapshot. Hash the source, binary and
snapshot and confirm the embedded sprite counts before comparing timings.

First prove a fused Mode 7 strip, including packing and sprite selection,
against the reference. Then benchmark full 1P/2P pictures, aiming first
below 80 ms, then 50 ms. For 25 pictures/s, demonstrate compute **including
output service** under roughly 32-35 ms and overlapped output under 40 ms,
while game work plus renderer CPU work also fits its 40 ms budget. Report
warm steady-state intervals and cold/upload spikes separately. Require
plane and histogram equality, dirty-page and OAM-segment tests, mode
transitions and broad race coverage before replacing the general path.
Measure on a physical Falcon before claiming hardware throughput.

The new host audit builds without changing the shared Makefile:

```sh
cc -std=c11 -O2 -Wall -Wextra -Wpedantic -Isrc \
  tools/m7_sampling_audit.c src/snes_ppu.c src/m7_plan.c \
  -o build/m7_sampling_audit
build/m7_sampling_audit build/racesnap/R1P.BIN build/smkx/smk.sfc \
  build/racesnap/R2P.BIN
```

On this workstation the compile additionally uses
`-isysroot /Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk`, as the
Makefile does for its host tools. `src/renderer.c` remains unchanged as
the byte-format reference.

## What changes between race pictures, and the race's 68030 budget (2026-11-14)

Two measurements before a race program (ROADMAP 2g): its own DSP program
for the two race layouts of `race-census.md`, entered on frames that fit
one of them, the general path for everything else (as the list
compositor takes the menus). Proposed parts: the fused Mode 7 path and
sprites per OAM segment (above), output overlapped at 32 MHz, the matrix
tables sent as they sit in WRAM instead of the 68030's per-line replay,
and the parts of the picture that do not change kept.

### What changes, frame to frame

`tools/m7_retain_audit.c` (`make build/m7_retain_audit`) renders
consecutive snapshots with the reference frame loop, once as they are and
once with OBJ taken out of TM, and counts per region the 16-pixel groups
whose shown colour (BGR555, forced blank apart) differs from the frame
before and from the one two frames before (what a double-buffered screen
holds). It also runs `palette_update` over the frames as the runtime
would and counts the map rows' groups whose four-plane content (CGRAM
index -> slot) differs from two pictures before, slot remaps included.

Input: the census's one-player GP (50cc, Mushroom Cup, Mario Circuit 1;
`scripts/race_census_runs.py` `gp1`, B held from frame 1765, nobody
steers), frames 2400-3000 on the reference interpreter, every frame
(`REF_SNAP_FROM`, new in `tools/ref65816.c`; the race runs from frame 1306):

```sh
make build/ref65816 build/m7_retain_audit
REF_INPUT="300:8000,306:0,350:800,356:0,400:8000,406:0,500:8000,506:0,600:8000,606:0,700:8000,706:0,801:8000,807:0,901:8000,907:0,1265:8000,1271:0,1765:8000" \
  REF_SNAP_EVERY=1 REF_SNAP_FROM=2400 REF_SNAP_DIR=build/retain \
  build/ref65816 build/smkx/smk.sfc assets/dsp1.bin 3000
build/m7_retain_audit build/smkx/smk.sfc build/smkx/oklab555.bin build/retain/F*.BIN
```

All 601 frames have the one-player layout. Groups changed, mean / max:

| Region (groups) | against the frame before | without sprites | against two frames before | without sprites |
| --- | ---: | ---: | ---: | ---: |
| sky 0-22 (368) | 5.6 / 29 | 5.6 / 29 | 11.2 / 29 | 11.2 / 29 |
| track 23-106 (1,344) | 1,194 / 1,341 | 1,182 / 1,343 | 1,186 / 1,341 | 1,182 / 1,343 |
| map 114-218 (1,680) | 149 / 315 | **0 / 0** | 226 / 355 | **0 / 0** |

- **The map view's background did not change in any of the 600 pairs**,
  and neither did its rows' Mode 7 registers (matrix, centre, scroll,
  M7SEL). Only its sprites (the racers' markers) change it: 13.4% of its
  groups per picture against two pictures before, 21.1% at most.
- **The adaptive palette keeps it that way.** It changed in 580 of 581
  pictures, but it is seeded from the previous palette with slots kept:
  slot remaps alone added 2.4 groups a picture to the map's redraw (12 at
  most); 227 groups to redraw against 228 from CGRAM index changes alone.
  With a picture every second frame: 273 / 354 groups, remaps 1.8 / 9.
- The track changes almost everywhere (88% of its groups) and gains
  nothing from keeping pixels. The sky barely moves here because nobody
  steers; in turns its scroll changes every row.

So a one-player picture would draw the track (about 1,190 groups), the
sky when it scrolls (up to 368) and about 226 of the map's 1,680 groups:
1,420-1,780 of the 3,392 drawn groups on average, about 2,060 at worst
here, 42-61% of today's work and output bytes. The kept groups' samples
must stay in the histogram (the DSP keeps the map's counts from its last
full draw and corrects them for the groups it redraws). A full redraw is
needed when the map's VRAM pages, CGRAM entries or registers change, and
for the first picture of the race. Two players have no unchanged region:
two perspective views.

Not covered: other courses (Koopa Beach animates 6 CGRAM entries, which
recolour the map wherever those entries show), steering, items, the rear
view, 100/150cc, the start and the finish.

### The race's 68030 budget

The 16-colour program with the same input in the patched Hatari (`make
smkx SMKX_DIAG=0 SMKX_SNAP_EVERY=0 SMKX_FRAMES=3100 SMKX_INPUT="<the
REF_INPUT above>"`, `scripts/run_smkx.py --fast --tag race1p`,
`scripts/smkx_game_time.py build/smkx/race1p-stderr.log`), race frames
1350-3100. Emulated time, patched Hatari `v2.6.1-devel (Oct 20 2026)`,
`4be28430`, binary SHA-256
`c2b0b334200b47f8f6a952a7e821939fca9eb9afc70531ae2b1fe80cc486e3bc`:

| | ms |
| --- | ---: |
| game code per frame: main loop / NMI / IRQs | 29.53 / 2.73 / 2.92 |
| game code per frame, all | **35.18** (at most 28.4 frames a second with no rendering) |
| renderer's 68030 work per picture: palette / samples / uploads / stream | 26.0 / 0.4 / 2.9 / 21.4 |
| renderer's 68030 work per picture, all | **53.9** |
| live | 23.6 frames and 2.59 pictures a second (386 ms apart) |

The game code was 37.6 ms a frame in September (`translator.md`, "Game
code towards 50 fps", demo race). For 25 pictures a second with one
picture per game frame, game code and the renderer's 68030 work together
must fit 40 ms: with the game at 35 ms that leaves about 5 ms, against
54 now. The race program can take out most of the stream (21.4 ms) and an
explicit palette policy most of the palette (26.0 ms), but uploads and
what remains still need room: the game code has to get faster as well,
by the translator, not the renderer. The DSP side is the other half
(above): about 35 ms per picture with output overlapped.

### The race's sprites by Blitter, counted (2026-11-14)

The idea: the DSP composes the picture without sprites and records it as
now; the 68030 then has the Blitter draw the sprites over it from a work
list, as F030Arcade's R-Type does (`games/rtype/PROGRESS.md`, "Blitter work
for the sprites"; `PORTING.md`, "Falcon rendering rules"). The DSP's
sprite share is large: in the 1P picture about 31 ms of the region sums
above (sprite list, slivers, decode, clearing), plus their part of the
VRAM helpers and of the winner selection; 22 ms in 2P.

`tools/race_blit_audit.c` (`make build/race_blit_audit`) counts, it does
not draw. It takes each drawn row's OAM segment from the reference frame
loop, the entries in range by `ppu_obj_line`'s rules (OBSEL sizes, 32
entries and 34 slivers a line), and their opaque pixels, checked against
`ppu_obj_line` pixel for pixel. R-Type's cost model: one HOG launch for
every row of every entry with an opaque pixel (f030fastbobs' plane count
as Y, the opacity in the endmasks), over the groups from its first to its
last opaque pixel, four planes, a source read and a destination write per
plane and group plus a destination read where the endmask is partial; 60
cycles a launch and 4.9 a bus access at 16 MHz. Those are Hatari's
figures with the 030 waiting out every blit (F030Arcade `DEBUGGING.md`,
"Hatari: a 68030 waits out every blit"): an upper bound for hardware.

The 1P frames of the section above, and 600 2P frames from the census's
`p2_0_0` run (2P GP, Mushroom Cup, Mario Circuit 1, both pads hold B from
frame 1895, nobody steers; the race runs from frame 1436):

```sh
make build/race_blit_audit
REF_INPUT="300:8000,306:0,400:8000,406:0,600:8000,606:0,700:8000,706:0,800:8000,806:0,901:8000,907:0,931:80000000,937:0,1001:8000,1007:0,1031:80000000,1037:0,1395:8000,1401:0,1895:80008000" \
  REF_SNAP_EVERY=1 REF_SNAP_FROM=2500 REF_SNAP_DIR=build/retain2p \
  build/ref65816 build/smkx/smk.sfc assets/dsp1.bin 3100
build/race_blit_audit build/smkx/smk.sfc build/retain/F*.BIN
build/race_blit_audit build/smkx/smk.sfc build/retain2p/F*.BIN
```

Opaque sprite pixels that differ from `ppu_obj_line`: 0 in both runs.
Per picture, mean / max:

| | Entry rows (launches) | Bus accesses | Time |
| --- | ---: | ---: | ---: |
| 1P track | 171 / 199 | 2,518 | **1.41 / 1.66 ms** |
| 1P map: all its sprites redrawn | 393 / 399 | 6,610 | 3.50 / 3.65 ms |
| 1P map: restoring the boxes of two pictures before | 15.6 boxes | | 1.94 / 2.02 ms |
| 2P both tracks | 445 / 550 | 6,875 | **3.78 / 4.75 ms** |

- **The track's sprites are cheap for the Blitter**: 1.4 ms per picture
  in 1P and 3.8 ms in 2P, against roughly 22-31 ms of the DSP's time.
  Without sprites every track group takes the fused path's direct
  background branch: no winner selection on the DSP at all.
- **No priority-0 sprite on a mode 7 row** in either run: drawn on top,
  no sprite needs a mask of the track's transparent pixels. (The sky rows
  showed no sprites in these frames.)
- **The map is cheaper as the DSP's changed groups** (about 226 a picture,
  above) than as 5.4 ms of restore and redraw: most of its sprites do not
  move.
- **Characters to convert:** the Blitter needs the sprites' 8x8
  characters in planar form, in the current palette slots. Of the 111
  (2P) to 175 (1P) characters drawn per picture, 9-11 are new or changed
  against the frame before (55-64 at most): about 300-350 bytes of planar
  data a picture, which the DSP can make from its VRAM copy and send with
  the picture. A slot remap of a sprite colour invalidates that colour's
  characters.

Costs that move with it:
- **The 68030 and the bus:** 1.4-4.8 ms (Hatari, no overlap) of the
  68030's scarce budget (game code 35 ms of 40) instead of 22-31 ms of the
  DSP's. On hardware the launch loop's arithmetic hides behind the
  transfers; the HOG transfers do not.
- **The palette's samples:** the histogram counts every 16th pixel of the
  composed picture, sprites included. A DSP that leaves sprites out must
  still evaluate them at the sample pixels (one in 16), or the race
  program's palette input changes against the reference and the histogram
  equality gate has to be redefined.
- **Order:** the Blitter draws after the picture's DMA record ends and
  before the flip, back to front in OAM order (the last entry first).

Not counted: other courses, steering, items and their effects, more
racers on screen than an unsteered race shows.

The race program these sections lead to is under way:
[race-program.md](race-program.md).
