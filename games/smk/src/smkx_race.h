/* The race in true colour: see smkx_race.c. */
#ifndef SMKX_RACE_H
#define SMKX_RACE_H

#include "snes_ppu.h"

/* A page: 256 pixels a line with RACE_PAD spare ones on both sides, so that
 * a character that is cut off at the screen's edge needs no clipping, and
 * RACE_SPARE lines above and below for the same reason. */
#define RACE_PAD 8
#define RACE_PITCH (PPU_W + 2 * RACE_PAD)
#define RACE_SPARE 8

/* A frame at its start, after its interrupts. -1: not a race frame, the
 * other renderer draws it; 4: a picture went up; 5: nothing new. sync:
 * this frame's picture is drawn and shown before it returns. */
int smkx_race_render(const PpuInput *in, int sync);

/* While the game's main loop is busy: 1 if a picture went up. */
int smkx_race_poll(void);

/* 1 while the race's program runs in the DSP and the Videl shows (or is
 * about to show) its pictures. */
int smkx_race_active(void);

/* The picture that went up last: its pixel 0, 0 */
const uint16_t *smkx_race_page(void);

/* Counts, then times in 1/38400 s, all since the start */
enum {
    RACE_ENTERED, RACE_LEFT, RACE_PICTURES, RACE_LOST, RACE_REFUSED, RACE_TIMEOUTS, RACE_MAPS, RACE_LINK,
    RACE_WALKS, RACE_T_ENTER, RACE_T_WALK, RACE_T_INPUT, RACE_T_ORDER, RACE_T_SKY, RACE_T_SPRITES, RACE_T_TRACK, RACE_T_LIST,
    RACE_STATS
};
extern uint32_t smkx_race_stat[RACE_STATS];

#endif
