#ifndef S2_DSPMODEL_H
#define S2_DSPMODEL_H
struct s2m_stat { u32 objrows, headrows, headpx, bad, badmost, covered, groups, differ, runs, lit, clean, cellrows; };
extern struct s2m_stat s2m_stat;
extern unsigned char s2m_rows[224][276];     /* the last picture's rows as composed */
extern int s2m_limit, s2m_first; /* the SNES's sprites-a-line limit and first sprite (for comparisons) */
/* n command words in, the list's 16-bit words out; their number, or -1 for a bad command */
int s2m_run(const u32 *w, int n, u16 *to);
#endif
