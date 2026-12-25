/* falcon/dsp/s2obj.asm on the PC: Hatari's DSP56001 core with a host port that
 * is fed as fast as the 68030 can and an SSI that DMA record empties in
 * handshake mode, one word every 64 clocks (1 MB/s) when there is one.  After
 * F030Arcade's tools/chipcheck/dspbench.c.  The clocks are the emulator's. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "s2_dspsim.h"
#include "s2_types.h"
#include "s2_dsp.h"
#include "s2_dspmodel.h"
#include "dsp_core.h"
#include "dsp_cpu.h"

enum { HOSTWORD = 52, SSIWORD = 64 };   /* clocks a word: 1.6 us, 2 us */
struct s2d_stat s2d_stat;
static uint64_t clocks, prof[65536], hits[65536], next_ssi;
static int frame, nout, maxout, stopped;
static uint16_t *out;

void DSP_SsiTransmit_SC1(void) {}
void DSP_SsiTransmit_SC2(uint32_t f) { frame = (int)f; }
void DebugUI(int reason) { (void)reason; stopped = 1; }
uint16_t dsp56k_disasm(int mode, FILE *f) { (void)mode; (void)f; return 0; }
void dsp56k_disasm_init(void) {}
void dsp56k_disasm_reg_save(void) {}
void dsp56k_disasm_reg_compare(FILE *f) { (void)f; }
const char *dsp56k_getInstructionText(void) { return ""; }
int bench_warnings;
int s2d_yy, s2d_get = -1, s2d_comp = -1, s2d_badrow, s2d_badx;
uint8_t s2d_line[276];
static int runs;
static int rxn; static uint32_t rx; static uint64_t rxtime;     /* what the program sent over the host port: a list's length */
static int replaying, fill, fillat, fillrow, inring = -1;           /* the most words that were waiting in IN while a picture was made */
static char *image_name;
static struct pic { uint32_t *w; int n; uint16_t *l; int m; } *pics;
static void host_irq(int set) { (void)set; }

static double (*kw)[2]; static int (*kr)[2];
static void kinds(void)
{
    printf("KINDS");
    for (int k = 0; k < 4; k++) for (int f = 0; f < 2; f++) printf(" %s%s%s %.0f(%d)", k & 1 ? "text" : "", k & 2 ? "head" : k ? "" : "plain", f ? "+fresh" : "", kw[k][f], kr[k][f]);
    printf("\n");
}
static void step(void)
{
    uint16_t pc = dsp_core.pc;
    if (!dsp_core.running) clocks += 2;
    else {
        if (pc == s2d_comp) {
            int row = (int)s2d_peek(1, s2d_yy);
            if (getenv("S2D_BADROWS")) { int n = 0, f = -1; for (int x = 0; x < S2D_ROW && row < 224; x++) if ((s2d_peek(0, 0x110 + x) & 0xFF) != s2m_rows[row][x]) { n++; if (f < 0) f = x; } if (n) printf("  row %d: %d differ from %d\n", row, n, f); }
            for (int x = 0; x < S2D_ROW && s2d_badrow < 0 && row < 224; x++)
                if ((s2d_peek(0, 0x110 + x) & 0xFF) != s2m_rows[row][x]) {
                    s2d_badrow = row; s2d_badx = x;
                    for (int k = 0; k < S2D_ROW; k++) s2d_line[k] = (uint8_t)s2d_peek(0, 0x110 + k);
                }
        }
        /* S2D_TRACE=run,row,row,pc,pc..: the registers there; S2D_WATCH=run,row,space,address,count: memory at comp */
        static int tn = -1, tv[20], wn = -1, wv[8];
        if (tn < 0) { char *e = getenv("S2D_TRACE"); tn = 0; while (e && *e && tn < 20) { tv[tn] = (int)strtol(e, &e, tn < 3 ? 10 : 16); tn++; if (*e) e++; } }
        if (wn < 0) { char *e = getenv("S2D_WATCH"); wn = 0; while (e && *e && wn < 8) { wv[wn] = (int)strtol(e, &e, wn == 3 ? 16 : 10); wn++; if (*e) e++; } }
        if (tn > 3 && runs - 1 == tv[0]) {
            int row = (int)s2d_peek(1, s2d_yy);
            if (row >= tv[1] && row <= tv[2]) for (int i = 3; i < tn; i++) if (pc == tv[i]) {
                uint32_t *r = dsp_core.registers;
                printf("T %d %04x a %02x%06x%06x b %02x%06x%06x x %06x%06x r", row, pc, r[DSP_REG_A2], r[DSP_REG_A1], r[DSP_REG_A0], r[DSP_REG_B2], r[DSP_REG_B1], r[DSP_REG_B0], r[DSP_REG_X1], r[DSP_REG_X0]);
                for (int k = 0; k < 8; k++) printf(" %04x", r[DSP_REG_R0 + k]);
                printf(" t %.0f\n", (double)clocks);
            }
        }
        /* S2D_GATE=address of gate (hex): the fewest words queued there while the SSI runs, after the first rows */
        static int gate = -1, fewest = 9999;
        if (gate < 0) { char *e = getenv("S2D_GATE"); gate = e ? (int)strtol(e, 0, 16) : 0; }
        if (gate && pc == gate && (dsp_core.periph[DSP_SPACE_X][DSP_SSI_CRB] >> 14 & 1)) {
            static uint64_t t0; static double most; static int r0 = 999;
            int row = (int)s2d_peek(1, s2d_yy), n = (int)(s2d_peek(1, 0xD) + s2d_peek(1, 0xE));
            double w = (double)(clocks - t0) / 64 - 4 * n;
            if (row == r0 + 1 && w > most) { most = w; printf("slowest: row %d of run %d, %.0f words with %d sprites: %.0f + 4 a sprite\n", r0, runs, w + 4 * n, n, w); }
            static double worst[4][2]; static int wr[4][2], reg;
            if (row == r0 + 1) {
                int k = ((int)s2d_peek(1, 0x27) & 1) | (r0 >= (int)s2d_peek(1, 0x1F) && r0 < (int)s2d_peek(1, 0x20) ? 2 : 0), fr = (int)s2d_peek(1, 0x22) & 1;
                if (w > worst[k][fr]) { worst[k][fr] = w; wr[k][fr] = r0; }
            }
            if (!reg) { reg = 1; kw = worst; kr = wr; atexit(kinds); }
            t0 = clocks; r0 = row;
            int q = (int)(s2d_peek(1, 0x19) - dsp_core.registers[DSP_REG_R6]) & 1023;
            if (q < fewest) { fewest = q; printf("queue: %d words at row %d\n", q, (int)s2d_peek(1, s2d_yy)); }
        }
        /* and the fewest that are left when one goes out, while there are rows to come (the ring: Y:$19) */
        static int least = 9999;
        if (gate && pc == 0x10 && (int)s2d_peek(1, s2d_yy) < 224) {
            int q = ((int)s2d_peek(1, 0x19) - (int)dsp_core.registers[DSP_REG_R6]) & 1023;        /* (without the row that is being written) */
            if (q < least) { least = q; printf("least: %d words left in row %d of run %d\n", q, (int)s2d_peek(1, s2d_yy), runs); }
        }
        if (wn == 5 && pc == s2d_comp && runs - 1 == wv[0] && (int)s2d_peek(1, s2d_yy) == wv[1]) {
            printf("W %d %d:%04x", wv[1], wv[2], wv[3]);
            for (int k = 0; k < wv[4]; k++) printf(" %06x", s2d_peek(wv[2], wv[3] + k));
            printf("\n");
        }
        {
            static int mn = -1; if (mn < 0) { char *e = getenv("S2D_MAIN"); mn = e ? (int)strtol(e, 0, 16) : 0; }
            static int hist[8][3], hn, dead;
            if (mn && pc == mn && replaying && !dead) {
                int c = dsp_core.registers[DSP_REG_N1]; hist[hn++ & 7][0] = c; hist[(hn - 1) & 7][1] = dsp_core.registers[DSP_REG_R0]; hist[(hn - 1) & 7][2] = dsp_core.registers[DSP_REG_R7];
                if (c < 1 || c > 8) { dead = 1; printf("BAD command %x, list %d;", c, rxn); for (int z = 7; z >= 0; z--) printf(" %x@%04x/%04x", hist[(hn - 1 - z) & 7][0], hist[(hn - 1 - z) & 7][1], hist[(hn - 1 - z) & 7][2]); printf("\n"); }
            }
        }
        if (replaying) {        /* where did it leave the program? */
            static uint32_t trail[64][5]; static unsigned tn; static int lost;
            uint32_t *t = trail[tn++ & 63];
            t[0] = (uint32_t)pc; t[1] = dsp_core.registers[DSP_REG_SP]; t[2] = dsp_core.registers[DSP_REG_LA]; t[3] = dsp_core.registers[DSP_REG_LC]; t[4] = (uint32_t)dsp_core.interrupt_state;
            if (!lost && !(pc < 0x200 || (pc >= 0x800 && pc < 0x880) || (pc >= 0x4000 && pc < 0x4100) || (pc >= 0x7600 && pc < 0x7EE8))) {
                lost = 1; printf("LOST at %04x, list %d, row %d (pc/sp/la/lc/int):", pc, rxn, (int)s2d_peek(1, s2d_yy));
                for (unsigned k = tn > 64 ? tn - 64 : 0; k < tn; k++) { uint32_t *u = trail[k & 63]; printf(" %04x/%x/%04x/%x/%x", u[0], u[1], u[2], u[3], u[4]); }
                printf("\n stack:"); for (int k = 0; k < 16; k++) printf(" %04x:%04x", dsp_core.stack[0][k], dsp_core.stack[1][k]);
                printf("\n");
            }
        }
        dsp56k_execute_instruction();
        clocks += dsp_core.instr_cycle;
        prof[pc] += dsp_core.instr_cycle;
        hits[pc]++;
    }
    if (dsp_core.hostport[CPU_HOST_ISR] & 1 << CPU_HOST_ISR_RXDF) {
        rx = (uint32_t)dsp_core_read_host(CPU_HOST_TRXH) << 16 | (uint32_t)dsp_core_read_host(CPU_HOST_TRXM) << 8;
        rx |= dsp_core_read_host(CPU_HOST_TRXL);
        rxn++; rxtime = clocks;
    }
    if (inring > 0 && pc == inring && replaying) {      /* a word has come by itself: how full is it? */
        int q = (int)(dsp_core.registers[DSP_REG_R7] - (dsp_core.registers[DSP_REG_M0] == 0x3FF ? dsp_core.registers[DSP_REG_R0] : s2d_peek(1, 0x17))) & 1023;
        if (q > fill) { fill = q; fillat = dsp_core.interrupt_save_pc; fillrow = (int)s2d_peek(1, s2d_yy); }
    }
    static int showhrie = -1; if (showhrie < 0) showhrie = getenv("S2D_HRIE") != 0;
    if (replaying && showhrie) {      /* every switch of HRIE, and how full IN is then */
        static int was = -1; int now = dsp_core.periph[DSP_SPACE_X][DSP_HOST_HCR] & 1, y = (int)s2d_peek(1, s2d_yy);
        static int wy; int q = (int)(dsp_core.registers[DSP_REG_R7] - s2d_peek(1, 0x17)) & 1023;
        if (now != was || y != wy) printf("H %.0f row %d pc %04x HRIE %d fill %d\n", clocks / 32., y, pc, now, q);
        was = now; wy = y;
    }
    if (inring > 0) {      /* the longest time between two looks at how full IN is (S2D_LOOKS=their addresses), in words of the host's */
        static int look[8], nl = -1, wrow, wpc, wrun, wrep; static uint64_t at; static double longest;
        if (nl < 0) { char *e = getenv("S2D_LOOKS"); nl = 0; while (e && *e && nl < 8) { look[nl++] = (int)strtol(e, &e, 16); if (*e) e++; } }
        for (int k = 0; k < nl; k++) if (pc == look[k]) {
            double w = (double)(clocks - at) / HOSTWORD;
            if (at && w > longest && (dsp_core.periph[DSP_SPACE_X][DSP_HOST_HCR] & 1)) {
                longest = w; wrow = (int)s2d_peek(1, s2d_yy); wpc = pc; wrun = runs; wrep = replaying;
                printf("LOOKS: %.0f words between two, until row %d pc %04x of %s %d\n", longest, wrow, wpc, wrep ? "list" : "run", wrep ? rxn : wrun);
            }
            at = clocks;
        }
    }
    if (inring > 0) {                   /* does a word go over one that is not read? */
        static int said, since; static uint32_t r7, hrp; static uint64_t at;
        if (s2d_peek(1, 0x17) != hrp) { hrp = s2d_peek(1, 0x17); at = clocks; since = 0; }
        if (dsp_core.registers[DSP_REG_R7] != r7) since++;
        uint32_t n7 = dsp_core.registers[DSP_REG_R7];
        if (n7 != r7 && n7 >= 0xC00 && n7 < 0x1000 && dsp_core.registers[DSP_REG_M7] == 0x3FF) {
            int dec = dsp_core.registers[DSP_REG_M0] == 0x3FF;
            if (n7 == (dec ? dsp_core.registers[DSP_REG_R0] : s2d_peek(1, 0x17)) && said++ < 4)
                printf("IN: overflows (%s) in run %d row %d at pc %04x (before: %04x), list %d; HRIE %d, r0 %04x HRP %04x r7 %04x; HRP is %d words, %.0f clocks old\n", dec ? "commands" : "picture", runs, (int)s2d_peek(1, s2d_yy), pc,
                    dsp_core.interrupt_save_pc, rxn, dsp_core.periph[DSP_SPACE_X][DSP_HOST_HCR] & 1, dsp_core.registers[DSP_REG_R0], s2d_peek(1, 0x17), n7, since, (double)(clocks - at));
        }
        r7 = n7;
    }
    if (clocks >= next_ssi) {
        next_ssi += SSIWORD;
        if (frame) {
            frame = 0;
            dsp_core_ssi_Receive_SCK();
            if (nout < maxout) out[nout++] = (uint16_t)dsp_core.ssi.transmit_value;
        }
    }
}
static int isr(int bit) { return dsp_core_read_host(CPU_HOST_ISR) >> bit & 1; }
static void put(uint32_t v)
{
    dsp_core_write_host(CPU_HOST_TRXH, v >> 16);
    dsp_core_write_host(CPU_HOST_TRXM, v >> 8);
    dsp_core_write_host(CPU_HOST_TRXL, v);
}
static int send(uint32_t v)
{
    static uint64_t next;
    uint64_t end = clocks + 4000000;
    while (clocks < next || !isr(CPU_HOST_ISR_TXDE)) { if (clocks > end || stopped) return -1; step(); }
    put(v);
    next = clocks + HOSTWORD;
    return 0;
}
static void replay(void);
int s2d_boot(const char *image)
{
    static uint8_t b[1 << 17];
    FILE *f = fopen(image, "rb");
    if (!image_name) { image_name = strdup(image); if (getenv("S2D_PIPE")) atexit(replay); if (getenv("S2D_IN")) inring = (int)strtol(getenv("S2D_IN"), 0, 16); }
    if (!f) { perror(image); return -1; }
    int n = (int)fread(b, 1, sizeof b, f) / 3;
    fclose(f);
    dsp_core_init(host_irq);
    dsp_core_reset();
    for (int i = 0; i < n; i++) {
        uint32_t v = (uint32_t)b[3 * i] << 16 | b[3 * i + 1] << 8 | b[3 * i + 2];
        if (i < 512) put(v);
        else if (send(v)) return -1;
    }
    return 0;
}
uint32_t s2d_peek(int space, int addr)
{
    if (space == 2 && addr < 0x200) return dsp_core.ramint[2][addr];
    if (space < 2 && addr < 0x100) return dsp_core.ramint[space][addr];
    if (space == 0) addr = (addr & 0x3fff) + 0x4000;
    return dsp_core.ramext[addr & (DSP_RAMSIZE - 1)];
}
int s2d_run(const uint32_t *w, int n, uint16_t *to, int max)
{
    if (runs++ == 2) { memset(prof, 0, sizeof prof); memset(hits, 0, sizeof hits); }
    out = to; maxout = max; nout = 0; s2d_badrow = -1;
    uint64_t t0 = clocks, idle = 0;
    int rx0 = rxn;
    int f = n - 272 - S2F_WORDS - 1;    /* FRAME is last */
    uint64_t t1 = t0;
    for (int i = 0; i < n; i++) {
        if (i == f) t1 = clocks;
        if (send(w[i])) { fprintf(stderr, "DSP: takes no word %d of %d, pc %04x\n", i, n, dsp_core.pc); return -1; }
    }
    uint64_t end = clocks + 12000000, quiet = clocks, busy = clocks;
    /* until it waits for the next command and the SSI has nothing left */
    for (int last = -1; clocks < end; step()) {
        if (stopped) { fprintf(stderr, "DSP: stopped at pc %04x\n", dsp_core.pc); return -1; }
        if (nout != last) { last = nout; quiet = clocks; }
        if (dsp_core.pc == s2d_get) idle = clocks;             /* (a loop through there) */
        if (clocks - idle > 400) busy = clocks;
        if (clocks - quiet > 20000 && nout && (clocks - busy > 5000 || (s2d_get < 0 && clocks - quiet > 2000000))) break;
        if (nout >= max) break;
    }
    if (clocks >= end || nout >= max) { fprintf(stderr, "DSP: does not end, pc %04x, %d words\n", dsp_core.pc, nout); return -1; }
    s2d_stat.cmd = (double)(t1 - t0);
    s2d_stat.total = (double)((rxn > rx0 ? rxtime : quiet) - t1);
    if (rxn > rx0 && nout > (int)rx + S2D_PAD) {        /* there may be more zeros behind the list */
        int k = (int)rx + S2D_PAD;
        while (k < nout && !out[k]) k++;
        if (k == nout) nout = (int)rx + S2D_PAD;
    }
    pics = realloc(pics, (size_t)runs * sizeof *pics);
    struct pic *q = &pics[runs - 1];
    q->n = n; q->m = nout;
    memcpy(q->w = malloc((size_t)n * 4), w, (size_t)n * 4);
    memcpy(q->l = malloc((size_t)nout * 2), to, (size_t)nout * 2);
    return nout;
}
void s2d_prof(const char *listing, const char *to)
{
    FILE *f = fopen(to, "w");
    (void)listing;
    if (!f) return;
    for (int i = 0; i < 65536; i++) if (hits[i]) fprintf(f, "%04x %llu %llu\n", i, (unsigned long long)prof[i], (unsigned long long)hits[i]);
    fclose(f);
}

/* S2D_PIPE=delay,latency (us): all pictures once more, as fast as they go.  A picture's words come from
 * `delay` after the last one's FRAME on, but for its last word: that comes `latency` after the last
 * list is there (its buffer must be armed first).  Every list must be as it was. */
static void replay(void)
{
    int np = runs, k = 0, i = 0, got = 0, bad = 0, late = 0;
    double delay = 0, latency = 0;
    sscanf(getenv("S2D_PIPE"), "%lf,%lf", &delay, &latency);
    static uint16_t buf[1 << 17];
    if (np < 3 || stopped) return;
    if (s2d_boot(image_name)) return;
    out = buf; maxout = 1 << 17; nout = 0; rxn = 0; fill = 0;
    replaying = 1;
    uint64_t next = 0, from = clocks, last = 0, lastrx = clocks, blocked = 0, sum = 0, most = 0, bsum = 0, bmost = 0, end = clocks + (uint64_t)np * 3500000;
    int cnt = 0, over = 0;
    while (got < np) {
        uint64_t c = clocks;
        if (clocks > end || stopped) { printf("PIPE: stuck in picture %d, word %d of %d of picture %d, pc %04x\n", got, i, k < np ? pics[k].n : 0, k, dsp_core.pc);
            printf(" row %d RP %04x r6 %04x HRP %04x r7 %04x LOW %d PST %x TXON %x TE/TIE %x nout %d of %d\n registers", (int)s2d_peek(1, s2d_yy), s2d_peek(1, 0x19), dsp_core.registers[DSP_REG_R6], s2d_peek(1, 0x17), dsp_core.registers[DSP_REG_R7], (int)s2d_peek(1, 0x1B), s2d_peek(1, 0x3D), s2d_peek(1, 0x24), dsp_core.periph[DSP_SPACE_X][DSP_SSI_CRB], nout, pics[got].m);
            for (int z = 0; z < 8; z++) printf(" %04x/%04x/%04x", dsp_core.registers[DSP_REG_R0 + z], dsp_core.registers[DSP_REG_N0 + z], dsp_core.registers[DSP_REG_M0 + z]);
            printf("\n pcs");
            for (int z = 0; z < 60; z++) { printf(" %04x", dsp_core.pc); step(); }
            printf("\n"); return; }
        int may = k < np && clocks >= next && (i < pics[k].n - 1 ? clocks >= from + (uint64_t)(delay * 32) : got == k && clocks >= lastrx + (uint64_t)(latency * 32));
        int wait = 0;
        if (may) {
            if (isr(CPU_HOST_ISR_TXDE)) {
                if (i == pics[k].n - 1) nout = 0;
                put(pics[k].w[i++]);
                next = clocks + HOSTWORD;
                if (i == pics[k].n) { if (k > 2) { bsum += blocked; if (blocked > bmost) bmost = blocked; if (blocked > 3200) over++; } blocked = 0; i = 0; k++; from = clocks; }
            } else wait = 1;
        }
        int r = rxn;
        step();
        if (wait) blocked += clocks - c;
        if (rxn != r) {
            struct pic *q = &pics[got];
            if (nout < q->m - S2D_PAD || memcmp(buf, q->l, (size_t)(q->m - S2D_PAD) * 2)) { if (!bad++) printf("PIPE: list %d is another (%d words, %d)\n", got, nout, q->m); }
            if (got > 1) { uint64_t t = clocks - lastrx; sum += t; cnt++; if (t > most) most = t; }
            last = lastrx; lastrx = clocks; got++;
        }
    }
    (void)last; (void)late;
    printf("PIPE: %d pictures, %d others; from the third on %.2f ms a picture (most %.2f); the host waits %.2f (most %.2f, %d pictures over .1); IN has %d at most (row %d, pc %04x)\n",
           np, bad, (double)sum / cnt / 32000, (double)most / 32000, np > 3 ? (double)bsum / (np - 3) / 32000 : 0, (double)bmost / 32000, over, fill, fillrow, fillat);
}
