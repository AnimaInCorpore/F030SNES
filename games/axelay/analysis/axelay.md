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

## 2026-11-04 (evening): the attract demo past the object dispatch

The attract demo stopped at frame ~8,870 on `$02C03B`, the first handler of
the object spawner's `JMP ($0000)` at `$02BF03`. Run fast-forwarded it now
plays past frame 23,000 without a stop (patched Hatari v2.6.1-devel of
2026-10-20, `scripts/run_smkx.py --fast`, emulator frames, not Falcon
timing). Fixes, in the order found:

1. **The object loops and their tables.** `$02BE58` updates the object list
   at `$15B8` (24-byte slots) with `JML [$0000]` at `$02BE7A` through the
   3-byte table `$04B050`. The spawner `$02BE8F` reads the stream at
   `$1C0000+$6C` (5 bytes per entry), pushes X, and jumps either through
   `$04ADD7` (`JML [$0000]` at `$02BEE8`, index 3 × (type − $10), 211 slots)
   or, for type `$FF`, through `$01E95F` (`JMP ($0000)` at `$02BF03`, 40
   words). `$02C4C8` updates the second list at `$12B8` through `$04B2C9`
   (`$02C4E4`, 3 × type, types 1-68). The tracer kept 14, 0, 0 and 0 entries.
   All are in `tools/smkx/dispatch_targets.txt` now, read from the ROM;
   coverage went from 4.9% to 12.5% of the ROM.
2. **Tracer: `JMP ($0000)` targets are in the program bank.** For the RAM
   pointer idiom the tracer took the bank of the table (`$01` for `$01E95F`)
   and found no entries. `tools/axl_trace.py`.
3. **The handlers do not return.** A spawn handler is entered by a jump with
   X still pushed and ends with `JML $02BEED`, whose `PLA` takes X back. The
   emitter took that pull for the handler's own return frame (no caller: "2
   bytes, a JSR") and dropped a 68k return address, so the spawner's final
   `RTL` returned to garbage (address error). `emit.frame_size` now follows
   tail jumps: a jumped-to procedure's frame is the jumper's frame plus what
   it had pushed at the jump, less what it had already pulled
   (`analyze.tail_entries`); computed once for all procedures. A jump made
   after the jumper had pulled its own frame says nothing and is skipped
   (`$05F57A`: `PLA / JML $02BE81` when the object list is full, a latent
   game bug: the update loop's `RTL` would then take the spawner's X).
4. **Fillers in the other table.** Eight addresses are in both tables. A
   spawn handler in the update table (or an update handler in the spawn
   table) has the wrong frame, so they gave two frame sizes. They are fillers
   for unused types; the lists leave them out (see the comments in
   `dispatch_targets.txt`). If the game ever used one, the runtime would stop
   with "untranslated target".
5. **Push-and-return.** The init helper `$03B613` ends `LDA $EE75,Y / PLY /
   PHA / RTS`; three object state machines do `LDA tbl,Y / PHA / RTS` with
   Y = 2 × state. Translated as plain returns, the init routines never ran and
   the JSR's return address stayed on the 65816 stack, which the spawner then
   pulled as its stream pointer: type 2, a jump to `$000000`, an illegal
   instruction at frame ~22,300. Ported F030SMW2's stack jumps
   (`rt_stackjump` in `falcon/smkx_rt.s`, `emit.stack_jump`, the analysis'
   "stackjump" node), with the targets as per-site lists of the RTS. The
   tracer follows them too.
6. `$029B13`: `JMP ($0000)` through `$029B16`, 17 words with a zero in the
   middle where the tracer's guess stopped.

Diagnosis that worked here: `--debug-except autostart,illegal,address,bus`
with `hi cpu 256` in a `--parse` file stops Hatari's debugger before the
program's own exception handler, and `hi 120` then shows the 68k code that
led there (`scripts/smkx_pc.py` maps it to the 65816 site: text base =
WRAM host address − `smkx_wram`'s offset in `AXLX.map`).

Open: the report's "`$02BE8C RTL with 4 bytes still pushed`" in `$03D7A2`'s
states (a path the analysis cannot rule out; not reached so far).
