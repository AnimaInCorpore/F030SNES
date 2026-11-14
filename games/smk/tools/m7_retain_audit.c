/* How much of the race picture changes from one frame to the next: the
 * input for keeping the parts that do not change (analysis/mode7-25fps.md,
 * "What changes between race pictures").
 *
 *   build/m7_retain_audit rom.sfc oklab555.bin F*.BIN
 *
 * The snapshots (SNAP.BIN format, src/snes_ppu.h) are consecutive frames in
 * frame order, from tools/ref65816.c (REF_SNAP_EVERY=1, REF_SNAP_FROM). Each
 * is rendered twice with the reference frame loop and row composer: as it
 * is and with OBJ taken out of TM. For frames in the one-player race layout
 * (sky 0-22, track 23-106, map 114-218) it counts, per region, the 16-pixel
 * groups whose shown colour differs from the frame before and from the one
 * two frames before, with and without sprites, and the rows whose Mode 7
 * matrix, centre, scroll or M7SEL differ.
 *
 * Then it runs the adaptive palette (src/palette.c) over the frames as the
 * runtime would, one picture every frame or every second frame, and counts
 * the map rows' groups whose four-plane content (CGRAM index -> slot)
 * differs from the picture two pictures before: what a double-buffered
 * screen would need redrawn there, slot remaps included.
 *
 * Host tool; nothing here runs on the Falcon. */
#include "snes_ppu.h"
#include "ppu_internal.h"
#include "palette.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W PPU_W
#define H PPU_H
#define GROUPS (W / 16)

typedef struct {
    int ok;                      /* in the 1P race layout */
    long frame;
    uint16_t full[H][W];         /* shown colour (BGR555; $8000 in forced blank) */
    uint16_t bg[H][W];           /* the same without sprites */
    uint8_t idx[H][W];           /* CGRAM index */
    int16_t m7[H][6];
    uint16_t m7ofs[H][2], bgofs[H][8];
    uint8_t m7sel[H], mode[H], inidisp[H], tm[H];
    uint32_t hist[256];          /* the reference's samples, as the DSP counts them */
    uint8_t cgram[512];
} Pic;

static Pic *cur;
static int pass;                 /* 0: as it is, 1: without sprites */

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

static uint16_t colour(const Regs *s, uint8_t idx)
{
    if (s->r[0x00] & 0x80) return 0x8000;
    return (uint16_t)(s->cgram[idx * 2] | s->cgram[idx * 2 + 1] << 8) & 0x7FFF;
}

static void record(const PpuInput *in, const Regs *s, int row, uint8_t *out)
{
    (void)out;
    uint8_t px[W];
    if (pass == 0) {
        ppu_ref_row(in, s, row, px);
        for (int x = 0; x < W; x++) {
            cur->idx[row][x] = px[x];
            cur->full[row][x] = colour(s, px[x]);
        }
        memcpy(cur->m7[row], s->m7, sizeof s->m7);
        memcpy(cur->m7ofs[row], s->m7ofs, sizeof s->m7ofs);
        memcpy(cur->bgofs[row], s->bgofs, sizeof s->bgofs);
        cur->m7sel[row] = s->r[0x1A];
        cur->mode[row] = s->r[0x05] & 7;
        cur->inidisp[row] = s->r[0x00];
        cur->tm[row] = s->r[0x2C];
    } else {
        Regs t = *s;
        t.r[0x2C] &= (uint8_t)~0x10;
        ppu_ref_row(in, &t, row, px);
        for (int x = 0; x < W; x++) cur->bg[row][x] = colour(s, px[x]);
    }
}

static void render(const char *path, const uint8_t *rom, Pic *pic)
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
    static uint8_t unused[W * H];
    for (int i = 0; i < 256; i++) map[i] = (uint8_t)i;     /* out: CGRAM indices */
    PpuInput in = {vram, cgram, oam, io, bgofs, m7, m7ofs, ppu_abus_hirom, &bus,
                   log, (int)nlog, map, hist, NULL, oamseg, (int)noamseg, ppu_aptr_hirom};
    cur = pic;
    for (pass = 0; pass < 2; pass++) {
        memset(hist, 0, sizeof hist);
        ppu_init();
        ppu_render_rows(&in, unused, record);
        if (pass == 0) memcpy(pic->hist, hist, sizeof hist);
    }
    memcpy(pic->cgram, cgram, 512);

    int ok = wram[0x36] == 0x02;                            /* racing */
    for (int y = 23; y <= 106 && ok; y++) ok = pic->mode[y] == 7 && !(pic->inidisp[y] & 0x80);
    for (int y = 114; y <= 218 && ok; y++) ok = pic->mode[y] == 7 && !(pic->inidisp[y] & 0x80) && (pic->tm[y] & 1);
    pic->ok = ok;
    const char *b = strrchr(path, '/');
    pic->frame = strtol(b ? b + 2 : path + 1, NULL, 16);  /* Fnnnnnnnn.BIN */
    free(snap);
}

static const struct { const char *name; int a, b; } regions[] = {
    {"sky 0-22", 0, 22}, {"track 23-106", 23, 106}, {"map 114-218", 114, 218},
};
#define NREG 3

/* groups of rows y0..y1 whose content differs (a row whose brightness differs counts whole) */
static int changed(const Pic *a, const Pic *b, int bgonly, int y0, int y1)
{
    int c = 0;
    for (int y = y0; y <= y1; y++) {
        if ((a->inidisp[y] ^ b->inidisp[y]) & 0x8F) { c += GROUPS; continue; }
        const uint16_t *ra = bgonly ? a->bg[y] : a->full[y], *rb = bgonly ? b->bg[y] : b->full[y];
        for (int g = 0; g < GROUPS; g++) c += memcmp(ra + g * 16, rb + g * 16, 32) != 0;
    }
    return c;
}

static int reg_rows(const Pic *a, const Pic *b, int y0, int y1)
{
    int c = 0;
    for (int y = y0; y <= y1; y++)
        c += memcmp(a->m7[y], b->m7[y], sizeof a->m7[y]) || memcmp(a->m7ofs[y], b->m7ofs[y], sizeof a->m7ofs[y])
             || memcmp(a->bgofs[y], b->bgofs[y], sizeof a->bgofs[y]) || a->m7sel[y] != b->m7sel[y];
    return c;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s rom.sfc oklab555.bin F*.BIN\n", argv[0]);
        return 2;
    }
    long size;
    uint8_t *rom = load(argv[1], &size);
    uint8_t *okraw = load(argv[2], &size);
    static int16_t oklab[32768 * 3];
    for (int i = 0; i < 32768 * 3; i++) oklab[i] = (int16_t)(okraw[i * 2] << 8 | okraw[i * 2 + 1]);
    int nf = argc - 3;
    Pic *pics = calloc((size_t)nf, sizeof *pics);
    if (!pics) { perror("calloc"); return 2; }
    int nok = 0;
    for (int i = 0; i < nf; i++) {
        render(argv[3 + i], rom, &pics[i]);
        nok += pics[i].ok;
    }
    printf("%d snapshots (frames %ld-%ld), %d in the 1P race layout\n", nf, pics[0].frame, pics[nf - 1].frame, nok);

    for (int gap = 1; gap <= 2; gap++) {
        printf("\nframe f against f-%d (groups of 16 pixels; mean / max):\n", gap);
        for (int r = 0; r < NREG; r++) {
            int y0 = regions[r].a, y1 = regions[r].b, tot = (y1 - y0 + 1) * GROUPS;
            long n = 0, sf = 0, sb = 0, mf = 0, mb = 0, still = 0, regs = 0;
            for (int i = gap; i < nf; i++) {
                const Pic *a = &pics[i - gap], *b = &pics[i];
                if (!a->ok || !b->ok || b->frame - a->frame != gap) continue;
                int f = changed(a, b, 0, y0, y1), g = changed(a, b, 1, y0, y1);
                n++; sf += f; sb += g;
                if (f > mf) mf = f;
                if (g > mb) mb = g;
                still += g == 0;
                regs += reg_rows(a, b, y0, y1) > 0;
            }
            if (!n) continue;
            printf("  %-13s %4d groups: %6.1f / %4ld changed (%4.1f%% / %4.1f%%), without sprites %6.1f / %4ld; "
                   "%ld pairs, %ld with the background unchanged, %ld with Mode 7 or scroll registers changed\n",
                   regions[r].name, tot, (double)sf / n, mf, 100.0 * sf / n / tot, 100.0 * mf / tot,
                   (double)sb / n, mb, n, still, regs);
        }
    }

    for (int step = 1; step <= 2; step++) {
        static uint8_t slot[3][H][W];                       /* the last three pictures' slots */
        Palette pal;
        memset(&pal, 0, sizeof pal);
        const int warm = 20;                                /* pictures before counting */
        long npic = 0, nchg = 0, n = 0, ss = 0, si = 0, ms = 0, nrm = 0, srm = 0, mrm = 0;
        for (int i = 0; i < nf; i += step) {
            const Pic *b = &pics[i];
            int chg = palette_update(&pal, b->hist, b->cgram, oklab);
            uint8_t (*sl)[W] = slot[npic % 3];
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) sl[y][x] = pal.map[b->idx[y][x]];
            if (npic >= warm && b->ok && pics[i - 2 * step].ok) {
                uint8_t (*s2)[W] = slot[(npic + 1) % 3];    /* two pictures before */
                const Pic *a = &pics[i - 2 * step];
                int cs = 0, ci = 0, rm = 0;
                for (int y = 114; y <= 218; y++)
                    for (int g = 0; g < GROUPS; g++) {
                        int ds = memcmp(&sl[y][g * 16], &s2[y][g * 16], 16) != 0;
                        int di = memcmp(&b->idx[y][g * 16], &a->idx[y][g * 16], 16) != 0;
                        cs += ds; ci += di; rm += ds && !di;
                    }
                n++; nchg += chg; ss += cs; si += ci; nrm += rm > 0; srm += rm;
                if (cs > ms) ms = cs;
                if (rm > mrm) mrm = rm;
            }
            npic++;
        }
        if (!n) continue;
        printf("\nadaptive palette, a picture every %d frame%s, against the picture two before (double buffer):\n"
               "  %ld pictures counted, the palette changed in %ld; map groups to redraw %.1f / %ld "
               "(CGRAM index changes alone %.1f); pictures where slot remaps alone add groups: %ld, "
               "adding %.1f / %ld\n", step, step > 1 ? "s" : "", n, nchg, (double)ss / n, ms, (double)si / n,
               nrm, (double)srm / n, mrm);
    }
    return 0;
}
