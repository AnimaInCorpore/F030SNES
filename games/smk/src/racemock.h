/* RACEMOCK's data (build/race/racemock.bin): what tools/racemock_data.c takes
 * out of race snapshots for src/racemock.c. Big-endian. All of it is derived
 * from the ROM: it stays in build/. */
#ifndef RACEMOCK_H
#define RACEMOCK_H

#include <stdint.h>

#define RM_MAGIC 0x524D4B31              /* "RMK1" */
#define RM_ROWS 84                       /* the track: picture rows 23-106 */
#define RM_TOP 23
#define RM_SKY 23                        /* rows above it */
#define RM_MAP 105                       /* the map: rows 114-218 */
#define RM_MAPTOP 114
#define RM_REGS 14                       /* D0-D7, A0-A5 */
#define RM_KART 40                       /* the kart's box, at x 108, row 64 */
#define RM_KARTX 108
#define RM_KARTY 64
#define RM_MINI 32                       /* the map's kart */
#define RM_DIRS 16
#define RM_POSES 16                      /* cameras of the snapshots, for the check */
#define RM_KEY 0x0020                    /* transparent: no SNES colour has this bit */

/* The screen: 256 x 240, the SNES picture's row 0 in line 8 */
#define RM_LINE 256
#define RM_LINES 240
#define RM_FIRST 8

#pragma pack(push, 2)
typedef struct { int32_t vx, vy, a, c; } RmRow;       /* PpuM7Line, M7SEL $C0 */

typedef struct {
    uint32_t magic, size;
    uint32_t unit[256];                  /* the DSP's UNIT table */
    uint32_t reg[RM_REGS];               /* the registers: each colour twice */
    uint16_t colour[256];                /* CGRAM as 5-6-5 */
    uint16_t vram[16384];                /* mode 7: texel << 8 | map tile */
    uint8_t surface[16384];              /* the game's surface of each map tile */
    int16_t sine[4096 + 1024];           /* 1.14; the cosine is 1024 on */
    int16_t scale[RM_ROWS];              /* texels a pixel, 8.8 */
    int32_t dist[RM_ROWS];               /* pivot to the row's middle, 1/64 texel */
    int32_t map_vx[RM_MAP], map_vy[RM_MAP];
    int16_t map_a[RM_MAP];
    int16_t start_x, start_y;
    uint16_t sky[RM_SKY][1024 + 256];    /* once around */
    uint16_t map[RM_MAP][256];
    uint16_t kart[2][RM_KART][RM_KART];  /* straight on, and turning right */
    int16_t mini_at[RM_DIRS][2];         /* from the kart's place on the map */
    uint16_t mini[RM_DIRS][RM_MINI][RM_MINI];
    RmRow pose[RM_POSES][RM_ROWS];
} RmData;

/* What a check build writes for every picture: the camera, then the screen */
typedef struct {
    RmRow row[RM_ROWS];
    uint16_t page[RM_LINES][RM_LINE];
} RmShot;
#pragma pack(pop)

#endif
