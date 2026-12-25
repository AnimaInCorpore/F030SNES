/* s2_types.h: what the files of stage 2's pictures share (analysis/stage2.md): the
 * Falcon's (src/s2_*.c) and the PC's (tools/s2_host2.c, s2_dspmodel.c, s2_dspsim.c). */
#ifndef S2_TYPES_H
#define S2_TYPES_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef signed short s16;
typedef signed int s32;

#define S2_PITCH 1024           /* bytes a line: 512 pixels, a ring in x */
#define S2_LINES 640            /* lines of a bitmap */
#define S2_MARGIN 32            /* lines kept free above and below the window */
#define S2_BITMAP ((S2_LINES) * S2_PITCH)

struct s2_event { u8 line, reg, val, pad; };    /* a register write before picture row `line` */

struct s2_band {                /* rows y0..y1-1 share these registers */
    s16 y0, y1;
    u8 mode, tm, sc[3], nba[2], pad;
    s16 hx[3], vy[3];
};

#define S2_BANDS 12

#endif
