#ifndef DSP_MODEL_H
#define DSP_MODEL_H

#include "ppu_dsp.h"

/* Only the rows [row0, row1) are drawn, the others skipped (a band: the LC build with their masks 0); 0, 0: all. */
extern int dsp_model_row0, dsp_model_row1;

/* Composes the frame a dsp_plan() stream for kernel (DSP_KERNEL_*)
 * describes into eight-plane words (128 per row). pages[] gets a 1 for
 * every 256-word VRAM page read. Returns the number of rows left alone
 * (Mode 7), or -1 for a bad stream. */
int dsp_model_frame(const uint32_t *w, int n, int kernel, const uint8_t *vram, uint16_t *planar,
                    uint8_t *pages);

/* The frame in bands of `rows` rows, as src/smkx_ppu.c draws one that needs too many pages: each band planned by itself
 * with the whole plan's relocations. Every row must equal the reference, no band may read a page outside its plan, and
 * the bands' pages together are the whole plan's. The number of rows that differ, or -1. */
int dsp_model_bands(const PpuInput *in, const DspPlan *whole, const uint16_t *ref, int rows, int *most);

#endif
