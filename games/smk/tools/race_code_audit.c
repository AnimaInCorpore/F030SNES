/* What the race's track would cost in true colour, drawn by 68030 code that
 * the DSP writes for every picture, as F030TREX's torus is (its
 * OPTIMIZATION.md, 3.22 and 3.23). Counts, it does not draw
 * (analysis/race-true-colour.md).
 *
 *   build/race_code_audit rom.sfc F*.BIN
 *
 * The snapshots (SNAP.BIN format, src/snes_ppu.h) come from
 * tools/ref65816.c; frames that are not in a race (WRAM $36 neither $02 nor
 * $0E) are skipped. The reference frame loop gives each row's registers;
 * src/m7_plan.c's segments are sampled here and checked against
 * ppu_m7_pixels, pixel for pixel. A view is the 84 mode 7 rows of one
 * perspective track; the one-player map (rows 114-218) is left out, as its
 * background does not change. Sprites and colour math are left out, too.
 *
 * Exact: pixels, colours (BGR555), runs of one colour within a row, and the
 * 16-bit units of these codings, colours loaded anew every BAND rows:
 *
 *   plain  move.l Rn,(a6)+ for two pixels, move.w Rn,(a6)+ for one, the 14
 *          best colours in D0-D7/A0-A5; any other colour as an immediate
 *   calls  the same, but a run of more than two pairs is a jsr d16(a5) into a
 *          row of move.l Rn,(a6)+ that ends in rts: 13 colours
 *
 * Model, not measured: the times. 68030 clocks from F030TREX's table 3.22
 * (its "no spans" column, code in ST-RAM, no DMA running); CLK_CALL and
 * CLK_IMM_L are estimates. DSP cycles from race.asm's loops
 * (analysis/race-program.md) and the torus's instruction counts. The link at
 * 1 MB/s (32 MHz, four tracks), which no Falcon has confirmed.
 *
 * Host tool; nothing here runs on the Falcon. */
#include "snes_ppu.h"
#include "ppu_internal.h"
#include "palette.h"
#include "m7_plan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROWS 84                      /* of a track view */
#define BAND 12                      /* rows drawn with one set of colours */
#define COLOURS 32768

#define CPU_HZ 16000000.0
#define CLK_L 15.8                   /* move.l Rn,(a6)+ */
#define CLK_W 10.9                   /* move.w Rn,(a6)+ */
#define CLK_IMM_L 30.0               /* move.l #,(a6)+: estimated */
#define CLK_IMM_W 19.0               /* move.w #,(a6)+ */
#define CLK_CALL 35.0                /* jsr d16(a5) and rts: estimated */
#define CLK_LOAD 186.0               /* movem.l xxx.l,d0-d7/a0-a5 */
#define UNITS_LOAD 4
#define MS_UNIT 0.002                /* two bytes at 1 MB/s */

#define DSP_HZ (32084988.0 / 2)      /* instruction cycles */
#define DSP_INSIDE 14                /* a pixel, race.asm's loops */
#define DSP_TILE0 5
#define DSP_C2P 5
#define DSP_PLANE_WORD 4             /* a word sent, race.asm's ring */
#define DSP_CODE 5                   /* a pixel's instruction, the torus's loop */
#define DSP_PAIR 4                   /* more for a pair's second pixel */
#define DSP_UNIT 3                   /* a unit sent: estimated */

enum { PLAIN, CALLS, NCODE };

typedef struct {
    int rows, first;
    long inside, tile0, repeats, bad;
    uint16_t col[ROWS][PPU_W];
} View;

typedef struct { double units[NCODE], clocks[NCODE], dsp_planes, dsp_code; } Cost;

typedef struct { long n; double sum[2 + 2 * NCODE], max[2 + 2 * NCODE]; } Total;

typedef struct { long views, distinct, over16, runs, missed, repeats, inside; int most; double units[NCODE]; } Group;

static View view[2];
static const uint8_t *cgram;

static unsigned be16(const uint8_t *p) { return p[0] * 256u + p[1]; }
static unsigned be32(const uint8_t *p) { return be16(p) * 65536u + be16(p + 2); }

static uint8_t *load(const char *path, long *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    rewind(f);
    uint8_t *p = malloc((size_t)*size + 1);
    if (!p || fread(p, 1, (size_t)*size, f) != (size_t)*size) { fprintf(stderr, "%s: cannot read\n", path); exit(2); }
    fclose(f);
    return p;
}

static void take_row(const PpuInput *in, const Regs *s, int row, uint8_t *out)
{
    (void)out;
    if ((s->r[0] & 0x80) || (s->r[5] & 7) != 7 || !(s->r[0x2c] & 1)) return;
    View *v = &view[row >= 114];
    if (!v->rows) v->first = row;
    if (v->rows++ >= ROWS) return;             /* the one-player map has 105 */
    PpuM7Line l;
    M7Seg seg[M7_MAX_SEGS];
    uint8_t ref[PPU_W];
    ppu_mode7_setup(s, row, &l);
    int ns = m7_plan(&l, seg), x = 0, before = -1;
    ppu_m7_pixels(in->vram, &l, ref);
    for (int j = 0; j < ns; j++)
        for (int k = 0; k < seg[j].count; k++, x++) {
            const M7Seg *g = &seg[j];
            int tu = (g->u + k * g->du) >> 8, tv = (g->v + k * g->dv) >> 8, address = -1, index = 0;
            if (x >= PPU_W) { v->bad++; continue; }
            if (g->kind != M7_FILL) {
                int tile = 0;
                if (g->kind == M7_INSIDE) {
                    tile = in->vram[((tv >> 3) * 128 + (tu >> 3)) * 2];
                    v->inside++;
                } else {
                    v->tile0++;
                }
                address = tile * 64 + (tv & 7) * 8 + (tu & 7);
                index = in->vram[address * 2 + 1];
            }
            v->bad += index != ref[x];
            v->repeats += address >= 0 && address == before;
            before = address;
            v->col[v->rows - 1][x] = (uint16_t)((cgram[index * 2] | cgram[index * 2 + 1] << 8) & 0x7FFF);
        }
    v->bad += x != PPU_W;
}

/* The runs of one colour in rows r0 to r1 - 1: how many pairs and single
 * pixels each colour has, and what they cost in a register or not. */
static long used_pixels[COLOURS];
static double reg_units[NCODE][COLOURS], reg_clocks[NCODE][COLOURS], imm_units[COLOURS], imm_clocks[COLOURS];

static long tally(const View *v, int r0, int r1)
{
    long runs = 0;
    memset(used_pixels, 0, sizeof used_pixels);
    memset(reg_units, 0, sizeof reg_units);
    memset(reg_clocks, 0, sizeof reg_clocks);
    memset(imm_units, 0, sizeof imm_units);
    memset(imm_clocks, 0, sizeof imm_clocks);
    for (int r = r0; r < r1; r++)
        for (int x = 0; x < PPU_W; runs++) {
            int c = v->col[r][x], end = x;
            while (end < PPU_W && v->col[r][end] == c) end++;
            int pairs = (end - x) / 2, single = (end - x) & 1;
            double clocks = pairs * CLK_L + single * CLK_W;
            used_pixels[c] += end - x;
            imm_units[c] += 3 * pairs + 2 * single;
            imm_clocks[c] += pairs * CLK_IMM_L + single * CLK_IMM_W;
            reg_units[PLAIN][c] += pairs + single;
            reg_clocks[PLAIN][c] += clocks;
            reg_units[CALLS][c] += pairs > 2 ? 2 + single : pairs + single;
            reg_clocks[CALLS][c] += clocks + (pairs > 2 ? CLK_CALL : 0);
            x = end;
        }
    return runs;
}

/* The colours that save most units go into the registers. */
static void price(int code, Cost *cost, long *missed)
{
    static uint8_t in_reg[COLOURS];
    memset(in_reg, 0, sizeof in_reg);
    for (int i = 0; i < (code == CALLS ? 13 : 14); i++) {
        int best = -1;
        double most = 0;
        for (int c = 0; c < COLOURS; c++) {
            double saved = imm_units[c] - reg_units[code][c];
            if (used_pixels[c] && !in_reg[c] && (best < 0 || saved > most)) { best = c; most = saved; }
        }
        if (best < 0) break;
        in_reg[best] = 1;
    }
    cost->units[code] += UNITS_LOAD;
    cost->clocks[code] += CLK_LOAD;
    for (int c = 0; c < COLOURS; c++) {
        if (!used_pixels[c]) continue;
        cost->units[code] += in_reg[c] ? reg_units[code][c] : imm_units[c];
        cost->clocks[code] += in_reg[c] ? reg_clocks[code][c] : imm_clocks[c];
        if (!in_reg[c]) *missed += used_pixels[c];
    }
}

static void count_view(const View *v, Cost *cost, Group *g)
{
    static uint8_t seen[COLOURS];
    const double pixels = ROWS * PPU_W;
    long unused = 0;
    int distinct = 0;
    Cost c = {0};
    memset(seen, 0, sizeof seen);
    for (int r = 0; r < ROWS; r++)
        for (int x = 0; x < PPU_W; x++) {
            distinct += !seen[v->col[r][x]];
            seen[v->col[r][x]] = 1;
        }
    for (int r = 0; r < ROWS; r += BAND) {
        g->runs += tally(v, r, r + BAND < ROWS ? r + BAND : ROWS);
        price(PLAIN, &c, &g->missed);
        price(CALLS, &c, &unused);
    }
    double sampling = v->inside * (double)DSP_INSIDE + v->tile0 * (double)DSP_TILE0;
    c.dsp_planes = sampling + pixels * DSP_C2P + pixels / 4 * DSP_PLANE_WORD;
    c.dsp_code = sampling + pixels * DSP_CODE + (pixels - c.units[PLAIN]) * DSP_PAIR + c.units[PLAIN] * DSP_UNIT;
    g->views++;
    g->distinct += distinct;
    g->over16 += distinct > 16;
    if (distinct > g->most) g->most = distinct;
    g->repeats += v->repeats;
    g->inside += v->inside;
    for (int k = 0; k < NCODE; k++) {
        g->units[k] += c.units[k];
        cost->units[k] += c.units[k];
        cost->clocks[k] += c.clocks[k];
    }
    cost->dsp_planes += c.dsp_planes;
    cost->dsp_code += c.dsp_code;
}

/* One snapshot; the number of track views in it, 0 if it is not a race. */
static int count(const char *path, const uint8_t *rom, Cost *cost, Group *g, long *bad)
{
    const long expected = 12 + 65536 + 512 + 544 + 0x6000 + 32 + 4 + 256 * 6 + 131072 + 2048 + 28672
        + 2 * PAL_SNAP_BYTES + 4 + PPU_OAMSEG_MAX * (4 + PPU_OAM_BYTES);
    long size;
    uint8_t *snap = load(path, &size);
    if (size != expected || memcmp(snap, "SMKXSNAP", 8) || be32(snap + 8) != PPU_SNAP_VERSION) {
        fprintf(stderr, "%s: not a snapshot of version %d\n", path, PPU_SNAP_VERSION);
        exit(2);
    }
    const uint8_t *p = snap + 12;
    PpuInput in = {0};
    uint16_t bg[8], m7[6], ofs[2];
    in.vram = p; p += 65536;
    in.cgram = cgram = p; p += 512;
    in.oam = p; p += 544;
    in.io = p; p += 0x6000;
    for (int i = 0; i < 8; i++, p += 2) bg[i] = (uint16_t)be16(p);
    for (int i = 0; i < 6; i++, p += 2) m7[i] = (uint16_t)be16(p);
    for (int i = 0; i < 2; i++, p += 2) ofs[i] = (uint16_t)be16(p);
    unsigned nlog = be32(p); p += 4;
    static PpuWrite log[256];
    for (int i = 0; i < 256; i++, p += 6)
        log[i] = (PpuWrite){(uint16_t)be16(p), (uint16_t)be16(p + 2), p[4], 0};
    const uint8_t *wram = p;
    PpuBus bus = {wram, wram + 131072, rom};
    int views = 0;
    if ((wram[0x36] == 0x02 || wram[0x36] == 0x0E) && nlog <= 256) {
        static uint8_t map[256];
        static uint32_t hist[256];
        in.bgofs = bg; in.m7 = m7; in.m7ofs = ofs;
        in.abus = ppu_abus_hirom; in.aptr = ppu_aptr_hirom; in.ctx = &bus;
        in.log = log; in.nlog = (int)nlog; in.map = map; in.hist = hist;
        memset(view, 0, sizeof view);
        ppu_render_rows(&in, NULL, take_row);
        for (int i = 0; i < 2; i++) {
            if (view[i].rows != ROWS) continue;
            *bad += view[i].bad;
            count_view(&view[i], cost, g);
            views++;
        }
    }
    free(snap);
    return views;
}

/* The directory a snapshot lies in: the name of its run. */
static int run_name(const char *path, const char **start)
{
    const char *end = strrchr(path, '/');
    if (!end) { *start = "."; return 1; }
    const char *s = end;
    while (s > path && s[-1] != '/') s--;
    *start = s;
    return (int)(end - s);
}

static void print_group(const char *name, int len, const Group *g)
{
    if (!g->views) return;
    double n = (double)g->views, px = n * ROWS * PPU_W;
    printf("%-10.*s %5ld %7.1f %4d %6.0f%% %7.1f%% %7.0f%% %7.0f %7.2f%% %8.0f %8.0f\n", len, name, g->views,
           g->distinct / n, g->most, 100 * g->over16 / n, 100 * g->repeats / px, 100 * g->inside / px, g->runs / n,
           100 * g->missed / px, g->units[PLAIN] / n, g->units[CALLS] / n);
}

static void add(Group *to, const Group *g)
{
    to->views += g->views; to->distinct += g->distinct; to->over16 += g->over16; to->runs += g->runs;
    to->missed += g->missed; to->repeats += g->repeats; to->inside += g->inside;
    if (g->most > to->most) to->most = g->most;
    for (int k = 0; k < NCODE; k++) to->units[k] += g->units[k];
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s rom.sfc F*.BIN\n", argv[0]);
        return 2;
    }
    long size, bad = 0, skipped = 0;
    uint8_t *rom = load(argv[1], &size);
    if (size != 0x80000) { fprintf(stderr, "%s: not the 512 KiB ROM\n", argv[1]); return 2; }
    static Total total[2];
    Group all = {0}, g = {0};
    ppu_init();
    puts("per track view of 84 rows, means; units: 16-bit words over the link\n"
         "run        views colours most  >16     texel=  inside    runs  missed    plain    calls");
    for (int i = 2; i < argc; i++) {
        const char *name, *next = NULL;
        int len = run_name(argv[i], &name), next_len = i + 1 < argc ? run_name(argv[i + 1], &next) : -1;
        Cost c = {0};
        int views = count(argv[i], rom, &c, &g, &bad);
        if (views) {
            Total *t = &total[views - 1];
            const double ms[2 + 2 * NCODE] = {
                c.dsp_planes * 1000 / DSP_HZ, c.dsp_code * 1000 / DSP_HZ,
                c.units[PLAIN] * MS_UNIT, c.clocks[PLAIN] * 1000 / CPU_HZ,
                c.units[CALLS] * MS_UNIT, c.clocks[CALLS] * 1000 / CPU_HZ};
            t->n++;
            for (int k = 0; k < 2 + 2 * NCODE; k++) {
                t->sum[k] += ms[k];
                if (ms[k] > t->max[k]) t->max[k] = ms[k];
            }
        } else {
            skipped++;
        }
        if (len != next_len || strncmp(name, next, (size_t)len)) {
            print_group(name, len, &g);
            add(&all, &g);
            memset(&g, 0, sizeof g);
        }
    }
    print_group("all", 3, &all);
    puts("\nper picture, track rows only, ms (a model), mean / max");
    for (int v = 0; v < 2; v++) {
        const Total *t = &total[v];
        if (!t->n) continue;
        const double n = (double)t->n, planes = (v + 1) * ROWS * PPU_W / 4 * MS_UNIT;
        printf("%dP, %ld pictures\n", v + 1, t->n);
        printf("  four planes  DSP %5.1f / %5.1f  link %5.1f / %5.1f  68030   0\n", t->sum[0] / n, t->max[0], planes, planes);
        for (int k = 0; k < NCODE; k++)
            printf("  code, %s  DSP %5.1f / %5.1f  link %5.1f / %5.1f  68030 %5.1f / %5.1f\n", k ? "calls" : "plain",
                   t->sum[1] / n, t->max[1], t->sum[2 + 2 * k] / n, t->max[2 + 2 * k], t->sum[3 + 2 * k] / n, t->max[3 + 2 * k]);
    }
    printf("\n%ld snapshots skipped (no race); pixels not as ppu_m7_pixels: %ld\n", skipped, bad);
    free(rom);
    return bad != 0;
}
