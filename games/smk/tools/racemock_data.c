/* RACEMOCK's data and check (analysis/race-true-colour.md, "The mock-up").
 *
 *   build/racemock_data pack rom.sfc OUT.BIN START.BIN TURN.BIN F*.BIN
 *   build/racemock_data check OUT.BIN SHOT*.BIN
 *
 * pack takes one course out of race snapshots (tools/ref65816.c, a time
 * trial): START gives the VRAM, the colours, the camera (a kart that looks
 * north), the sky, the map and the kart straight on, TURN the kart turning
 * right, the others the map's kart from 16 sides, some cameras for the check
 * and the colours that go into registers.
 *
 * check compares the track of every picture the Falcon wrote with
 * ppu_m7_texel for the rows it was drawn from, pixel for pixel, and the first
 * pictures' rows with the snapshots' cameras.
 *
 * Host tool. */
#include "snes_ppu.h"
#include "ppu_internal.h"
#include "palette.h"
#include "racemock.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    PpuInput in;
    uint16_t bg[8], m7[6], ofs[2];
    PpuWrite log[256];
    PpuOamSeg seg[PPU_OAMSEG_MAX];
    PpuBus bus;
    const uint8_t *wram;
    int x, y, heading;                   /* the kart */
} Snap;

static RmData d;
static uint8_t map[256];
static uint32_t hist[256];

static unsigned be16(const uint8_t *p) { return p[0] * 256u + p[1]; }
static unsigned be32(const uint8_t *p) { return be16(p) * 65536u + be16(p + 2); }
static unsigned le16(const uint8_t *p) { return p[0] + p[1] * 256u; }

static void swap16(void *p, size_t n)
{
    uint16_t *w = p;
    while (n--) { *w = (uint16_t)be16((uint8_t *)w); w++; }
}

static void swap32(void *p, size_t n)
{
    uint8_t *b = p;
    for (; n--; b += 4) { uint32_t v = be32(b); memcpy(b, &v, 4); }
}

#define SWAP16(field) swap16(&(field), sizeof(field) / 2)
#define SWAP32(field) swap32(&(field), sizeof(field) / 4)

static void swap_all(void)
{
    SWAP32(d.magic); SWAP32(d.size); SWAP32(d.unit); SWAP32(d.reg); SWAP16(d.colour); SWAP16(d.vram);
    SWAP16(d.sine); SWAP16(d.scale); SWAP32(d.dist); SWAP32(d.map_vx); SWAP32(d.map_vy); SWAP16(d.map_a);
    SWAP16(d.start_x); SWAP16(d.start_y); SWAP16(d.sky); SWAP16(d.map); SWAP16(d.kart); SWAP16(d.mini_at);
    SWAP16(d.mini); SWAP32(d.pose);
}

static uint8_t *load(const char *path, long want)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    uint8_t *p = malloc((size_t)size + 1);
    if (!p || size != want || fread(p, 1, (size_t)size, f) != (size_t)size) {
        fprintf(stderr, "%s: %ld bytes, expected %ld\n", path, size, want);
        exit(2);
    }
    fclose(f);
    return p;
}

static void open_snap(Snap *s, const char *path, const uint8_t *rom)
{
    const uint8_t *p = load(path, 12 + 65536 + 512 + 544 + 0x6000 + 32 + 4 + 256 * 6 + 131072 + 2048 + 28672
                            + 2 * PAL_SNAP_BYTES + 4 + PPU_OAMSEG_MAX * (4 + PPU_OAM_BYTES));
    if (memcmp(p, "SMKXSNAP", 8) || be32(p + 8) != PPU_SNAP_VERSION) {
        fprintf(stderr, "%s: not a snapshot of version %d\n", path, PPU_SNAP_VERSION);
        exit(2);
    }
    memset(s, 0, sizeof *s);
    p += 12;
    s->in.vram = p; p += 65536;
    s->in.cgram = p; p += 512;
    s->in.oam = p; p += 544;
    s->in.io = p; p += 0x6000;
    for (int i = 0; i < 8; i++, p += 2) s->bg[i] = (uint16_t)be16(p);
    for (int i = 0; i < 6; i++, p += 2) s->m7[i] = (uint16_t)be16(p);
    for (int i = 0; i < 2; i++, p += 2) s->ofs[i] = (uint16_t)be16(p);
    s->in.nlog = (int)be32(p); p += 4;
    for (int i = 0; i < 256; i++, p += 6)
        s->log[i] = (PpuWrite){(uint16_t)be16(p), (uint16_t)be16(p + 2), p[4], 0};
    s->wram = p;
    s->bus = (PpuBus){p, p + 131072, rom};
    p += 131072 + 2048 + 28672 + 2 * PAL_SNAP_BYTES;
    s->in.noamseg = (int)be32(p); p += 4;
    if (s->wram[0x36] != 2 || s->in.nlog > 256 || s->in.noamseg > PPU_OAMSEG_MAX) {
        fprintf(stderr, "%s: not a race\n", path);
        exit(2);
    }
    for (int i = 0; i < PPU_OAMSEG_MAX; i++, p += 4 + PPU_OAM_BYTES) {
        s->seg[i].line = (uint16_t)be16(p);
        memcpy(s->seg[i].oam, p + 4, PPU_OAM_BYTES);
    }
    s->in.bgofs = s->bg; s->in.m7 = s->m7; s->in.m7ofs = s->ofs;
    s->in.abus = ppu_abus_hirom; s->in.aptr = ppu_aptr_hirom; s->in.ctx = &s->bus;
    s->in.log = s->log; s->in.map = map; s->in.hist = hist; s->in.oamseg = s->seg;
    s->x = (int)le16(s->wram + 0x1018);
    s->y = (int)le16(s->wram + 0x101C);
    s->heading = (int)le16(s->wram + 0x102A);
}

/* One pass over a snapshot: the background (without the HUD's BG2), the
 * sprites and the mode 7 rows as the frame loop has them. */
static uint8_t back[PPU_H][PPU_W];
static uint16_t obj[PPU_H][PPU_W];
static PpuM7Line line[PPU_H];
static uint8_t lit[PPU_H];

static void take_row(const PpuInput *in, const Regs *s, int row, uint8_t *out)
{
    (void)out;
    Regs t = *s;
    t.r[0x2C] &= 0xED;
    lit[row] = !(s->r[0] & 0x80);
    ppu_ref_row(in, &t, row, back[row]);
    memset(obj[row], 0, sizeof obj[row]);
    if (lit[row]) ppu_obj_line(in, s, row, obj[row]);
    memset(&line[row], 0, sizeof line[row]);
    if (lit[row] && (s->r[5] & 7) == 7) ppu_mode7_setup(s, row, &line[row]);
}

static uint16_t c565(const uint8_t *cgram, int i)
{
    unsigned c = le16(cgram + 2 * i);
    return (uint16_t)((c & 31) << 11 | (c >> 5 & 31) << 6 | (c >> 10 & 31));
}

static uint16_t sprite(const Snap *s, int row, int x)
{
    uint16_t o = row >= 0 && row < PPU_H && x >= 0 && x < PPU_W ? obj[row][x] : 0;
    return o & 0x400 ? c565(s->in.cgram, o & 0xFF) : RM_KEY;
}

static void take_kart(const Snap *s, int which)
{
    for (int y = 0; y < RM_KART; y++)
        for (int x = 0; x < RM_KART; x++)
            d.kart[which][y][x] = sprite(s, RM_KARTY + y, RM_KARTX + x);
}

static int32_t round_to(double v) { return (int32_t)floor(v + 0.5); }

static void take_start(Snap *s)
{
    for (int i = 0; i < 256; i++) d.colour[i] = c565(s->in.cgram, i);
    for (int i = 0; i < 16384; i++) {
        d.vram[i] = (uint16_t)(s->in.vram[2 * i + 1] << 8 | s->in.vram[2 * i]);
        d.surface[i] = s->wram[0x0B00 + s->in.vram[2 * i]];
    }
    for (int i = 0; i < 4096 + 1024; i++) d.sine[i] = (int16_t)round_to(16384 * sin(i * M_PI / 2048));
    if (s->heading) { fprintf(stderr, "the first snapshot's kart does not look north\n"); exit(2); }
    ppu_render_rows(&s->in, NULL, take_row);
    int px = (int16_t)s->m7[4], py = (int16_t)s->m7[5];
    d.start_x = (int16_t)px;
    d.start_y = (int16_t)py;
    for (int r = 0; r < RM_ROWS; r++) {
        const PpuM7Line *l = &line[RM_TOP + r];
        if (l->sel != 0xC0) { fprintf(stderr, "row %d: M7SEL $%02X\n", RM_TOP + r, l->sel); exit(2); }
        d.scale[r] = (int16_t)l->a;
        d.dist[r] = (py * 256 - (l->vy + 128 * l->c)) / 4;
    }
    for (int r = 0; r < RM_MAP; r++) {
        const PpuM7Line *l = &line[RM_MAPTOP + r];
        if (l->c) { fprintf(stderr, "the map's row %d is not level\n", r); exit(2); }
        d.map_vx[r] = l->vx;
        d.map_vy[r] = l->vy;
        d.map_a[r] = (int16_t)l->a;
        for (int x = 0; x < 256; x++) d.map[r][x] = d.colour[back[RM_MAPTOP + r][x]];
    }
    take_kart(s, 0);
    /* The sky: BG3 is 1024 pixels around, in four parts 32 rows apart, BG4
     * 512 and half as fast; here both turn with BG3. */
    for (int q = 0; q < 5; q++) {
        s->bg[4] = 0;
        s->bg[5] = (uint16_t)(7 + 32 * (q & 3));
        s->bg[6] = (uint16_t)(256 * q & 511);
        ppu_render_rows(&s->in, NULL, take_row);
        for (int r = 0; r < RM_SKY; r++)
            for (int x = 0; x < 256; x++) d.sky[r][256 * q + x] = lit[r] ? d.colour[back[r][x]] : 0;
    }
}

/* The map's kart: every sprite pixel there belongs to it in a time trial. */
static int nearest[RM_DIRS];

static void take_mini(const Snap *s)
{
    int dir = (s->heading + 2048) >> 12 & 15, off = abs((int16_t)(s->heading - dir * 4096));
    int x0 = 256, x1 = -1, y0 = 256, y1 = -1;
    if (off >= nearest[dir]) return;
    for (int r = RM_MAPTOP; r < RM_MAPTOP + RM_MAP; r++)
        for (int x = 0; x < 256; x++)
            if (obj[r][x] & 0x400) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (r < y0) y0 = r;
                y1 = r;
            }
    if (x1 < 0 || x1 - x0 >= RM_MINI || y1 - y0 >= RM_MINI) {
        printf("the map's kart at heading %04X: box %d-%d, %d-%d, not used\n", s->heading, x0, x1, y0, y1);
        return;
    }
    int r = 0;
    while (r < RM_MAP - 1 && d.map_vy[r] < s->y * 256) r++;
    nearest[dir] = off;
    d.mini_at[dir][0] = (int16_t)(x0 - (s->x * 256 - d.map_vx[r]) / d.map_a[r]);
    d.mini_at[dir][1] = (int16_t)(y0 - RM_MAPTOP - r);
    for (int y = 0; y < RM_MINI; y++)
        for (int x = 0; x < RM_MINI; x++) d.mini[dir][y][x] = sprite(s, y0 + y, x0 + x);
}

/* What a colour costs in units without a register and saves with one */
static double saved[65536];

static void weigh(void)
{
    for (int r = RM_TOP; r < RM_TOP + RM_ROWS; r++)
        for (int x = 0; x < 256;) {
            int e = x;
            uint16_t c = d.colour[back[r][x]];
            while (e < 256 && d.colour[back[r][e]] == c) e++;
            saved[c] += 3 * (e - x) - (e - x + 1) / 2;
            x = e;
        }
}

static void choose_registers(void)
{
    uint16_t reg[RM_REGS];
    double rest = 0;
    for (int i = 0; i < RM_REGS; i++) {
        int best = 0;
        for (int c = 0; c < 65536; c++) if (saved[c] > saved[best]) best = c;
        reg[i] = (uint16_t)best;
        d.reg[i] = (uint32_t)best << 16 | (uint32_t)best;
        saved[best] = 0;
    }
    for (int c = 0; c < 65536; c++) rest += saved[c];
    for (int i = 0; i < 256; i++) {
        d.unit[i] = 0xD00000u | d.colour[i];
        for (int k = 0; k < RM_REGS; k++)
            if (reg[k] == d.colour[i]) d.unit[i] = (0x3CC0u + (unsigned)k) << 8;      /* move.w Rn,(a6)+ */
    }
    printf("14 colours in registers; the others weigh %.0f units in all views together\n", rest);
}

static int texel(const RmData *m, int32_t u, int32_t v)
{
    int tx = u >> 8, ty = v >> 8, tile = 0;
    if (!((tx | ty) & ~1023)) tile = m->vram[(ty >> 3) * 128 + (tx >> 3)] & 0xFF;
    return m->vram[tile * 64 + (ty & 7) * 8 + (tx & 7)] >> 8;
}

static int pack(int argc, char **argv)
{
    const uint8_t *rom = load(argv[2], 0x80000);
    static Snap s;
    for (int i = 0; i < 256; i++) map[i] = (uint8_t)i;
    for (int i = 0; i < RM_DIRS; i++) nearest[i] = 2049;
    ppu_init();
    open_snap(&s, argv[4], rom);
    take_start(&s);
    open_snap(&s, argv[5], rom);
    ppu_render_rows(&s.in, NULL, take_row);
    take_kart(&s, 1);
    int n = argc - 6, poses = 0, differ = 0, dirs = 0;
    double worst = 0;
    for (int i = 0; i < n; i++) {
        open_snap(&s, argv[6 + i], rom);
        ppu_render_rows(&s.in, NULL, take_row);
        take_mini(&s);
        weigh();
        for (int r = RM_TOP; r < RM_TOP + RM_ROWS; r++) {
            const PpuM7Line *l = &line[r];
            double sc = hypot(l->a, l->c) / d.scale[r - RM_TOP] - 1;
            if (fabs(sc) > worst) worst = fabs(sc);
        }
        if (poses * n > i * RM_POSES || poses == RM_POSES) continue;
        for (int r = 0; r < RM_ROWS; r++) {
            const PpuM7Line *l = &line[RM_TOP + r];
            d.pose[poses][r] = (RmRow){l->vx, l->vy, l->a, l->c};
            for (int x = 0; x < 256; x++)
                differ += d.colour[texel(&d, l->vx + x * l->a, l->vy + x * l->c)] != d.colour[back[RM_TOP + r][x]];
        }
        poses++;
    }
    for (int i = 0; i < RM_DIRS; i++) dirs += nearest[i] < 2049;
    choose_registers();
    printf("%d snapshots, %d cameras for the check (%d pixels not as in their snapshot), "
           "the map's kart from %d sides, row scale within %.1f%%\n", n, poses, differ, dirs, 100 * worst);
    if (poses != RM_POSES || dirs != RM_DIRS || differ) return 1;
    d.magic = RM_MAGIC;
    d.size = sizeof d;
    swap_all();
    FILE *f = fopen(argv[3], "wb");
    if (!f || fwrite(&d, sizeof d, 1, f) != 1 || fclose(f)) { perror(argv[3]); return 2; }
    return 0;
}

static int check(int argc, char **argv)
{
    memcpy(&d, load(argv[2], sizeof d), sizeof d);
    swap_all();
    long bad = 0, moved = 0, outside = 0, pixels = 0;
    for (int i = 3; i < argc; i++) {
        RmShot *t = (RmShot *)load(argv[i], sizeof *t);
        long wrong = 0;
        SWAP32(t->row);
        SWAP16(t->page);
        if (i - 3 < RM_POSES) moved += memcmp(t->row, d.pose[i - 3], sizeof t->row) != 0;
        for (int r = 0; r < RM_ROWS; r++)
            for (int x = 0; x < 256; x++) {
                int32_t u = t->row[r].vx + x * t->row[r].a, v = t->row[r].vy + x * t->row[r].c;
                pixels++;
                outside += ((u | v) & ~0x3FFFF) != 0;
                if (t->page[RM_FIRST + RM_TOP + r][x] == d.colour[texel(&d, u, v)]) continue;
                if (!wrong++) printf("%s: first wrong pixel in row %d, x %d: %04X, not %04X\n", argv[i], RM_TOP + r, x,
                                     t->page[RM_FIRST + RM_TOP + r][x], d.colour[texel(&d, u, v)]);
            }
        bad += wrong;
        free(t);
    }
    printf("%d pictures, %ld track pixels (%ld outside the map): %ld wrong, %ld cameras not the snapshots'\n",
           argc - 3, pixels, outside, bad, moved);
    return bad || moved || argc - 3 <= RM_POSES;
}

int main(int argc, char **argv)
{
    if (argc > 6 && !strcmp(argv[1], "pack")) return pack(argc, argv);
    if (argc > 3 && !strcmp(argv[1], "check")) return check(argc, argv);
    fprintf(stderr, "usage: %s pack rom.sfc OUT.BIN START.BIN TURN.BIN F*.BIN | check OUT.BIN SHOT*.BIN\n", argv[0]);
    return 2;
}
