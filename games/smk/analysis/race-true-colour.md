# The race's track in true colour, by code the DSP writes

2026-12-31. Could F030TREX's newest renderer draw SMK's track? Its torus
demo (F030TREX `f2116d4`, OPTIMIZATION.md 3.22 and 3.23) keeps textures in
the DSP, which sends the 68030 the instructions that draw each picture:
`move.w Rn,(a6)+` for a pixel, `move.l Rn,(a6)+` for two of one colour, with
the colours in registers. The pixel, colour, run and unit counts below are
exact, their times a model; a small mock-up draws and measures it (last
section). The game does not use any of this.

**Result:** possible, and for one player worth a prototype once the race
program samples faster (R2 and R3 in [race-program.md](race-program.md)). It
costs the DSP and the link more than four planes, but needs no palette of 16
colours. For two players it gains no time.

## How it would work

- A track row is one span over the full width: start and step come from the
  matrix table. No polygons, edges, divisions or depth order.
- A row of 256 true-colour pixels is 512 bytes, so A6 runs from one row into
  the next and no `lea` is needed.
- Sampling is the race program's, INSIDE and TILE0 loops alike. Only what
  follows changes: instead of the c2p, a CGRAM index becomes an instruction.
- 14 colours fit into D0-D7/A0-A5, loaded anew every 12 rows here. Any other
  colour is an immediate, two units a pixel.
- **Runs by call**, not in the torus: a run of more than two pairs is a
  `jsr d16(a5)` into a row of `move.l Rn,(a6)+` that ends in `rts`, two units
  whatever its length. It takes A5, so 13 colours are left, and a row of 128
  instructions for each of them.

## Count

`tools/race_code_audit.c` counts race snapshots of the reference interpreter
and checks every sampled pixel against `ppu_m7_pixels`:

```sh
make smkx-source build/ref65816 build/race_census build/race_code_audit
python3 scripts/race_census_runs.py build/census
build/race_code_audit build/smkx/smk.sfc build/census/*/F*.BIN
```

632 race pictures with 862 track views of 84 rows (21,504 pixels): the 15
open courses in time trial, and Grand Prix, match race and battle
([race-census.md](race-census.md) has the runs). No pixel differs from the
reference. Means per view:

| Runs | Colours, mean / most | Runs of one colour | Units, plain | Units, calls |
| --- | ---: | ---: | ---: | ---: |
| Mario Circuit 1-4 (`tt_00 04 14 24`) | 19.8 / 30 | 4,388 | 12,150 | 7,319 |
| Donut Plains 1-2 (`tt_01 12`) | 15.7 / 27 | 1,983 | 11,356 | 3,745 |
| Ghost Valley 1-2 (`tt_02 11`) | 10.0 / 14 | 3,621 | 11,708 | 6,096 |
| Bowser Castle 1-3 (`tt_03 13 23`) | 21.5 / 26 | 4,364 | 12,367 | 8,022 |
| Choco Island 1-2 (`tt_10 21`) | 18.0 / 24 | 8,244 | 13,472 | 11,637 |
| Koopa Beach 1 (`tt_20`) | 6.6 / 12 | 4,818 | 12,183 | 7,996 |
| Vanilla Lake 1 (`tt_22`) | 15.1 / 23 | 1,574 | 11,242 | 3,030 |
| **All 862 views** | **17.5 / 31** | **3,697** | **11,913** | **6,241** |

- **Runs of one colour are much longer than runs of one texel.** 46% of the
  pixels repeat the texel before them, which alone would leave about 11,500
  runs a view; neighbouring texels are often equal, so there are 3,697.
- **The registers are enough:** 0.27% of the pixels need an immediate with 14
  colours. 58% of the views have more than the 16 colours of four planes,
  before sky and sprites take their share.
- Four planes always take 5,376 units a view.

## Times: a model

Milliseconds a picture, the track rows only, mean / max. Link at 1 MB/s (32
MHz, four tracks), which no Falcon has confirmed; at 25.175 MHz it is 27%
more.

| | DSP | Link | 68030 |
| --- | ---: | ---: | ---: |
| **1P** (402 pictures), four planes | 21.3 / 26.4 | 10.8 | 0 |
| code, plain | 24.6 / 29.6 | 24.3 / 27.5 | 11.2 / 11.8 |
| code, runs by call | 24.6 / 29.6 | 14.3 / 24.7 | 13.1 / 14.0 |
| **2P** (230 pictures), four planes | 47.4 / 52.3 | 21.5 | 0 |
| code, plain | 54.0 / 58.8 | 46.8 / 50.5 | 22.1 / 22.8 |
| code, runs by call | 54.0 / 58.8 | 21.8 / 41.3 | 25.6 / 27.9 |

Where the figures come from:

- **DSP:** 14 instruction cycles an INSIDE and 5 a TILE0 pixel, 5 a pixel for
  the c2p, 4 a plane word ([race-program.md](race-program.md)); 5 for a
  pixel's instruction and 4 more for the second of a pair (counted in the
  torus's loop); 3 a unit sent (estimated). Row and segment setup are left
  out on both sides. The code rows use the plain coding's units; finding the
  runs to call for is not in them.
- **68030:** 10.9 clocks a `move.w`, 15.8 a `move.l`, 19 a word immediate, 186
  a set of colours (F030TREX 3.22: cycle-exact Hatari `bb1c5b80`, code in
  ST-RAM, no DMA running). 35 for a call and its return and 30 for a long
  immediate are **estimates**. With DMA and the Videl on the bus the torus
  took about a fifth more than that table.

What it means for the 68030, which has the least time to spare (game code
35.2 ms a frame, [mode7-25fps.md](mode7-25fps.md)):

- True colour needs no palette of 16 colours and no samples: 26.4 ms a
  picture in that measurement. Against today's renderer that leaves about 13
  ms in 1P and nothing in 2P.
- A four-plane palette made anew only when CGRAM changes should save most of
  the same 26 ms without the code's 13 to 26, but it changes the histogram
  gate and stays at 16 colours.

Not in the model: sprites, sky and the 1P map, which would have to be in true
colour, too (four times the Blitter's data for the sprites; the map's
background does not change and could be kept); the Videl fetching 112 KB a
picture instead of 28; and the switch between the race's video mode and the
menus'.

## Other ways F030TREX draws, for the track

- **Finished pixels by DMA straight to the screen:** a unit a pixel, 43 ms of
  link in 1P and 86 in 2P. No 68030 time, but too slow for the link.
- **Rows stepped by the 68030** (the span stream's long runs): nearly nothing
  for DSP and link, but 20.3 clocks a pixel (F030TREX 1.7) are 27 ms in 1P and
  55 in 2P, and the course has to lie in ST-RAM as 1024 x 1024 screen words,
  2 MB. Its pair loop is faster but not exact.
- **Its transmit ring** sends one word an interrupt, where the race program's
  sends a word and a CRB value. *Estimated* 1 to 2 ms a 1P picture; the
  sender then has to be stopped before the ring runs empty (`MARGIN` in
  `torus_dsp.asm`). That would help four planes just as well.

## If it is built

1. First R2 and R3: both ways need the faster sampling, and the DSP sets the
   pace in either.
2. Then 1P only; the mock-up below is a start. Measure the call's clocks
   before anything else: they are the weakest figure here.
3. From F030TREX 3.22 and 3.23: clear the instruction cache before each
   buffer, run a buffer only when the DSP says it is complete, and never run
   up to the DMA's write position. A lost unit is a crash, not a wrong pixel.

## The mock-up

RACEMOCK.TOS: one kart to drive on Mario Circuit 1, built like the torus. The
DSP (`falcon/dsp/racemock.asm`) works a picture ahead; its code comes in by
DMA while the 68030 (`src/racemock.c`, `falcon/racemock.s`) draws the picture
before: the sky's window, the DSP's code, the kart, the map's kart.

```sh
make play-racemock    # cursor keys; Backspace: back to the start, Esc: leave
make test-racemock    # its pictures against the reference, and its times
```

It is not the game: no translated code, opponents, items, laps or sound, and
the driving is a simple model of its own (top speed and turning about the
game's; the game's surface table decides where it is slow and what is a wall).
`tools/racemock_data.c` takes the course, the camera (each row's scale and
distance), the sky, the map and the karts out of a time trial's snapshots. The
program therefore holds ROM data: it stays in `build/` and is never released.
The sky's two layers turn together here; in the game the far one is half as
fast.

What differs from the count above: the plain coding, one set of 14 colours for
the whole course, pairs only within a row, and a colour without a register
takes three units (`move.w #colour,(a6)+` and a `nop`). That keeps the DSP's
loop at 5 cycles a pixel: one `jnr` after the compare catches both the same
colour again and a colour without a register (`emit` in `racemock.asm`).

**Exact:** 40 pictures (16 of the snapshots' cameras, 24 at and beyond the
course's edges), 860,160 track pixels, none different from the reference; no
unit lost there or in the timed run.

**Times**, 200 pictures of driving and turning without waiting for the
display; emulated, F030Arcade Hatari v2.6.1-devel (Dec 31 2026, `6754f703`),
`--cpu-exact`, RGB, link set to 32 MHz:

| | ms a picture |
| --- | ---: |
| 68030: the DSP's code (the track) | 14.3 |
| 68030: driving, camera, segments | 7.6 |
| 68030: sky, kart, map | 5.9 |
| 68030: sending the segments | 1.8 |
| 68030: waiting for the DSP | 7.6 |
| **All** | **37.3: 26.8 pictures/s** |

On the screen it shows 26 to 29 a second. The DSP sets the pace: from the
order to the answer, with the 68030 idle, 36.2 ms for 14,007 units (mean of
the snapshots' cameras). That is more than the model's 24.6 to 29.6 ms, which
leaves out the rows' setup, the transmit interrupts and the ring's start and
end; it has not been profiled yet. The 68030's 14.3 ms are the model's 11.2
with DMA and the Videl on the bus.

Still open: the runs by call, a DSP profile, sprites of more than one kart,
and any of it on a real Falcon (above all the link at 32 MHz).
