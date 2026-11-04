# Axelay notes

## 2026-11-04: black screen through the intro

Symptom: 1,500 frames ran without a crash, every picture black. Snapshots
(`AXLX_SNAP_EVERY=100`) showed the palette loaded but VRAM empty; the
decompressed data in WRAM was right; snes9x (`build/s9x_ref ... -every 60 1500`)
showed the Konami intro by frame ~180.

Causes and fixes, in the order found:

1. **IRQ entry width.** The IRQ handler ($008E20) does `LDA $1E30 / ASL / TAX /
   PHX / JSR ($8E49,X) / PLX` before setting X's width; the analysis enters
   interrupts with unknown widths, so the node was unsupported. New
   `tools/smkx/vectors.txt` ("irq x16"), read by `analyze.analyse`: the index
   is below $100, so both widths behave alike.
2. **IRQ handler table.** 26 words at $8E49; the tracer took only the first.
   Listed as per-site targets in `dispatch_targets.txt`.
3. **Guessed tables overran.** `JMP ($0000)` tables (e.g. $00A384, 9 words)
   were read on into the following `RTL` and `LDA` bytes, which looked like
   a handler ($A56B, mid-instruction) and produced width conflicts.
   `tools/axl_trace.py`: a table ends before the lowest handler it names that
   lies after it.
4. **The cause of the black screen: DMA set-up through a wide index.**
   `LDX #$4300 / STA $00,X` (and $01, $02, $04, $05) at $008812 and 32 more
   sites: D = 0, so the store goes to the DMA registers, but the translator
   wrote WRAM $4300+ unless the site is in `wide_index.txt`. Found by scanning
   the trace listing for dp,x / dp,y after `LDX/LDY #$21xx/$42xx/$43xx`.
   `wide_index.txt` was also missing from the Makefile's translation inputs
   (from F030SCIV), so edits did not retranslate: added.

Result: the Konami laser intro, logo and locket scene as in snes9x; Falcon
planes and host render agree.

## 2026-11-04 (later): through the intro story to the title

With the DMA fix the port plays the whole intro (Konami, locket, city, mecha,
Earth, red planet, story text, the Axelay fly-in) and reaches the title screen
(about 7,500 frames with the slow sound upload). Fixes on the way:

- **Scene dispatcher** `JMP ($9398,X)` at $009371 (26 words) and
  `JMP ($971B,X)` at $009715 (18 words): the tracer kept 1 and 3 entries.
  Listed in `dispatch_targets.txt` and `tables.txt`.
- **`tables.txt` keys on LoROM.** `analyze.table_targets` looked lengths up as
  bank | (ROM offset & $FFFF), which is the SNES address only on HiROM. Now
  keyed by the table's SNES address, the old key kept as a fallback.
- **The tracer takes the per-site lists.** Entries naming untraced code were
  dropped from the table; `tools/axl_trace.py` now uses `dispatch_targets.txt`
  site lists as the site's table, so the handlers are traced in its widths.
- Finding the next ones: `scripts`-free check, in Python, of every guessed
  `JMP (abs,X)` table against the ROM bounded by its lowest handler.

Next stop (left out of the build): the attract demo dispatches objects through
`LDA $E95F,Y` (data bank $01) / `STA $00` / `JMP ($0000)` at $02BF03 to bank
$02 handlers (first hit: $02C03B). Listing the 39 targets got past it but the
program then took an exception; the handlers' own `$02BEE8` dispatch ("dynamic
jump with 2 bytes pushed") needs looking at first.
