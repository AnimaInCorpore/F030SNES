/* RACETEST: the race program's Mode 7 kernel (falcon/dsp/race.asm, milestone
 * R1) on the Falcon in the patched Hatari. Every row of the packed test
 * frames (tools/race_pack.c: race snapshots, the reference's planes with
 * OBJ off) is drawn by the DSP and compared word for word, the samples
 * too; once more with record started late, when the DSP's output ring is
 * full; then each frame's rows are timed, drawn only (OPTIONS 1) and drawn
 * and sent over the SSI. Freestanding: falcon/racetest.s is the glue. */
#include <stdint.h>
#include "smkx_prof.h"

extern void pt_print(const char *s);
extern void pt_hex(uint32_t v);
extern int pt_record(uint16_t *buf, uint32_t bytes);
extern int pt_record_done(void);
extern const uint8_t rt_pack[], rt_pack_end[], rt_ext[], rt_ext_end[];

#define HP ((volatile uint8_t *)0xFFFFA200)

static void put(uint32_t w)
{
    while (!(HP[2] & 2)) {}
    HP[5] = (uint8_t)(w >> 16);
    HP[6] = (uint8_t)(w >> 8);
    HP[7] = (uint8_t)w;
}

static uint32_t get(void)
{
    while (!(HP[2] & 1)) {}
    return ((uint32_t)HP[5] << 16) | ((uint32_t)HP[6] << 8) | HP[7];
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

/* 1/38400 s -> us */
static uint32_t us_of(uint32_t units) { return units * 625u / 24u; }

#define RP_SEGS 8
#define SEGB 20                          /* kind, count, u, v, du, dv */
#define ROWB (4 + RP_SEGS * SEGB + 20 + 128)
#define FRAMEB (8 + 256 + 32768 + 1024)  /* before the rows */
#define MAXROWS 224
#define HELD 9                           /* rows sent before a late record: one more than the ring holds */

static uint16_t rec[MAXROWS * 64 + 256 + 64];

#ifdef RT_PROF
/* scripts/dsp_profile.py --start / stop: the last frame's rows, drawn only
 * (RT_PROF=1) or drawn and sent (RT_PROF=2) */
__attribute__((noinline)) void rt_prof_start(void) { __asm__ volatile(""); }
__attribute__((noinline)) void rt_prof_stop(void) { __asm__ volatile(""); }
#endif

static void upload(const uint8_t *f)
{
    const uint8_t *lut = f + 8, *vram = f + 8 + 256;
    put(5);                                     /* VRAM7 */
    put(0);
    put(16384);
    for (int i = 0; i < 16384; i++) put(be16(vram + 2 * i));
    put(2);                                     /* SLOTS */
    for (int p = 0; p < 4; p++)
        for (int i = 0; i < 256; i++) put(((uint32_t)(lut[i] >> p) & 1) << 8);
}

static void send_rows(const uint8_t *row, uint32_t n)
{
    for (uint32_t r = 0; r < n; r++, row += ROWB) {
        uint32_t nseg = be16(row + 2);
        put(11);
        put(nseg);
        for (uint32_t s = 0; s < nseg; s++) {
            const uint8_t *g = row + 4 + s * SEGB;
            uint32_t kind = be16(g);
            put(kind);
            put(be16(g + 2));
            if (kind != 3) {
                put(be32(g + 4) & 0xFFFFFF);
                put(be32(g + 8) & 0xFFFFFF);
                put(be32(g + 12) & 0xFFFFFF);
                put(be32(g + 16) & 0xFFFFFF);
            }
        }
    }
}

static int wait_record(void)
{
    uint32_t t = prof_now();                    /* a frame takes under 0.1 s: 2 s are enough */
    while (!pt_record_done())
        if (prof_now() - t > 76800) return 1;
    return 0;
}

/* The recorded rows against the pack: the differing words, the first one's index */
static uint32_t differing(const uint8_t *row, uint32_t n, uint32_t *first)
{
    uint32_t d = 0;
    for (uint32_t r = 0; r < n; r++) {
        const uint8_t *want = row + r * ROWB + 4 + RP_SEGS * SEGB + 20;
        for (uint32_t i = 0; i < 64; i++)
            if (rec[r * 64 + i] != be16(want + 2 * i) && !d++) *first = r * 64 + i;
    }
    return d;
}

static void print_first(const uint8_t *row, uint32_t first)
{
    uint32_t r = first / 64, i = first % 64;
    pt_print(" first: row ");
    pt_hex(be16(row + r * ROWB));
    pt_print(" word ");
    pt_hex(i);
    pt_print(" got ");
    pt_hex(rec[first]);
    pt_print(" want ");
    pt_hex(be16(row + r * ROWB + 4 + RP_SEGS * SEGB + 20 + 2 * i));
}

void *memcpy(void *d, const void *s, unsigned long n)
{
    uint8_t *dd = d;
    const uint8_t *ss = s;
    while (n--) *dd++ = *ss++;
    return d;
}

void *memset(void *d, int v, unsigned long n)
{
    uint8_t *dd = d;
    while (n--) *dd++ = (uint8_t)v;
    return d;
}

int racetest_main(void)
{
    pt_print("RACETEST start\n");
    put(4);
    uint32_t ping = get();
    pt_print("RACETEST ping ");
    pt_hex(ping);
    pt_print("\n");
    if (ping != 0x524143) return 1;
    for (const uint8_t *e = rt_ext; e + 9 <= rt_ext_end;) {   /* LOAD the rest, then TABLES */
        uint32_t n = (uint32_t)e[6] << 16 | (uint32_t)e[7] << 8 | e[8];
        put(6);
        for (int k = 0; k < 9; k += 3) put((uint32_t)e[k] << 16 | (uint32_t)e[k + 1] << 8 | e[k + 2]);
        for (uint32_t i = 0; i < n; i++) put((uint32_t)e[9 + 3 * i] << 16 | (uint32_t)e[10 + 3 * i] << 8 | e[11 + 3 * i]);
        e += 9 + 3 * n;
    }
    put(13);
    put(4);
    if (get() != 0x524143) { pt_print("RACETEST no answer after TABLES\n"); return 1; }
    if (rt_pack_end - rt_pack < 12 || be32(rt_pack) != 0x52414345 || be32(rt_pack + 4) != 0x50414B31) {
        pt_print("RACETEST no test frames\n");
        return 1;
    }
    uint32_t frames = be32(rt_pack + 8);
    const uint8_t *f = rt_pack + 12;
    uint32_t bad = 0, rows_all = 0, t_draw = 0, t_send = 0;
    for (uint32_t k = 0; k < frames; k++) {
        uint32_t n = be32(f), src = be32(f + 4);
        const uint8_t *hist = f + 8 + 256 + 32768, *row = f + FRAMEB;
        if (n > MAXROWS) { pt_print("RACETEST bad frame\n"); return 1; }
        upload(f);
        /* the check: rows and samples over the SSI */
        put(10);
        put(0);
        uint32_t words = n * 64 + 256;
        pt_record(rec, words * 2);
        send_rows(row, n);
        put(12);
        if (wait_record()) {
            pt_print("RACETEST record timeout, frame ");
            pt_hex(src);
            pt_print("\n");
            return 1;
        }
        uint32_t first = 0, d = differing(row, n, &first);
        uint32_t h = 0;
        for (int i = 0; i < 256; i++) h += rec[n * 64 + (uint32_t)i] != (uint16_t)be32(hist + 4 * i);
        bad += d + h;
        rows_all += n;
        pt_print("RACETEST frame ");
        pt_hex(src);
        pt_print(" rows ");
        pt_hex(n);
        pt_print(" differing words ");
        pt_hex(d);
        pt_print(" samples ");
        pt_hex(h);
        if (d) print_first(row, first);
        pt_print("\n");

        /* record starts late: the ring fills and the DSP has to wait with row
         * HELD until there is room (the host port holds nothing back: that row
         * is read before the wait) */
        memset(rec, 0, n * 64 * 2);
        uint32_t held = n < HELD ? n : HELD;
        send_rows(row, held);
        for (uint32_t t = prof_now(); prof_now() - t < 768;) {}     /* 20 ms */
        pt_record(rec, n * 64 * 2);
        send_rows(row + held * ROWB, n - held);
        if (wait_record()) {
            pt_print("RACETEST record timeout (late record)\n");
            return 1;
        }
        d = differing(row, n, &first);
        bad += d;
        pt_print("RACETEST frame ");
        pt_hex(src);
        pt_print(" late record: differing words ");
        pt_hex(d);
        if (d) print_first(row, first);
        pt_print("\n");
        put(10);                                /* (clears the samples) */
        put(1);
        put(12);

        /* timing: drawn only (a PING after the last row), then drawn and sent */
        put(10);
        put(1);
#if RT_PROF == 1
        if (k + 1 == frames) rt_prof_start();
#endif
        uint32_t t0 = prof_now();
        send_rows(row, n);
        put(4);
        get();
        uint32_t t1 = prof_now();
#if RT_PROF == 1
        if (k + 1 == frames) rt_prof_stop();
#endif
        put(12);                                /* (clears the samples) */
        put(10);
        put(0);
        pt_record(rec, n * 64 * 2);
#if RT_PROF == 2
        if (k + 1 == frames) rt_prof_start();
#endif
        uint32_t t2 = prof_now();
        send_rows(row, n);
        if (wait_record()) {
            pt_print("RACETEST record timeout (timing)\n");
            return 1;
        }
        uint32_t t3 = prof_now();
#if RT_PROF == 2
        if (k + 1 == frames) rt_prof_stop();
#endif
        put(10);
        put(1);
        put(12);
        t_draw += t1 - t0;
        t_send += t3 - t2;
        pt_print("RACETEST frame ");
        pt_hex(src);
        pt_print(" us: drawn ");
        pt_hex(us_of(t1 - t0));
        pt_print(" drawn and sent ");
        pt_hex(us_of(t3 - t2));
        pt_print("\n");
        f = row + n * ROWB;
    }
    pt_print("RACETEST frames ");
    pt_hex(frames);
    pt_print(" rows ");
    pt_hex(rows_all);
    pt_print(" differing words ");
    pt_hex(bad);
    pt_print(" us per frame: drawn ");
    pt_hex(us_of(t_draw) / (frames ? frames : 1));
    pt_print(" drawn and sent ");
    pt_hex(us_of(t_send) / (frames ? frames : 1));
    pt_print("\n");
    return bad != 0;
}
