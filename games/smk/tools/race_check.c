/* src/smkx_race.c, the race in true colour, against the reference renderer.
 *
 *   build/race_check [-v] [-r SEED] rom.sfc F*.BIN
 *
 * The snapshots (SNAP.BIN format, src/snes_ppu.h) come from
 * tools/ref65816.c. They are played in order as if they were the game's
 * frames: what differs from the one before is marked as written. A picture
 * is finished only after the next frame's inputs have replaced its own, as
 * in the game, and then compared pixel for pixel with ppu_ref_row and the
 * colours of its own frame. The DSP is emulated at the level of its commands
 * (falcon/dsp/racetc.asm), and so are the few 68030 instructions that the
 * renderer and the DSP write; an unknown one ends the program.
 *
 * -r: other sprites in every frame, at random: too many in a row for the
 * SNES, or only a few, of all sizes and priorities, over the edges. (In the
 * sky only those of priority 2, as the renderer takes no others.)
 *
 *   build/race_check -f rom.sfc F*.BIN
 *
 * -f: the pictures in the snapshots of a Falcon run (SMKX_RACE, SMKX_SNAP_EVERY),
 * which the runtime writes behind the inputs, against the same reference.
 *
 * Also counts what a picture costs: units from the DSP, instructions and
 * pixels of the lists. Host tool; nothing here runs on the Falcon. */
#define RACE_HOST
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t rt_vram[65536] __attribute__((aligned(4)));
static uint8_t rt_vram_dirty[128], rt_vram_blocks[2048];
static uint8_t smkx_m7_stale;
static const uint8_t race_image[1], race_ext[1];
#define race_image_end race_image
#define race_ext_end race_ext
static uint32_t prof_now(void) { static uint32_t t; return t++; }
static void rt_dsp_boot(const uint8_t *image, uint32_t bytes) { (void)image; (void)bytes; }
static void race_flush(void) {}
static void race_clock(int fast) { (void)fast; }
static void race_show(const uint16_t *p) { (void)p; }
static void race_record(uint16_t *buf, uint32_t bytes);
static uint8_t *race_recorded(void);
static uint16_t *race_run(const uint16_t *code, const uint32_t *regs);
static void dsp_put(uint32_t w);
static uint32_t dsp_get(void);
static int dsp_answers;
#define HP_FULL 0
#define HP_ANSWER dsp_answers
#define HP_PUT(w) dsp_put(w)
#define HP_PUT16(w) dsp_put(0x550000u | (w))
#define HP_GET() dsp_get()
static uint8_t origin[4];
#define ADDRESS(p) ((uint32_t)(0x40000000 + (intptr_t)(p) - (intptr_t)origin))
#define POINTER(a) ((void *)(origin + ((intptr_t)(a) - 0x40000000)))
#include "../src/snes_ppu.h"
static void walks_agree(const PpuInput *in);
#define WALKS_AGREE(in) walks_agree(in)

#include "../src/smkx_race.c"
#include "palette.h"

/* ---- The DSP: racetc.asm's commands ------------------------------------------ */

static uint32_t dsp_vram[16384], dsp_unit[256], dsp_skip, dsp_answer;
static uint32_t in_words[70000], n_in;
static uint16_t *rec, *rec_end;
static long units_all, pictures;

static void fail(const char *what, uint32_t v) { fprintf(stderr, "race_check: %s %X\n", what, v); exit(2); }

static void send(uint32_t w)
{
    if (rec == rec_end) fail("the code is larger than its buffer", 0);
    *rec++ = (uint16_t)(w >> 8);
}

static uint8_t texel_of(uint32_t w) { return (uint8_t)(dsp_vram[w] >> 8); }

#define SIGNED24(w) ((int32_t)((uint32_t)(w) << 8) >> 8)

static void send_row(const uint8_t *lb)
{
    uint32_t last = NO_PIXEL << 8;
    int alone = 0;                                     /* the last pixel's colour has no register, nor a partner */
    for (int x = 0; x < 256; x++) {
        uint32_t w = dsp_unit[lb[x]];
        if (alone && (w >> 16) == 0xD0) { rec[-3] = 0x2CFC; rec[-1] = (uint16_t)w; alone = 0; continue; }
        alone = (w >> 16) == 0xD0;
        if (w == last) { rec--; send(w - 0x100000); last = 0; continue; }
        last = w;
        if ((w >> 16) == 0xD0) { send(0x3CFC00); send((w & 0xFFFF) << 8); send(0x4E7100); last = 0; }
        else send(w);
    }
    if (dsp_skip) { send(0x4DEE00); send(dsp_skip); }
}

static void dsp_picture(const uint32_t *r)
{
    uint16_t *start = rec;
    uint32_t pattern = 0;
    uint8_t lb[256];
    send(0);
    for (;;) {
        uint32_t n = *r++;
        if (n & 0x800000) break;
        if (!n) { send(0x2C7C00); send(*r++); send(*r++); continue; }
        if (n == BLOCK) {
            int rows = (int)r[0], h = SIGNED24(r[1]) >> 13, v = SIGNED24(r[2]) >> 13, y = SIGNED24(r[3]) >> 13;
            int cx = SIGNED24(r[4]) * 4, cy = SIGNED24(r[5]) * 4;
            for (r += 6; rows--; y++, r += 4) {
                int a = (int16_t)r[0], b = (int16_t)r[1], c = (int16_t)r[2], d = (int16_t)r[3];
                int u = ((a * h) & ~63) + ((b * v) & ~63) + ((b * y) & ~63) + cx;
                int w = ((c * h) & ~63) + ((d * v) & ~63) + ((d * y) & ~63) + cy;
                for (int x = 0; x < 256; x++, u += a, w += c) {
                    int tu = u >> 8, tv = w >> 8, tile = 0;
                    if (!((tu | tv) & ~1023)) tile = (int)(dsp_vram[(tv >> 3) * 128 + (tu >> 3)] & 0xFF);
                    lb[x] = texel_of((uint32_t)(tile * 64 + (tv & 7) * 8 + (tu & 7)));
                }
                send_row(lb);
            }
            continue;
        }
        if (n == 0x100) { for (int i = 0; i < 256; i++) send(pattern = (pattern + PATTERN) & 0xFFFFFF); continue; }
        int x = 0;
        while (n--) {
            uint32_t kind = *r++, count = *r++;
            int32_t u = 0, v = 0, du = 0, dv = 0;
            if (kind != M7_FILL) { u = SIGNED24(r[0]); v = SIGNED24(r[1]); du = SIGNED24(r[2]); dv = SIGNED24(r[3]); r += 4; }
            for (; count--; u += du, v += dv) {
                if (x > 255) fail("a row is too long, kind", kind);
                if (kind == M7_FILL) { lb[x++] = 0; continue; }
                int tu = u >> 8, tv = v >> 8, tile = 0;
                if (kind == M7_INSIDE) {
                    if ((tu | tv) & ~1023) fail("INSIDE leaves the course", (uint32_t)u);
                    tile = (int)(dsp_vram[(tv >> 3) * 128 + (tu >> 3)] & 0xFF);
                }
                lb[x++] = texel_of((uint32_t)(tile * 64 + (tv & 7) * 8 + (tu & 7)));
            }
        }
        if (x != 256) fail("a row has not 256 pixels but", (uint32_t)x);
        send_row(lb);
    }
    send(0x4E7500);
    dsp_answer = (uint32_t)(rec - start);
    units_all += dsp_answer;
    pictures++;
    for (int i = 0; i < FLUSH; i++) send(0x4E7100);
    dsp_answers = 1;
}

static void dsp_put(uint32_t w)
{
    static uint32_t want;
    w &= 0xFFFFFF;
    if (n_in >= sizeof in_words / sizeof *in_words) fail("too many words for command", in_words[0]);
    in_words[n_in++] = w;
    switch (in_words[0]) {
    case 4: dsp_answer = 0x524D4B; dsp_answers = 1; n_in = 0; break;
    case 5:
        if (n_in < 3) return;
        want = in_words[2] + 3;
        if (n_in < want) return;
        for (uint32_t i = 3; i < want; i++) dsp_vram[in_words[1] + i - 3] = in_words[i];
        n_in = 0;
        break;
    case 6:
        if (n_in < 4) return;
        want = in_words[3] + 4;
        if (n_in < want) return;
        for (uint32_t i = 4; i < want; i++) {
            uint32_t at = in_words[2] + i - 4;
            if (in_words[1] != 2) fail("LOAD into space", in_words[1]);
            if (at < 256) dsp_unit[at] = in_words[i];
            else if (at == DSP_SKIP) dsp_skip = in_words[i];
            else fail("LOAD to", at);
        }
        n_in = 0;
        break;
    case 13: n_in = 0; break;
    case 14:
        if (n_in < 2 || n_in < in_words[1] + 2) return;
        if (in_words[1] > DSP_ROWS_MAX) fail("too many words for the rows", in_words[1]);
        dsp_picture(in_words + 2);
        n_in = 0;
        break;
    default: fail("unknown command", w);
    }
}

static uint32_t dsp_get(void) { dsp_answers = 0; return dsp_answer; }
static void race_record(uint16_t *buf, uint32_t bytes) { rec = buf; rec_end = buf + bytes / 2; }
static uint8_t *race_recorded(void) { return (uint8_t *)rec; }

/* ---- The 68030: what the renderer and the DSP write ------------------------------ */

static long ops, stores;

static uint16_t *a6;
static const uint16_t *a5;

static uint16_t *race_run(const uint16_t *c, const uint32_t *regs)
{
    uint32_t r[14];
    const uint16_t *back[8];
    int depth = 0;
    memcpy(r, regs, sizeof r);
#define L(p) ((uint32_t)(p)[0] << 16 | (p)[1])
#define OUT(v) do { if (a6 < page_memory || a6 >= page_memory + sizeof page_memory / 2) fail("a pixel outside the pages", 0); \
                    *a6++ = (uint16_t)(v); stores++; } while (0)
    for (;;) {
        uint16_t op = *c++;
        ops++;
        if (op >= 0x3CC0 && op < 0x3CCE) OUT(r[op - 0x3CC0]);
        else if (op >= 0x2CC0 && op < 0x2CCE) { OUT(r[op - 0x2CC0] >> 16); OUT(r[op - 0x2CC0]); }
        else if (op == 0x3CFC) OUT(*c++);
        else if (op == 0x2CFC) { OUT(c[0]); OUT(c[1]); c += 2; }
        else if (op == 0x3CF9) { OUT(*(uint32_t *)POINTER(L(c)) >> 16); c += 2; }
        else if (op == 0x2CF9) { uint32_t v = *(uint32_t *)POINTER(L(c)); OUT(v >> 16); OUT(v); c += 2; }
        else if (op == 0x4E71) {}
        else if (op == 0x3CDD) OUT(*a5++);
        else if (op == 0x2CDD) { OUT(a5[0]); OUT(a5[1]); a5 += 2; }
        else if (op == 0x4BED) a5 += (int16_t)*c++ / 2;
        else if ((op & 0xF1FF) == 0x508E) a6 += (op >> 9 & 7 ? op >> 9 & 7 : 8) / 2;
        else if (op == 0x4DEE) a6 += (int16_t)*c++ / 2;
        else if (op == 0x2C7C) { a6 = POINTER(L(c)); c += 2; }
        else if (op == 0x4EB9) { if (depth == 8) fail("calls too deep", 0); back[depth++] = c + 2; c = POINTER(L(c)); }
        else if (op == 0x4E75) { if (!depth) return a6; c = back[--depth]; }
        else if (op == 0x4CF9) {
            uint32_t mask = c[0];
            const uint32_t *from = POINTER(L(c + 1));
            for (int i = 0; i < 14; i++) if (mask >> i & 1) r[i] = *from++;
            c += 3;
        }
        else if (op == 0x23FC) { *(uint32_t *)POINTER(L(c + 2)) = L(c); c += 4; }
        else fail("unknown instruction", op);
    }
}

static void race_restore(const Spot *s, int n, int32_t from)
{
    static const uint32_t none[14];
    for (; n--; s++) {
        const uint16_t *c = POINTER(s->code);
        if (!(c[-1] & 0x7FFF)) fail("a sprite on the map that cannot restore it", s->code);
        a6 = POINTER(s->at);
        a5 = POINTER(s->at + (uint32_t)from);
        race_run(c + (c[-1] & 0x7FFF), none);
    }
}

/* ---- The two ways to read a frame ------------------------------------------------ */

static long short_walks;

/* walk_known has read the frame: does walk_rows find the same? */
static void walks_agree(const PpuInput *in)
{
    static Part quick[PARTS];
    int quick_two = two;
    memcpy(quick, part, sizeof quick);
    short_walks++;
    if (!walk_rows(in) || two != quick_two) fail("the short walk takes a frame that is none, players' views", (uint32_t)two);
    for (int i = 0; i < PARTS; i++) {
        const Part *a = &quick[i], *b = &part[i];
        static const uint8_t used[] = {0, 1, 7, 8, 9, 10, 11, 12, 0x1A};
        if (i == P_LOW_SKY && !two) continue;
        if (a->kind != b->kind) fail("the walks differ in a kind, part", (uint32_t)i);
        if (a->kind == BLANK) continue;
        if (a->oam != b->oam) fail("the walks differ in the OAM, part", (uint32_t)i);
        for (int k = 0; k < (int)sizeof used; k++) if (a->r[used[k]] != b->r[used[k]]) fail("the walks differ in register", used[k]);
        for (int k = 2; k < 8; k++) if (a->kind == SKY && a->bgofs[k] != b->bgofs[k]) fail("the walks differ in a scroll, part", (uint32_t)i);
        if (a->kind != PLANE) continue;
        if (a->x0 != b->x0 || a->y0 != b->y0 || a->m7ofs[0] != b->m7ofs[0] || a->m7ofs[1] != b->m7ofs[1])
            fail("the walks differ in the plane, part", (uint32_t)i);
        int row = i == P_TRACK ? SKY_END : two ? LOW_SKY_END : LOW, end = i == P_TRACK ? TRACK_END : LOW_END;
        for (int n = 0; row + n < end; n++)
            for (int k = 0; k < 4; k++)
                if ((int16_t)(a->m[k][n * 2 + 1] << 8 | a->m[k][n * 2]) != mat[row + n][k]) fail("the walks differ in the matrix, row", (uint32_t)(row + n));
    }
    memcpy(part, quick, sizeof quick);
}

/* ---- Frames ------------------------------------------------------------------------ */

typedef struct {
    uint8_t *file;
    const uint8_t *page;                   /* the Falcon's picture, or 0 */
    const uint8_t *wram;
    PpuInput in;
    PpuBus bus;
    uint16_t bgofs[8], m7[6], m7ofs[2];
    PpuWrite log[256];
    PpuOamSeg seg[PPU_OAMSEG_MAX];
} Snap;

static const uint8_t *rom;
static uint8_t identity[256];
static uint32_t hist[256];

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

static void open_snap(Snap *s, const char *path)
{
    long size;
    free(s->file);
    s->file = load(path, &size);
    if (memcmp(s->file, "SMKXSNAP", 8) || be32(s->file + 8) != PPU_SNAP_VERSION) fail("not a snapshot", 0);
    const uint8_t *p = s->file + 12;
    PpuInput *in = &s->in;
    memset(in, 0, sizeof *in);
    in->vram = p; p += 65536;
    in->cgram = p; p += 512;
    in->oam = p; p += PPU_OAM_BYTES;
    in->io = p; p += 0x6000;
    for (int i = 0; i < 8; i++, p += 2) s->bgofs[i] = (uint16_t)be16(p);
    for (int i = 0; i < 6; i++, p += 2) s->m7[i] = (uint16_t)be16(p);
    for (int i = 0; i < 2; i++, p += 2) s->m7ofs[i] = (uint16_t)be16(p);
    in->nlog = (int)be32(p); p += 4;
    for (int i = 0; i < 256; i++, p += 6) s->log[i] = (PpuWrite){(uint16_t)be16(p), (uint16_t)be16(p + 2), p[4], 0};
    s->wram = p; p += 131072;
    s->bus = (PpuBus){s->wram, p, rom};
    p += 2048 + 28672 + 2 * PAL_SNAP_BYTES;
    in->noamseg = (int)be32(p); p += 4;
    for (int i = 0; i < PPU_OAMSEG_MAX; i++, p += 4 + PPU_OAM_BYTES) {
        s->seg[i].line = (uint16_t)be16(p);
        memcpy(s->seg[i].oam, p + 4, PPU_OAM_BYTES);
    }
    s->page = p + 8 + RACE_PITCH * PPU_H * 2 <= s->file + size && !memcmp(p, "SMKXRACE", 8) ? p + 8 : 0;
    in->bgofs = s->bgofs; in->m7 = s->m7; in->m7ofs = s->m7ofs;
    in->abus = ppu_abus_hirom; in->aptr = ppu_aptr_hirom; in->ctx = &s->bus;
    in->log = s->log; in->oamseg = s->seg;
    in->map = identity; in->hist = hist;
}

static uint32_t seed;
static unsigned any(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; }

static void random_sprites(Snap *s)
{
    int crowd = any(3) ? 0 : 1 + (int)any(12);         /* rows on which they crowd */
    int few = crowd || any(2) ? 128 : 1 + (int)any(5);  /* or only so many: each at an edge now and then, alone in its rows */
    int low = 24 + (int)any(180);
    for (int k = 0; k < s->in.noamseg; k++) {
        uint8_t *o = s->seg[k].oam;
        for (int i = 0; i < 128; i++) {
            int prio = any(4) ? 2 : (int)any(4), y = crowd ? low + (int)any((unsigned)crowd * 4) : (int)any(256);
            if (i >= few) y = 240;
            else if (few < 128 && any(2)) y = (any(2) ? 91 : 203) + (int)any(17);
            int sky = y < 24 || y > 232 || (y > 90 && y < 136);
            o[i * 4] = (uint8_t)any(256);
            o[i * 4 + 1] = (uint8_t)y;
            o[i * 4 + 3] = (uint8_t)((o[i * 4 + 3] & 0x0F) | (sky ? 2 : prio) << 4 | (int)any(4) << 6);
        }
        for (int i = 0; i < 32; i++) o[512 + i] = (uint8_t)(any(256) & any(256));
    }
}

/* Other words in the course, in most frames: a few, or as many as a frame of the course select loads (and more, which is
 * another course); the next frame has its own again */
static void random_course(Snap *s)
{
    uint8_t *v = s->file + (s->in.vram - s->file);
    if (!any(4)) return;
    int n = any(2) ? 1 + (int)any(12) : 1 + (int)any(1200), kinds = 1 + (int)any(3);       /* texels, characters, both */
    for (int run = 0, w = 0; n--; w++, run--) {
        if (run <= 0) { w = (int)any(16384); run = 1 + (int)any(200); }
        if (kinds & 1) v[(w & 16383) * 2 + 1] = (uint8_t)any(256);
        if (kinds & 2) v[(w & 16383) * 2] = (uint8_t)any(256);
    }
}

static uint8_t shown[PPU_H][PPU_W], lit[PPU_H], bright_of[PPU_H];

static void ref_row(const PpuInput *in, const Regs *s, int row, uint8_t *out)
{
    (void)out;
    lit[row] = !(s->r[0] & 0x80);
    bright_of[row] = s->r[0] & 15;
    ppu_ref_row(in, s, row, shown[row]);
}

static long wrong_pixels, wrong_pictures;
static int falcon;

static void compare(const Snap *s, const char *name)
{
    static uint8_t out[PPU_W * PPU_H];
    long wrong = 0;
    ppu_render_rows(&s->in, out, ref_row);
    static uint16_t theirs[RACE_PITCH * PPU_H];
    const uint16_t *p = smkx_race_page();
    if (falcon) {
        for (int i = 0; i < RACE_PITCH * PPU_H; i++) theirs[i] = (uint16_t)be16(s->page + i * 2);
        p = theirs;
    }
    for (int y = 0; y < PPU_H; y++)
        for (int x = 0; x < PPU_W; x++) {
            uint16_t want = lit[y] ? c565(s->in.cgram + shown[y][x] * 2, bright_of[y]) : 0, is = p[y * RACE_PITCH + x];
            if (is == want) continue;
            if (!wrong++) printf("%s: first wrong pixel in row %d, x %d: %04X, not %04X (index %02X)\n", name, y, x, is, want, shown[y][x]);
        }
    if (wrong) { wrong_pictures++; printf("%s: %ld pixels wrong\n", name, wrong); }
    wrong_pixels += wrong;
}

int main(int argc, char **argv)
{
    int verbose = argc > 1 && !strcmp(argv[1], "-v");
    argc -= verbose; argv += verbose;
    falcon = argc > 1 && !strcmp(argv[1], "-f");
    argc -= falcon; argv += falcon;
    int random = argc > 2 && !strcmp(argv[1], "-r");
    int course = argc > 2 && !strcmp(argv[1], "-c");
    if (random || course) { seed = (uint32_t)atol(argv[2]); argc -= 2; argv += 2; }
    if (argc < 3) { fprintf(stderr, "usage: race_check [-v] [-f | -r SEED | -c SEED] rom.sfc F*.BIN\n"); return 2; }
    long size, frames = 0, taken = 0;
    rom = load(argv[1], &size);
    for (int i = 0; i < 256; i++) identity[i] = (uint8_t)i;
    static Snap a, b;
    Snap *now = &a, *before = &b;
    const char *drawn = 0;
    if (falcon) {
        for (int i = 2; i < argc; i++) {
            open_snap(now, argv[i]);
            frames++;
            if (!now->page) continue;
            compare(now, argv[i]);
            taken++;
        }
        printf("%ld snapshots, %ld with a picture in true colour: %ld pictures wrong, %ld pixels\n", frames, taken, wrong_pictures,
               wrong_pixels);
        return wrong_pixels != 0 || !taken;
    }
    for (int i = 2; i <= argc; i++) {
        if (i < argc) {
            open_snap(now, argv[i]);
            if (random) random_sprites(now);
            if (course) random_course(now);
            for (int p = 0; p < 128; p++)
                if (memcmp(rt_vram + p * 512, now->in.vram + p * 512, 512)) {
                    rt_vram_dirty[p] = 1;
                    for (int k = 0; k < 16; k++)
                        rt_vram_blocks[p * 16 + k] |= memcmp(rt_vram + p * 512 + k * 32, now->in.vram + p * 512 + k * 32, 32) != 0;
                }
            memcpy(rt_vram, now->in.vram, sizeof rt_vram);
        }
        if (drawn && smkx_race_poll()) { compare(before, drawn); taken++; }
        drawn = 0;
        if (i == argc) break;
        int race = now->wram[0x36] == 2 || now->wram[0x36] == 0x0E;
        int r = smkx_race_render(&now->in, 0);
        frames += race;
        if (r >= 0 && busy && !obj.stop) drawn = argv[i];
        else if (verbose && race) printf("%s: not drawn\n", argv[i]);
        else if (verbose && !race) printf("%s: no race, answer %d\n", argv[i], r);
        Snap *t = now; now = before; before = t;
    }
    printf("%ld race frames, %ld drawn: %ld pictures wrong, %ld pixels; %u refused, %u lost, %u maps made\n", frames, taken,
           wrong_pictures, wrong_pixels, smkx_race_stat[RACE_REFUSED], smkx_race_stat[RACE_LOST], smkx_race_stat[RACE_MAPS]);
    printf("%ld frames recognised, %u read row by row\n", short_walks, (unsigned)smkx_race_stat[RACE_WALKS]);
    if (taken) printf("a picture: %.0f units from the DSP; %.0f instructions, %.0f pixels in all\n",
                      (double)units_all / (double)pictures, (double)ops / (double)taken, (double)stores / (double)taken);
    return wrong_pixels != 0 || !taken;
}
