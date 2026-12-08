/* Test data for the race program's Mode 7 kernel (falcon/dsp/race.asm,
 * RACETEST.TOS): from race snapshots, every row the reference draws as
 * Mode 7 with BG1 shown, its segments (src/m7_plan.c) and the 64 plane
 * words the reference composes for it with OBJ taken out of TM.
 *
 *   build/race_pack rom.sfc out.bin [-seed n] F*.BIN
 *
 * The slot table (CGRAM index -> palette slot) is random per frame (seeded):
 * any table checks the kernel, and a random one sets every plane bit. The
 * output is derived from the ROM's data (VRAM, the reference's pictures):
 * it stays under build/.
 *
 * File, all fields big-endian:
 *   "RACEPAK1", u32 frames
 *   per frame: u32 rows, u32 source frame, u8 lut[256],
 *              u16 vram[16384] (VRAM words $0000-$3FFF, low byte = byte 2i),
 *              u32 hist[256] (the reference's samples over these rows:
 *                             every 16th pixel, counted 1 each),
 *              rows x { u16 row, u16 nseg,
 *                       RP_SEGS x {u16 kind, u16 count, i32 u, v, du, dv},
 *                       i32 vx, vy, a, c, u16 sel, u16 pad,
 *                       u16 planes[64] }
 * (RP_SEGS segment slots per row, unused ones zero.)
 *
 * Also prints per frame the row layout, M7SEL values and segment kinds.
 * Host tool; nothing here runs on the Falcon. */
#include "snes_ppu.h"
#include "ppu_internal.h"
#include "palette.h"
#include "m7_plan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W PPU_W
#define H PPU_H
#define RP_SEGS 8                /* the race needs at most 3 (clipped rows) */

typedef struct {
    int on;                      /* a Mode 7 row with BG1 shown */
    PpuM7Line l;
    M7Seg seg[RP_SEGS];
    int nseg;
    uint16_t planes[64];
} Row;

static Row rows[H];
static uint8_t lut[256];
static uint32_t hist[256];
static int bad_rows;             /* rows the kernel does not cover */

static uint8_t *load(const char *path, long *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)*size);
    if (!d || fread(d, 1, (size_t)*size, f) != (size_t)*size) { perror(path); exit(2); }
    fclose(f);
    return d;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void w32(FILE *f, uint32_t v) { uint8_t b[4] = {v >> 24, v >> 16, v >> 8, v}; fwrite(b, 1, 4, f); }
static void w16(FILE *f, uint32_t v) { uint8_t b[2] = {v >> 8, v}; fwrite(b, 1, 2, f); }

static void record(const PpuInput *in, const Regs *s, int row, uint8_t *out)
{
    (void)out;
    Row *r = &rows[row];
    r->on = !(s->r[0x00] & 0x80) && (s->r[0x05] & 7) == 7 && (s->r[0x2C] & 1);
    if (!r->on) return;
    if (ppu_win_layers(s) & 1) {     /* BG1 hidden by a window: not the kernel's */
        bad_rows++;
        r->on = 0;
        return;
    }
    ppu_mode7_setup(s, row, &r->l);
    M7Seg seg[M7_MAX_SEGS];
    int n = m7_plan(&r->l, seg);
    if (n > RP_SEGS) {
        bad_rows++;
        r->on = 0;
        return;
    }
    r->nseg = n;
    memcpy(r->seg, seg, sizeof(M7Seg) * (size_t)n);
    Regs t = *s;
    t.r[0x2C] &= (uint8_t)~0x10;     /* without sprites */
    uint8_t px[W];
    ppu_ref_row(in, &t, row, px);    /* adds this row's samples to hist (x16) */
    for (int g = 0; g < 16; g++) {
        uint16_t p0 = 0, p1 = 0, p2 = 0, p3 = 0;
        for (int k = 0; k < 16; k++) {
            uint8_t c = px[g * 16 + k];
            uint16_t bit = (uint16_t)(0x8000 >> k);
            if (c & 1) p0 |= bit;
            if (c & 2) p1 |= bit;
            if (c & 4) p2 |= bit;
            if (c & 8) p3 |= bit;
        }
        r->planes[g * 4] = p0;
        r->planes[g * 4 + 1] = p1;
        r->planes[g * 4 + 2] = p2;
        r->planes[g * 4 + 3] = p3;
    }
}

static uint32_t rng = 0x13579BDF;
static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s rom.sfc out.bin [-seed n] F*.BIN\n", argv[0]);
        return 2;
    }
    long romsize;
    const uint8_t *rom = load(argv[1], &romsize);
    if (romsize != 512 * 1024) {
        fprintf(stderr, "%s: %ld bytes, expected the 512 KiB ROM\n", argv[1], romsize);
        return 2;
    }
    argv++;
    argc--;
    int a = 2;
    if (a + 1 < argc && !strcmp(argv[a], "-seed")) { rng = (uint32_t)strtoul(argv[a + 1], 0, 0); a += 2; }
    FILE *out = fopen(argv[1], "wb");
    if (!out) { perror(argv[1]); return 2; }
    fwrite("RACEPAK1", 1, 8, out);
    w32(out, (uint32_t)(argc - a));
    long total_rows = 0, kinds[4] = {0, 0, 0, 0}, kpix[4] = {0, 0, 0, 0};
    for (; a < argc; a++) {
        long n;
        uint8_t *snap = load(argv[a], &n);
        if (n < 12 || memcmp(snap, "SMKXSNAP", 8) || be32(snap + 8) != PPU_SNAP_VERSION) {
            fprintf(stderr, "%s: not a version %d SMKX snapshot\n", argv[a], PPU_SNAP_VERSION);
            return 2;
        }
        const uint8_t *p = snap + 12;
        const uint8_t *vram = p; p += 65536;
        const uint8_t *cgram = p; p += 512;
        const uint8_t *oam = p; p += 544;
        const uint8_t *io = p; p += 0x6000;
        static uint16_t bgofs[8], m7[6], m7ofs[2];
        for (int i = 0; i < 8; i++) { bgofs[i] = be16(p); p += 2; }
        for (int i = 0; i < 6; i++) { m7[i] = be16(p); p += 2; }
        for (int i = 0; i < 2; i++) { m7ofs[i] = be16(p); p += 2; }
        uint32_t nlog = be32(p); p += 4;
        static PpuWrite log[256];
        for (int i = 0; i < 256; i++) {
            log[i].line = be16(p); log[i].reg = be16(p + 2); log[i].value = p[4]; log[i].pad = 0;
            p += 6;
        }
        const uint8_t *wram = p; p += 131072;
        const uint8_t *sram = p; p += 2048;
        p += 28672 + 2 * PAL_SNAP_BYTES;
        uint32_t noamseg = be32(p); p += 4;
        static PpuOamSeg oamseg[PPU_OAMSEG_MAX];
        for (int i = 0; i < PPU_OAMSEG_MAX; i++) {
            oamseg[i].line = be16(p);
            memcpy(oamseg[i].oam, p + 4, PPU_OAM_BYTES);
            p += 4 + PPU_OAM_BYTES;
        }
        if (noamseg > PPU_OAMSEG_MAX) noamseg = PPU_OAMSEG_MAX;
        if (p - snap != n) {
            fprintf(stderr, "%s: %ld bytes, expected %ld\n", argv[a], n, (long)(p - snap));
            return 2;
        }
        if (nlog > 256) nlog = 256;
        /* the source frame number from the name (Fnnnnnnn.BIN, hex) */
        const char *base = strrchr(argv[a], '/');
        base = base ? base + 1 : argv[a];
        uint32_t frame = base[0] == 'F' ? (uint32_t)strtoul(base + 1, 0, 16) : 0;

        for (int i = 0; i < 256; i++) lut[i] = (uint8_t)(rnd() & 15);
        memset(rows, 0, sizeof rows);
        memset(hist, 0, sizeof hist);
        bad_rows = 0;
        PpuBus bus = {wram, sram, rom};
        static uint8_t unused[W * H];
        PpuInput in = {vram, cgram, oam, io, bgofs, m7, m7ofs, ppu_abus_hirom, &bus,
                       log, (int)nlog, lut, hist, NULL, oamseg, (int)noamseg, ppu_aptr_hirom};
        ppu_init();
        ppu_render_rows(&in, unused, record);

        int nr = 0, first = -1, last = -1;
        uint8_t sels[8];
        int nsel = 0;
        for (int r = 0; r < H; r++) {
            if (!rows[r].on) continue;
            nr++;
            if (first < 0) first = r;
            last = r;
            int k;
            for (k = 0; k < nsel && sels[k] != rows[r].l.sel; k++) {}
            if (k == nsel && nsel < 8) sels[nsel++] = rows[r].l.sel;
            for (int s = 0; s < rows[r].nseg; s++) {
                kinds[rows[r].seg[s].kind]++;
                kpix[rows[r].seg[s].kind] += rows[r].seg[s].count;
            }
        }
        total_rows += nr;
        printf("%s: frame %u, %d Mode 7 rows (%d-%d), %d rows not covered, M7SEL", base, frame, nr,
               first, last, bad_rows);
        for (int k = 0; k < nsel; k++) printf(" %02X", sels[k]);
        printf("\n");

        w32(out, (uint32_t)nr);
        w32(out, frame);
        fwrite(lut, 1, 256, out);
        for (int i = 0; i < 16384; i++) w16(out, (uint32_t)(vram[2 * i] | vram[2 * i + 1] << 8));
        for (int i = 0; i < 256; i++) w32(out, hist[i] / 16);
        for (int r = 0; r < H; r++) {
            const Row *rw = &rows[r];
            if (!rw->on) continue;
            w16(out, (uint32_t)r);
            w16(out, (uint32_t)rw->nseg);
            for (int s = 0; s < RP_SEGS; s++) {
                M7Seg z = {0, 0, 0, 0, 0, 0};
                const M7Seg *g = s < rw->nseg ? &rw->seg[s] : &z;
                w16(out, g->kind);
                w16(out, g->count);
                w32(out, (uint32_t)g->u);
                w32(out, (uint32_t)g->v);
                w32(out, (uint32_t)g->du);
                w32(out, (uint32_t)g->dv);
            }
            w32(out, (uint32_t)rw->l.vx);
            w32(out, (uint32_t)rw->l.vy);
            w32(out, (uint32_t)rw->l.a);
            w32(out, (uint32_t)rw->l.c);
            w16(out, rw->l.sel);
            w16(out, 0);
            for (int i = 0; i < 64; i++) w16(out, rw->planes[i]);
        }
        free(snap);
    }
    fclose(out);
    printf("rows %ld; segments INSIDE %ld (%ld px), TILE0 %ld (%ld px), FILL %ld (%ld px)\n", total_rows,
           kinds[1], kpix[1], kinds[2], kpix[2], kinds[3], kpix[3]);
    return 0;
}
