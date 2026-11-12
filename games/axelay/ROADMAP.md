# Axelay roadmap

Done (2026-11-04): project set up from F030CT/F030SCIV, moved into F030SNES; tracer, translation,
AXLX.TOS; the intro story and the title screen as in snes9x; the object
system's dispatch tables and push-and-return jumps, the attract demo past frame 23,000.

Next, in order:

1. **The attract demo against snes9x**: it now runs past frame 23,000
   (`analysis/axelay.md`, 2026-11-04 evening); compare its pictures with
   snes9x, then Start into stage 1. The `$02BE8C` "RTL with 4 bytes still
   pushed" path of `$03D7A2` needs a look if it is ever reached.
   The sound upload (~700 frames) wants a faster handshake path.
2. **Coverage**: seed the dispatch targets the runtime reports; find the
   object/state jump tables in banks $01-$1F; a ROM-bounded check of every guessed table (`analysis/axelay.md`).
3. **Input**: scripted Start into stage 1.
4. **Renderer**: Axelay's raster effects (the stage 1 rolling-floor line
   scroll by HDMA, Mode 7 bosses); a census over snapshots first.
5. **Translator improvements from STEArcade** (see `analysis/porting-notes.md`):
   coverage-seeded discovery, jump-table completion, an opcode bench on a
   68030 model, a per-instruction cycle profiler.
6. **Sound** on the DSP, as in the other ports' roadmaps.

## Merged DSP renderer (2026-11-12)

Took the merged reference (games/sciv): F030SMW's window-edge rule, `AXLX_LC_FIXED` (1), the planner and compositor changes. Over 6000 frames (Hatari v2.6.1-devel (Oct 20 2026), emulated): 580 → 580 pictures. Details: analysis/porting-notes.md, 2026-11-12.
