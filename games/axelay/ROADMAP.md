# Axelay roadmap

Done (2026-11-04): project set up from F030CT/F030SCIV, moved into F030SNES; tracer, translation,
AXLX.TOS; the intro story and the title screen as in snes9x.

Next, in order:

1. **The attract demo after the title**: the object dispatch at $02BF03
   (`analysis/axelay.md`); then Start into stage 1.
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
