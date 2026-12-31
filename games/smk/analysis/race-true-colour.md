# The race's track in true colour, by code the DSP writes

2026-12-31. Could F030TREX's newest renderer draw SMK's track? Its torus
demo (F030TREX `f2116d4`, OPTIMIZATION.md 3.22 and 3.23) keeps textures in
the DSP, which sends the 68030 the instructions that draw each picture:
`move.w Rn,(a6)+` for a pixel, `move.l Rn,(a6)+` for two of one colour, with
the colours in registers. The pixel, colour, run and unit counts below are
exact, their times a model; a mock-up measures it, and since the same day the
game draws its races this way ("In the game", the last section).

**Result:** the game's races run on it, exact, with 9.9 instead of 2.0
pictures a second in Grand Prix (emulated). The study's own estimate was more
careful: it costs the DSP and the link more than four planes, and for two
players it expected no gain.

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
DSP (`falcon/dsp/racetc.asm`) works a picture ahead; its code comes in by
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
takes three units (`move.w #colour,(a6)+` and a `nop`; since 2026-12-31 two
of them side by side share the three as `move.l #colours,(a6)+`). That keeps the DSP's
loop at 5 cycles a pixel: one `jnr` after the compare catches both the same
colour again and a colour without a register (`emit` in `racetc.asm`).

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

Still open: the runs by call, a DSP profile, and any of it on a real Falcon
(above all the link at 32 MHz).

## In the game

`make smkx` draws every race this way (`SMKX_RACE=0`: the four planes as
before). All other screens keep the four-plane renderer; the runtime changes
over by itself, and reboots the DSP with the other program each time.

| File | |
| --- | --- |
| `src/smkx_race.c`, `.h` | recognises a race's frame and prepares its picture |
| `falcon/smkx_race.s` | runs the code, record window, Videl modes, the hot loops |
| `falcon/dsp/racetc.asm` | the mock-up's DSP program; now also works out the rows' coordinates (`$101`) |
| `tools/race_check.c` | the check against the reference |

**A picture**, once per step of the game, in its frame handler:

1. *Is it a race?* All races have the same frame: sky in rows 0-22, track in
   23-106, map or second player from 114. The first time, the frame's HDMA and
   interrupt writes are followed row by row; after that only what may differ is
   compared. Any other frame goes to the four-plane renderer.
2. *Order:* changed VRAM words, the colours, and the matrix tables as the game
   has them go to the DSP. It answers while the game works on its next step.
3. *Prepare the rest* on a page that is not shown, one of three. The sky, by
   columns of cells, only where it changed. The 1P map, whose background
   stands: only the places where sprites were. The sprites, as a list of calls.
4. *When the DSP is done* (asked at the next step and while the game waits):
   run its code, then the list, and show the page.

Sprites and sky columns are compiled to 68030 code when they are first needed
and kept in a ring of 256 KB until the graphics change or the ring comes
round. The SNES's limits (32 sprites, 34 characters a line), priorities and
the sprites behind the track are kept.

**Not covered**, and left to the four-plane renderer: other values of the
race's layer registers than any race here had, and characters of the sky's far
layers in front of others. Eight such frames in a row end the mode. A DSP that
does not answer is started again, after the fourth time no more.

### Checks

```sh
make check-race                                # on the host, the DSP emulated
make run-smkx SMKX_SNAP_EVERY=50 SMKX_INPUT=...  # a run on the Falcon
make check-race-run                               # that run's race pictures
```

- **Host:** the 25 runs of `race-snaps` (15 courses in time trial, Grand Prix,
  match race, battle), each also with random sprites, and with a ring so small
  that it always goes round: no pixel differs. Also 11 sequences of 91
  consecutive frames (not kept in the repository).
- **Falcon** (emulated): Grand Prix, time trial, two players, match race,
  battle and the attract demo: all 159 race pictures in their snapshots are
  exact, none was lost, no timeout. The demo enters and leaves two races by
  itself. All on RGB; on VGA one picture was looked at, none compared.
- **What the checks found** on the way: a sprite that reached exactly one row
  into the black bar was not cleared there, and a digit in the sky could stay
  old once the ring had dropped its column's code. Random sprites now also come
  few at a time and at the edges; the small ring is there for the second.

### Times

F030Arcade Hatari v2.6.1-devel (Dec 31 2026, `6754f703`), `--cpu-exact`, RGB,
link at 32 MHz, no snapshots, scripted input; the race only:

| | four planes: steps/s | pictures/s | true colour: steps/s | pictures/s |
| --- | ---: | ---: | ---: | ---: |
| Grand Prix, 1P (Mario Circuit 1) | 15.8 | 2.0 | 9.9 | 9.9 |
| the same, `SMKX_RACE_EVERY=2` | | | 12.2 | 6.1 |
| Grand Prix, 1P (cup 3, course 1: animated characters) | 14.8 | 2.2 | 8.1 | 8.1 |
| Time trial (cup 1, course 5) | 26.6 | 3.7 | 14.7 | 14.5 |
| Grand Prix, 2P | 14.2 | 2.4 | 8.1 | 7.8 |

(Measured again with the changes of the next section, and with
`scripts/smkx_game_time.py` no longer counting the printing after the last
frame as race time; both columns gained from the latter.)

**The race itself runs slower:** SMK moves one step a frame, and the frame now
waits for its picture. `SMKX_RACE_EVERY=n` draws every nth step only.

Milliseconds of 68030 time a picture:

| | walk | input | order | sky | sprites | track | list | all |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Grand Prix, 1P | 2.1 | 2.6 | 1.9 | 3.3 | 12.1 | 11.4 | 4.9 | **38.3** |
| the same, cup 3, course 1 | 2.4 | 11.5 | 1.9 | 5.4 | 19.2 | 11.3 | 5.9 | **57.6** |
| Time trial | 2.1 | 1.9 | 1.9 | 7.7 | 5.3 | 11.6 | 2.6 | **33.0** |
| Grand Prix, 2P | 2.1 | 2.4 | 2.4 | 14.3 | 8.8 | 22.7 | 5.7 | **58.2** |

(Averages over whole runs. What a change brings is in the next section, over
the same steps before and after.)

Entering a race takes 0.3 s once. The game's own code takes 58 ms a step in
Grand Prix (52 with four planes), 31 in time trial, 68 for two players: it is
now the larger half. On a course with sprites behind the track (time trial cup
1, course 3) a picture costs about 57 ms, as each of their pixels is looked up
in the track.

The program needs 7.3 MB instead of 5.9, so still a 14 MB machine.

### What F030TREX found later, and what it is worth here (2026-12-31)

F030TREX's torus became faster after the study above (its OPTIMIZATION.md 3.23
and 3.23a: 14.0 to 15.5, with another stream 17.3 pictures a second). It waits
for the DSP; SMK does not. Measured with a counter in the renderer: in Grand
Prix and time trial the DSP needs 37 to 39 ms an order and was done before the
next step every time (750 and 681 steps), for two players 71 ms, and 2 % of the
steps came too early. So a faster DSP program or a shorter stream alone gives a
one-player race nothing.

| F030TREX | here |
| --- | --- |
| Sampling and emitting in one DSP loop | no gain: nothing waits for the DSP. Not done |
| Stream of colour pairs instead of code | fewer units, but its 68030 loop took 33 instead of 23 ms there. Not done |
| Loops that push each other out of the 256-byte cache | **done:** the sprite loop `race_objects` took 306 bytes on its usual path, now 228 |
| Background only where the next picture will not be | small: of 32 sprites on the Grand Prix map 5 to 8 stand still from one use of a page to the next. Not done |
| Two playback tracks instead of four | the race plays no sound yet; for later |
| Making one long move of two units already in the ring | **done** for colours without a register: `move.l #colours,(a6)+` for two neighbours, 3 units instead of 6. Nearly all of them have such a neighbour (up to 1,970 of 2,110 a picture) |

Looking for where the time goes also found three things of this renderer's own:

- **Another course took ten seconds a picture.** Each changed word of the
  course walked its character's list of map pixels. The time trial's course
  select loads a course a thousand words a frame and stood still for 30 s (27
  pictures); now it is 3 s in all, over 49 pictures. Animated characters did the same on a small
  scale in the race: they are gone through once for all their texels
  (`map_texels_changed`), and many words at once in one pass over the map
  (`map_words_changed`).
- **Two shapes of frame.** With animated characters, frames that load them
  alternate with frames that do not, and each change was read row by row
  (about 35 ms). Two shapes are remembered now.
- The sky's columns are called by a small loop instead of through a list.

Before and after, the same steps of the same runs (steady racing; Hatari as
above):

| | steps/s before | after | ms a picture before | after |
| --- | ---: | ---: | ---: | ---: |
| Grand Prix, Mario Circuit 1 | 9.90 | 10.02 | 40.4 | 39.1 |
| Grand Prix, cup 3, course 1 | 4.55 | 8.63 | 157.7 | 54.0 |
| Time trial, cup 1, course 5 | 15.19 | 15.50 | 32.2 | 31.1 |
| Grand Prix, 2P | 7.74 | 7.85 | 62.7 | 61.5 |

The first, third and last row are the cache, the long moves and the sky's loop,
1 to 2 %, so that is what F030TREX's later ideas are worth here at most; the
second row is the animated characters.

`make check-race` now also changes words of the course at random, a few or a
thousand at a time (`race_check -c SEED`).

### Open

- A real Falcon: the link at 32 MHz above all. At the start of a race the
  link is tried at 32 MHz and then at 25 (`link` in the status line).
- The 68030's part of a picture. The game's code per step was what held the
  race back; it is less than half as long since
  ([translator.md](translator.md), "The race's game code"), and the steps
  a second in the tables above are from before that.
- Two players can be tested with scripted input only: the runtime has no second
  joypad.
