#ifndef S2_DSPSIM_H
#define S2_DSPSIM_H
#include <stdint.h>
/* falcon/dsp/s2obj.asm in Hatari's DSP core (F030Arcade's third_party/hatari), on the PC */
struct s2d_stat { double cmd, total, idle; int fillmin, fillmax; }; /* DSP clocks (32 MHz) for the commands before FRAME; from FRAME on; waiting in the gate */
extern struct s2d_stat s2d_stat;
int s2d_boot(const char *image);                        /* tools/smkx/dsp_asm.py --boot's; 0: good */
extern int s2d_get;                                     /* where it waits for a word */
extern int s2d_yy;                                      /* its row (internal Y) */
extern int s2d_comp;                                    /* where the program has composed a row: its inks are looked at */
extern int s2d_badrow, s2d_badx;
extern uint8_t s2d_line[276];
int s2d_run(const uint32_t *w, int n, uint16_t *to, int max);   /* a picture's commands in, the list out; its words, -1: hung */
void s2d_prof(const char *listing, const char *out);    /* clocks by P address, all pictures */
uint32_t s2d_peek(int space, int addr);
#endif
