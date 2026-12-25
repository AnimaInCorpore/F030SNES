/* s2_pic.h: stage 2's pictures, the 68030's part (src/s2_pic.c). */
#ifndef S2_PIC_H
#define S2_PIC_H
#include "s2_types.h"

#define S2_FIXES 226
struct s2_fix { s16 y; u8 rgb[3], pad; };       /* the fixed colour from row y on */
struct s2p_in {                 /* one picture's worth of the SNES's picture unit */
    const u8 *vram;             /* 64 KB, as the SNES has it (little-endian words) */
    const u8 *cgram;            /* 512 bytes, at an even long word */
    const u8 *oam;              /* 544 bytes */
    const u32 *vtiles;          /* 2048 bits, the first on top: these 32 bytes changed; 0: all of them */
    struct { u8 y, n; const u8 *x; } star[24];      /* BG3's horizontal scroll by row, if HDMA changes it: n words from row y on */
    int nstar;
    s16 star0;                  /* and that of row 0 */
    const u8 *hdma;             /* $4300-$437F, for s2p_bands */
    u8 cgnew;                   /* 0: CGRAM is as it was in the last picture */
    u8 bright, cgwsel, cgadsub;
    u8 hdmaen;                  /* the channels that write what s2p_bands reads */
    u16 m7[8];                  /* A B C D X Y H V */
    int nband, nfix;            /* set by s2p_bands (fix[0].rgb: the colour at the top) */
    struct s2_band band[S2_BANDS];
    struct s2_fix fix[S2_FIXES];
};

struct s2p_stat {
    u32 cells, live, units, texels, text, words, rebased, m7scan, unsupported;
};
extern struct s2p_stat s2p_stat;
/* unsupported, bits: 1 status line, 4 more tiles than places, 8 bands of the second layer, 16 its rows, 32 pieces or
 * columns, 64 stars, 128 a fixed colour that the DSP's pens cannot have.  What is meant is not in the picture. */
extern u32 s2p_left_out;                /* every picture's so far: for tests */

/* clean, page: bitmaps of S2_BITMAP bytes with 32 KB to spare on both sides */
void s2p_init(u8 *clean, u8 *page);
void s2p_restart(void);                 /* the DSP was booted since the last picture */
/* regs: $2100-$213F as they stand at the top of the picture (at a long word), ofs the
 * BG1-4 scroll latches; ev: the writes during it, by row. */
const u8 *s2_bus(u32 bank, u32 a);      /* the SNES's memory: src/s2_glue.c */
void s2p_bands(struct s2p_in *in, const u8 *regs, const s16 *ofs, const struct s2_event *ev, int nev);
/* Brings the clean bitmap up to date and gives the DSP the picture; returns
 * the address of the window's top left pixel in the page, once the list is walked. */
u8 *s2p_picture(const struct s2p_in *in);
extern u8 *s2p_origin;                  /* where the list's first row starts in the page */

extern s32 s2p_shift;                   /* not 0: first this many bytes further on in the page a copy of the window as it was */
extern u8 *s2p_shift_from;              /* (from its first row's first block) */

/* To the DSP (falcon/s2_walk.s; on the PC tools/s2_host2.c) */
void s2_dsp_put(u32 w);                         /* one 24-bit word */
void s2_dsp_words(const void *p, u32 n);        /* n 16-bit words, big-endian */
void s2_dsp_last(const void *p);                /* the last one of a picture's commands */
void s2_dsp_layer(void);                        /* the program's part for the second layer (S2D_LCODE) */
#endif
