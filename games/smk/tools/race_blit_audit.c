/* What the race's sprites would cost if the Blitter drew them over the
 * DSP's picture instead of the DSP composing them (analysis/mode7-25fps.md,
 * "The race's sprites by Blitter, counted"). Counts, it does not draw.
 *
 *   build/race_blit_audit rom.sfc F*.BIN
 *
 * The snapshots (SNAP.BIN format, src/snes_ppu.h) are consecutive frames in
 * frame order (tools/ref65816.c, REF_SNAP_EVERY=1, REF_SNAP_FROM). The
 * reference frame loop gives each row's registers and OAM segment; the
 * sprites in range of a drawn row follow ppu_obj_line's rules (sizes from
 * OBSEL, 32 entries and 34 slivers a line), and their opaque pixels are
 * checked against ppu_obj_line's, pixel for pixel.
 *
 * Cost model: F030Arcade's R-Type ("Blitter work for the sprites", the
 * "now" method with f030fastbobs' plane count as Y): one HOG launch for
 * every row of every entry that has an opaque pixel on the screen, over the
 * 16-pixel groups from its first to its last opaque pixel, four planes; per
 * plane and group a source read and a destination write, plus a destination
 * read where the group's endmask is partial (the opacity rides in the
 * endmasks). 60 cycles a launch plus 4.9 a bus access at 16 MHz: Hatari's
 * figures with no overlap of the 030's setup and the transfer, an upper
 * bound for hardware.
 *
 * Regions: the sky (mode 0 rows), the track (mode 7 rows) and, in the
 * one-player layout, the map view (rows 114-218), which keeps its
 * background: there the boxes the entries covered two pictures before are
 * restored first, one launch a box (whole groups, four planes, a read and a
 * write a word).
 *
 * Also counted: entry rows of priority 0 on mode 7 rows (behind BG1: drawn
 * on top they need a mask of the track's transparent pixels), and the
 * characters the Blitter's planar copies would need converted: 8x8
 * characters with their palette and flip drawn this frame that were not
 * drawn the frame before or whose VRAM changed.
 *
 * Host tool; nothing here runs on the Falcon. */
#include "snes_ppu.h"
#include "ppu_internal.h"
#include "palette.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CYC_LAUNCH 60.0
#define CYC_ACCESS 4.9
#define CPU_HZ 16000000.0
#define PLANES 4
#define MAXBOX 1024

enum { R_SKY, R_TRACK, R_MAP, NREG };
static const char *reg_name[NREG] = {"sky", "track", "map (1P)"};

typedef struct { int x0, x1, y0, y1; } Box;   /* groups x0..x1, rows y0..y1 */

typedef struct {
    long rows[NREG], launches[NREG], access[NREG];
    long pri0_m7, mismatch, convert, chars;
    Box box[MAXBOX];
    int nbox;
    int map1p;
} Frame;

static Frame *fr;                    /* the frame being counted */
static uint8_t seen_now[1 << 19], seen_before[1 << 19];
static uint8_t vram_before[65536];
static const uint8_t *vram_now;
static int have_before;

static const uint8_t obj_sizes[8][2][2] = {
    {{8, 8}, {16, 16}}, {{8, 8}, {32, 32}}, {{8, 8}, {64, 64}}, {{16, 16}, {32, 32}},
    {{16, 16}, {64, 64}}, {{32, 32}, {64, 64}}, {{16, 32}, {32, 64}}, {{16, 32}, {32, 32}},
};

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

static uint16_t vram_word(const uint8_t *vram, uint32_t word)
{
    word &= 0x7FFF;
    return (uint16_t)(vram[word * 2] | (vram[word * 2 + 1] << 8));
}

/* One drawn row: the entries in range as ppu_obj_line takes them. */
static void record(const PpuInput *in, const Regs *s, int row, uint8_t *out)
{
    (void)out;
    if ((s->r[0x00] & 0x80) || !(s->r[0x2C] & 0x10)) return;   /* forced blank, no OBJ */
    int mode = s->r[0x05] & 7;
    int reg = fr->map1p && row >= 114 && row <= 218 ? R_MAP : mode == 7 ? R_TRACK : R_SKY;
    uint8_t obsel = s->r[0x01];
    uint32_t base = (uint32_t)(obsel & 7) << 13;
    uint32_t gap = (uint32_t)(((obsel >> 3) & 3) + 1) << 12;
    const uint8_t (*sz)[2] = obj_sizes[obsel >> 5];
    int list[32], n = 0;
    for (int i = 0; i < 128 && n < 32; i++) {
        const uint8_t *e = s->oam + i * 4;
        uint8_t hi = (s->oam[512 + (i >> 2)] >> ((i & 3) * 2)) & 3;
        int w = sz[hi >> 1][0], h = sz[hi >> 1][1];
        int x = e[0] | ((hi & 1) << 8);
        if (x >= 256) x -= 512;
        if (((row - e[1]) & 0xFF) >= h || x <= -w || x >= 256) continue;
        list[n++] = i;
    }
    uint8_t opaque[PPU_W];
    memset(opaque, 0, sizeof opaque);
    int slivers = 0;
    for (int k = n - 1; k >= 0; k--) {
        int i = list[k];
        const uint8_t *e = s->oam + i * 4;
        uint8_t hi = (s->oam[512 + (i >> 2)] >> ((i & 3) * 2)) & 3;
        int w = sz[hi >> 1][0], h = sz[hi >> 1][1];
        int x = e[0] | ((hi & 1) << 8);
        if (x >= 256) x -= 512;
        int dy = (row - e[1]) & 0xFF;
        uint8_t attr = e[3];
        if (attr & 0x80) dy = h - 1 - dy;
        int tcol0 = e[2] & 15, trow0 = e[2] >> 4, table = attr & 1;
        int pal = (attr >> 1) & 7, pri = (attr >> 4) & 3;
        uint8_t m[PPU_W];                       /* this entry's opaque pixels on the row */
        memset(m, 0, sizeof m);
        int first = 256, last = -1, cut = 0;
        for (int col = 0; col < w / 8; col++) {
            int sx = x + col * 8;
            if (sx <= -8 || sx >= 256) continue;
            if (++slivers > 34) { cut = 1; break; }
            int c = (attr & 0x40) ? (w / 8 - 1 - col) : col;
            int chr = (((trow0 + (dy >> 3)) & 15) << 4) | ((tcol0 + c) & 15);
            uint32_t addr = (base + (table ? gap : 0) + (uint32_t)chr * 16) & 0x7FFF;
            /* the character for the Blitter's copies: once a frame, per palette and flip */
            uint32_t key = addr >> 4 | (uint32_t)pal << 11 | (uint32_t)((attr >> 6) & 1) << 14;
            if (!seen_now[key]) {
                seen_now[key] = 1;
                fr->chars++;
                int changed = !have_before || !seen_before[key]
                              || memcmp(vram_now + addr * 2, vram_before + addr * 2, 32);
                fr->convert += changed;
            }
            uint16_t p01 = vram_word(in->vram, addr + (dy & 7));
            uint16_t p23 = vram_word(in->vram, addr + 8 + (dy & 7));
            for (int px = 0; px < 8; px++) {
                int X = sx + px;
                if (X < 0 || X >= 256) continue;
                int bit = (attr & 0x40) ? px : 7 - px;
                int v = ((p01 >> bit) & 1) | (((p01 >> (bit + 8)) & 1) << 1) |
                        (((p23 >> bit) & 1) << 2) | (((p23 >> (bit + 8)) & 1) << 3);
                if (v) {
                    m[X] = 1;
                    opaque[X] = 1;
                    if (X < first) first = X;
                    if (X > last) last = X;
                }
            }
        }
        if (last >= 0) {
            int g0 = first >> 4, g1 = last >> 4, partial = 0;
            for (int g = g0; g <= g1; g++) {
                int full = 1;
                for (int px = 0; px < 16; px++) full &= m[g * 16 + px];
                partial += !full;
            }
            int nw = g1 - g0 + 1;
            fr->rows[reg]++;
            fr->launches[reg]++;
            fr->access[reg] += PLANES * (2 * nw + partial);
            if (pri == 0 && mode == 7) fr->pri0_m7++;
            if (reg == R_MAP && fr->nbox < MAXBOX) {
                /* the entry's box on the screen, merged with the box from its rows above */
                int bx0 = (x < 0 ? 0 : x) >> 4, bx1 = ((x + w - 1) > 255 ? 255 : x + w - 1) >> 4;
                Box *b = NULL;
                for (int j = 0; j < fr->nbox; j++)
                    if (fr->box[j].x0 == bx0 && fr->box[j].x1 == bx1 && fr->box[j].y1 == row - 1) {
                        b = &fr->box[j];
                        break;
                    }
                if (b) b->y1 = row;
                else fr->box[fr->nbox++] = (Box){bx0, bx1, row, row};
            }
        }
        if (cut) break;
    }
    /* the union of the entries' opaque pixels against the reference's sprite line */
    uint16_t ref[PPU_W];
    ppu_obj_line(in, s, row, ref);
    for (int X = 0; X < PPU_W; X++) fr->mismatch += opaque[X] != ((ref[X] & 0x400) != 0);
}

static void count(const char *path, const uint8_t *rom, Frame *f)
{
    long n;
    uint8_t *snap = load(path, &n);
    if (n < 12 || memcmp(snap, "SMKXSNAP", 8) || be32(snap + 8) != PPU_SNAP_VERSION) {
        fprintf(stderr, "%s: not a version %d SMKX snapshot\n", path, PPU_SNAP_VERSION);
        exit(2);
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
        fprintf(stderr, "%s: %ld bytes, expected %ld\n", path, n, (long)(p - snap));
        exit(2);
    }
    if (nlog > 256) nlog = 256;

    PpuBus bus = {wram, sram, rom};
    static uint8_t map[256];
    static uint32_t hist[256];
    static uint8_t unused[PPU_W * PPU_H];
    for (int i = 0; i < 256; i++) map[i] = (uint8_t)i;
    PpuInput in = {vram, cgram, oam, io, bgofs, m7, m7ofs, ppu_abus_hirom, &bus,
                   log, (int)nlog, map, hist, NULL, oamseg, (int)noamseg, ppu_aptr_hirom};

    /* the layout first (a pass that only reads the registers), then the count */
    memset(f, 0, sizeof *f);
    f->map1p = wram[0x36] == 0x02 ? -1 : 0;
    if (f->map1p) {
        int m7rows = 0;
        PpuFrame pf;
        ppu_frame_start(&in, &pf);
        for (int line = 0; line <= PPU_H; line++) {
            ppu_frame_line(&in, &pf, line);
            int row = line - 1;
            if (row >= 114 && row <= 218 && (pf.s.r[0x05] & 7) == 7) m7rows++;
        }
        f->map1p = m7rows == 105;
    }
    fr = f;
    vram_now = vram;
    memset(seen_now, 0, sizeof seen_now);
    ppu_init();
    ppu_render_rows(&in, unused, record);
    memcpy(seen_before, seen_now, sizeof seen_before);
    memcpy(vram_before, vram, sizeof vram_before);
    have_before = 1;
    free(snap);
}

static double ms(long launches, long access) { return (launches * CYC_LAUNCH + access * CYC_ACCESS) * 1000.0 / CPU_HZ; }

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s rom.sfc F*.BIN\n", argv[0]);
        return 2;
    }
    long size;
    uint8_t *rom = load(argv[1], &size);
    int nf = argc - 2;
    Frame *frames = calloc((size_t)nf, sizeof *frames);
    if (!frames) { perror("calloc"); return 2; }
    for (int i = 0; i < nf; i++) count(argv[2 + i], rom, &frames[i]);

    long n = 0, n1p = 0, mism = 0;
    double sum[NREG + 2] = {0}, max[NREG + 2] = {0};
    double s_rows[NREG] = {0}, s_launch[NREG] = {0}, s_acc[NREG] = {0}, m_rows[NREG] = {0};
    double s_restore = 0, m_restore = 0, s_rl = 0, s_pri0 = 0, m_pri0 = 0, s_conv = 0, m_conv = 0, s_chars = 0;
    for (int i = 2; i < nf; i++) {
        Frame *f = &frames[i], *old = &frames[i - 2];
        n++;
        n1p += f->map1p == 1;
        mism += f->mismatch;
        double total = 0;
        for (int r = 0; r < NREG; r++) {
            double t = ms(f->launches[r], f->access[r]);
            sum[r] += t;
            if (t > max[r]) max[r] = t;
            total += t;
            s_rows[r] += (double)f->rows[r];
            if (f->rows[r] > m_rows[r]) m_rows[r] = (double)f->rows[r];
            s_launch[r] += (double)f->launches[r];
            s_acc[r] += (double)f->access[r];
        }
        double rest = 0;
        long rl = 0;
        if (f->map1p == 1 && old->map1p == 1)
            for (int j = 0; j < old->nbox; j++) {
                const Box *b = &old->box[j];
                rl++;
                rest += ms(1, (long)PLANES * 2 * (b->x1 - b->x0 + 1) * (b->y1 - b->y0 + 1));
            }
        s_restore += rest;
        s_rl += (double)rl;
        if (rest > m_restore) m_restore = rest;
        total += rest;
        sum[NREG] += total;
        if (total > max[NREG]) max[NREG] = total;
        s_pri0 += (double)f->pri0_m7;
        if (f->pri0_m7 > m_pri0) m_pri0 = (double)f->pri0_m7;
        s_conv += (double)f->convert;
        if (f->convert > m_conv) m_conv = (double)f->convert;
        s_chars += (double)f->chars;
    }
    printf("%d snapshots (%ld counted, %ld in the 1P layout); opaque sprite pixels not as ppu_obj_line: %ld\n",
           nf, n, n1p, mism);
    printf("Blitter, HOG, 4 planes, no setup overlap (Hatari's figures: %.0f cycles a launch, %.1f a bus access, "
           "16 MHz); per picture, mean / max:\n", CYC_LAUNCH, CYC_ACCESS);
    for (int r = 0; r < NREG; r++) {
        if (!s_rows[r]) continue;
        printf("  %-9s entry rows %6.1f / %4.0f, launches %6.1f, bus accesses %7.1f: %5.2f / %5.2f ms\n",
               reg_name[r], s_rows[r] / n, m_rows[r], s_launch[r] / n, s_acc[r] / n, sum[r] / n, max[r]);
    }
    if (s_rl)
        printf("  map restore (the boxes of two pictures before): %.1f launches, %5.2f / %5.2f ms\n",
               s_rl / n, s_restore / n, m_restore);
    printf("  all       %5.2f / %5.2f ms\n", sum[NREG] / n, max[NREG]);
    printf("entry rows of priority 0 on mode 7 rows (need the track's mask): %.1f / %.0f\n", s_pri0 / n, m_pri0);
    printf("characters drawn (8x8, per palette and flip): %.1f; new or changed against the frame before "
           "(to convert to planar): %.1f / %.0f\n", s_chars / n, s_conv / n, m_conv);
    return 0;
}
