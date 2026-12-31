# The race program

SMK's race gets its own DSP program, `falcon/dsp/race.asm` (ROADMAP item
2g): the race has two fixed layouts (`race-census.md`), so a program that
knows them can keep a memory layout and loops the general renderer
(`falcon/dsp/ppu.asm`) cannot. The general renderer stays for everything
else and as the fallback. Why and what first: `mode7-25fps.md` (the
budget, what changes between pictures, the Blitter count).

Not used by the game, whose races are drawn in true colour since 2026-12-31
(`race-true-colour.md`, "In the game"). Built and checked on its own:

```sh
make test-race    # race frames, tools/race_pack.c, RACETEST.TOS in the patched Hatari
```

`make test-race` makes race frames with the reference interpreter (the 1P
and 2P GP runs of `mode7-25fps.md`, a snapshot every 25 frames, under
`build/racesnap/`), packs four of them (`RACE_FRAMES`) and runs
RACETEST.TOS, which fails unless every word matches.

## Milestones

| | What | State |
| --- | --- | --- |
| R1 | Mode 7 rows' background: sampling, slots, c2p, output overlapped | done 2026-11-14, exact |
| R2 | Input in one burst (SSI DMA) and the per-line setup on the DSP: the matrix tables as they sit in WRAM, the views' centre and scroll; no per-line work on the 68030 | |
| R3 | Faster Mode 7: cell runs for the near rows, TILE0 and the c2p | |
| R4 | The sky rows (Mode 0, three 2bpp layers) | |
| R5 | Sprites: on the DSP per OAM segment, or the track's by the Blitter (`mode7-25fps.md`), with the palette's samples either way | |
| R6 | The 1P map kept (changed groups only), the runtime switching to the program on race frames | |

## R1: the Mode 7 rows' background

### Test

`tools/race_pack.c` (host) runs the reference frame loop over race
snapshots and keeps every row drawn as Mode 7 with BG1 shown: its segments
(`src/m7_plan.c`: INSIDE, TILE0, FILL), its `PpuM7Line`, and the 64 plane
words the reference composes for it with OBJ taken out of TM, through a
random slot table per frame (every plane bit set somewhere). Also the
reference's samples over those rows. RACETEST.TOS (`src/racetest.c`,
`falcon/racetest.s`) uploads the frame's Mode 7 VRAM and slot tables, sends
each row's segments over the host port, records the DSP's output by DMA
and compares. It sends each frame once more with record started late: nine
rows arrive while nothing is taken, the ring holds eight, so the DSP must
wait. Then it times the frame's rows, drawn only and drawn and sent.

The four default frames (1P frames 2400 and 2700, 2P frames 2500 and
2800): 714 rows, M7SEL $C0 on every one (outside the map: tile 0), 61% of
the pixels in INSIDE segments, 39% TILE0, no FILL. **No differing word,
the samples equal**, and none with the late record (2026-12-31).

### How it draws

- **VRAM in X, as the loops want it:** word i = (tile ^ $80) << 16 |
  texel. Bits 15-8 are zero, so a texel word moved to an address register
  is its CGRAM index. The map byte sits signed in bits 23-16 (tile - 128):
  one product by 2^13 turns it into (tile - 128) * 64, and the row table
  TVF carries the + 8192 back.
- **INSIDE, 14 instruction cycles a pixel:** A packs both coordinates
  (a1 = v << 2 + 1024 TVB, a0 = u << 2 + 1024 TUB, one 48-bit add a pixel,
  du's sign borrowing from dv); a product by 2^13 gives either >> 10, which
  is the address of the coordinate's table entry (TVM/TVF, TUM/TUF); the
  map word's product adds to TVF in the same MAC. Twelve instructions,
  software-pipelined one pixel deep, two of them indexed ((Rn+Nn), one
  cycle more).
- **TILE0, 5 instruction cycles a pixel:** only u and v mod 2048 matter
  there, and the AGU steps them: r0 and r4 in modulo-2048 mode over
  2048-entry tables (T0U: the fine column, T0V: tile 0's texel row),
  each step a post-increment by du or dv mod 2048. The texel is one indexed
  read of tile 0's 64 texels. No data ALU work at all.
- **c2p, 5 instruction cycles a pixel:** the row's CGRAM indices in a line
  buffer, two pixels a pass through the four plane tables (PL0 in the
  internal Y RAM, where a texel word points): A = planes 0/1, B = planes
  2/3, each 2A + the table bits (the general renderer's `cp_loop`). Each
  group's first pixel counts in the samples.
- **Output, overlapped, about 4 instruction cycles a word:** a ring of 512
  pairs [plane word, CRB value] and a *fast* SSI transmit interrupt, two
  instructions at the vector: `movep y:(r6)+,x:m_tx`, `movep
  y:(r6)+,x:m_crb`. Every pair keeps the interrupt on (TIE) except a
  batch's last. The writer appends a row's 64 pairs, turns the previous
  batch's last value to "on" and sets TIE if the interrupt had stopped;
  whichever value the interrupt read, it never runs past a written word.
  The frame's first word goes out polled (Hatari raises the transmit
  interrupt only once record has taken a word, as F030CT found). Writing
  CRB with TE kept on only changes TIE (Hatari `dsp_core_ssi_configure`).
- **The ring's wait, fixed 2026-12-31:** `room` compared (writer - reader)
  and 1023 as a whole accumulator, but `and` leaves A2. Once the writer had
  wrapped below the reader the count was negative, so it never waited and
  would have overwritten rows not yet sent. The normal test does not show it:
  the DSP draws more slowly than the link sends, the ring never fills. With
  record started late the old program lost rows (record never finished).
  `move a1,a` after the `and`; no measurable cost (74.9 against 75.0 ms a
  frame drawn and sent, the same test, patched Hatari v2.6.1-devel of
  Dec 31 2026, `6754f703`).

The program is the 512-word boot image (492 words) plus 88 words beyond
it (SLOTS, VRAM7, TABLES: the host transfer paces them anyway), loaded with
LOAD. The vector area holds PING, OPTIONS and PEEK: only the transmit
interrupt is enabled.

### Measured

Emulated time, patched Hatari `v2.6.1-devel (Oct 20 2026)`, `4be28430`,
binary SHA-256 `c2b0b334…6e3bc`. DSP cycles from its profiler
(`scripts/dsp_profile.py`, `make build/race/RACETEST.TOS RT_PROF=1`,
markers around the last frame's drawn-only pass), host-port waits left
out, at 32 MHz:

| Frame | Rows | DSP drawing | RACETEST: drawn | drawn and sent |
| --- | ---: | ---: | ---: | ---: |
| 1P 2400 | 189 | | 72.1 ms | 76.1 ms |
| 1P 2700 | 189 | **53.8 ms** | 71.6 ms | 75.8 ms |
| 2P 2500 | 168 | | 59.9 ms | 64.0 ms |
| 2P 2800 | 168 | **45.1 ms** | 57.7 ms | 61.6 ms |

The RACETEST columns include the DSP waiting for the 68030 at the host
port (each row's segments, about 75-95 us a row): R2's input in one burst
takes that out. Sending adds 4 ms a frame.

Where the 2P frame's 45.1 ms go:

| Part | ms | per pixel |
| --- | ---: | ---: |
| INSIDE loop (about 22,000 pixels) | 19.3 | 14 cycles |
| c2p loop (43,008 pixels) | 13.4 | 5 |
| TILE0 loop (about 20,700 pixels) | 6.5 | 5 |
| the rest: segment and row setup, the c2p's groups, samples | 6.0 | |

For comparison only (other build, other Hatari, the whole picture): the
general renderer took 127.2 / 128.9 ms for the 1P / 2P picture without
sprites and without output, sky rows included, and 211.6 / 201.1 ms with
everything (`mode7-25fps.md`). R1 does the Mode 7 rows in 54 / 45 ms
without sprites; the sky rows, sprites and the per-line setup are still to
come.

### Found on the way

- **The output costs what the interrupt costs.** Polled, as the general
  renderer sends, the 64 words of a row wait for the wire one by one: 18
  ms a 1P frame (91.5 against 72.1 ms). F030CT's ring (a long interrupt that
  marks sent words, `jsr` and `rti` included) overlaps the output but cost
  about as much in Hatari: 7.8 ms of interrupt and 4 ms of writer a 2P
  frame (90.9 ms, 1P). The fast-interrupt pairs cost 4 ms.
- **The wire is slower than the sampling budget suggests:** 16-bit slots
  at 25.175 MHz take about 2.5 us (41 instruction cycles); a row's 64 words
  take longer than its c2p. Only an interrupt (or polling inside the pixel
  loops) can spread them over the next row's sampling.
- **Cell runs pay in the near rows:** 52% of the INSIDE pixels lie in runs
  of 16 or more consecutive pixels in the same 8x8 map cell, 13.6% in runs
  of 8-15, 34% in runs below 4 (the 1P map and the far rows). A loop that
  looks the cell up once per run and steps only the fine coordinates (the
  TILE0 way) would take about 5-6 cycles a pixel there plus about 30 a
  run: estimated 19.3 → 13 ms for the 2P frame's INSIDE pixels (R3).
- Hatari's DSP cost model, for planning loops: 2 clocks an instruction,
  +2 for (Rn+Nn), -(Rn), absolute addresses and long immediates, +2 for
  each further external space (X, Y, P) an instruction touches; a register
  loaded by a parallel move is used as an address only from the second
  instruction after (`dsp_cpu.c`). Fast interrupts are emulated (two
  one-word instructions at the vector, no `jsr`).

## Next

- **R2, the input:** the 68030 sends per picture the matrix tables (as the
  HDMA tables sit in WRAM), the two views' centre, scroll and M7SEL, and
  the rows' layout, by DMA into the SSI; the DSP derives each row's start
  and segments (as `ppu_mode7_setup` and `m7_plan`, with few divisions a
  row) and draws without waiting. The 68030's per-line replay goes.
- **R3, speed:** cell runs; TILE0 composed straight into the c2p's
  accumulators (A and B are free in TILE0); a cheaper c2p.
- Then the sky rows, the sprites (the DSP or the Blitter for the track:
  the counts are in `mode7-25fps.md`), the 1P map kept, and the switch in
  the runtime.
- An alternative to four planes, not planned: the track in true colour, drawn
  by 68030 code the DSP writes. Counted, and a mock-up to drive
  (`make play-racemock`): `race-true-colour.md`. It needs R2 and R3 first,
  too.
