/* The race in true colour (SMKX_RACE, analysis/race-true-colour.md, "In the
 * game"): the DSP writes the 68030 code that draws the track, and the 68030
 * draws the rest with code of its own making.
 *
 * All race frames have one geometry (analysis/race-census.md): rows 0-22
 * BG2-BG4 in mode 0 (the sky and the lap line), 23-106 the track in mode 7,
 * 107-113 blank; from 114 on the course's map in mode 7 (one player) or the
 * same two again (two players); 219-223 blank. walk() reads a frame's
 * registers row by row and takes only frames of this kind; all others go to
 * the four-plane renderer (smkx_video.c).
 *
 * A picture: at the frame's start its colours and what the game wrote into
 * the VRAM are brought up to date, the track's rows go to the DSP
 * (falcon/dsp/racetc.asm), and while that writes the code, the 68030 draws
 * the sky, puts the map's background back where sprites were, and makes a
 * list of the sprites. Then the game goes on. Once the code has come in (at
 * a VBL, or at the next frame), it runs, then the list, and the picture goes
 * up. The list needs nothing the game may change meanwhile.
 *
 * Sprites and the sky are 68030 code, too: a sprite's opaque pixels, or a
 * column of a layer's cells, as move.w Rn,(a6)+ and move.l Rn,(a6)+, the
 * colours in registers. So a new colour (a star, a kart's wheels: nearly
 * every frame) costs nothing, and one version serves all palettes. Made when
 * first needed, forgotten when the game writes the characters.
 *
 * RACE_HOST: tools/race_check.c runs this file on the host, with the DSP and the
 * few instructions emulated, against the reference renderer.
 * Freestanding (m68k-atari-mintelf-gcc -ffreestanding). */
#include "smkx_race.h"
#include "ppu_internal.h"
#include "m7_plan.h"

#ifndef RACE_HOST
#include "smkx_prof.h"
extern uint8_t rt_vram[];
extern uint8_t rt_vram_dirty[128], rt_vram_blocks[2048];       /* written 256-word pages, and 16-word blocks */
extern void rt_dsp_boot(const uint8_t *image, uint32_t bytes);
extern const uint8_t race_image[], race_image_end[], race_ext[], race_ext_end[];
extern uint16_t *race_run(const uint16_t *code, const uint32_t *regs);    /* falcon/smkx_race.s */
extern void race_flush(void);
extern void race_record(uint16_t *buf, uint32_t bytes);
extern uint8_t *race_recorded(void);
extern void race_clock(int fast);
extern void race_show(const uint16_t *pixel00);
#define HP_STATUS (*(volatile uint8_t *)0xFFFFA202)
#define HP_DATA (*(volatile uint32_t *)0xFFFFA204)
#define HP_FULL (!(HP_STATUS & 2))
#define HP_ANSWER (HP_STATUS & 1)
#define HP_PUT(w) (HP_DATA = (w))
#define HP_PUT16(w) (*(volatile uint16_t *)0xFFFFA206 = (uint16_t)(w))   /* (bits 23-16: whatever was there) */
#define HP_GET() HP_DATA
extern uint8_t smkx_m7_stale;                          /* the other renderer's program is not in the DSP */
#define ADDRESS(p) ((uint32_t)(p))
#define POINTER(a) ((void *)(a))
#define WALKS_AGREE(in) ((void)0)
#endif

uint32_t smkx_race_stat[RACE_STATS];
#define COUNT(what) (smkx_race_stat[what]++)
#define SINCE(what, t) (smkx_race_stat[what] += prof_now() - (t))

/* ---- The frame's rows ----------------------------------------------------- */

enum { SKY_END = 23, TRACK_END = 107, LOW = 114, LOW_SKY_END = 135, LOW_END = 219 };
enum { NOTHING, BLANK, SKY, PLANE };
enum { P_SKY, P_TRACK, P_BLANK, P_LOW_SKY, P_LOW, P_LAST, PARTS };

typedef struct {
    uint8_t kind, r[0x30];                 /* $2100-$212F */
    uint16_t bgofs[8], m7ofs[2];
    int16_t x0, y0;
    const uint8_t *oam;
    const uint8_t *m[4];                   /* a plane's A, B, C, D: 16 bits a row, low byte first */
} Part;

static const uint8_t part_end[PARTS] = {SKY_END, TRACK_END, LOW, LOW_SKY_END, LOW_END, PPU_H};
static Part part[PARTS];
static int two;                            /* players' views */
static int16_t mat[PPU_H][4];              /* mode 7 rows: A, B, C, D */
static PpuM7Line line7[PPU_H];

static int kind_of(const Regs *s)
{
    int mode = s->r[5], tm = s->r[0x2C] & 0x1F;
    if (s->r[0] & 0x80) return BLANK;
    if ((mode & 7) == 7) return tm == 0x11 && !ppu_win_layers(s) ? PLANE : NOTHING;
    if (!(mode & 0xF7)) return tm == 0x1E && !ppu_win_layers(s) ? SKY : NOTHING;
    return NOTHING;
}

static int same_part(const Part *p, const Regs *s)
{
    if (kind_of(s) != p->kind) return 0;
    if (p->kind == BLANK) return 1;
    if (s->r[0] != p->r[0] || s->r[1] != p->r[1] || s->oam != p->oam) return 0;
    if (p->kind == PLANE)
        return s->r[0x1A] == p->r[0x1A] && s->m7ofs[0] == p->m7ofs[0] && s->m7ofs[1] == p->m7ofs[1] &&
               s->m7[4] == p->x0 && s->m7[5] == p->y0;
    for (int i = 0x08; i <= 0x0C; i++) if (s->r[i] != p->r[i]) return 0;
    for (int i = 2; i < 8; i++) if (s->bgofs[i] != p->bgofs[i]) return 0;
    return 1;
}

static int at_part, at_row;

/* The next n rows have the registers s (but for the matrix) */
static int rows_are(const Regs *s, int n, int fresh)
{
    while (n > 0) {
        Part *p = &part[at_part];
        int first = at_part ? part_end[at_part - 1] : 0;
        if (at_part == P_LOW && !two) first = LOW;
        if (at_row == first) {
            int k = kind_of(s);
            if (at_part == P_LOW_SKY) {
                two = k == SKY;
                if (!two) { at_part = P_LOW; continue; }
            }
            if (k != (at_part == P_BLANK || at_part == P_LAST ? BLANK : at_part == P_SKY || at_part == P_LOW_SKY ? SKY : PLANE))
                return 0;
            p->kind = (uint8_t)k;
            for (int i = 0; i < 0x30; i++) p->r[i] = s->r[i];
            for (int i = 0; i < 8; i++) p->bgofs[i] = s->bgofs[i];
            p->m7ofs[0] = s->m7ofs[0];
            p->m7ofs[1] = s->m7ofs[1];
            p->x0 = s->m7[4];
            p->y0 = s->m7[5];
            p->oam = s->oam;
        } else if (fresh && !same_part(p, s)) {
            return 0;
        }
        int take = part_end[at_part] - at_row;
        if (take > n) take = n;
        n -= take;
        at_row += take;
        if (at_row == part_end[at_part]) at_part++;
    }
    return 1;
}

/* Lines from `line` on in which only repeating matrix channels run, as
 * ppu_dsp.c's fast_len */
static const uint8_t *from[4];
static int8_t from_ch[4];

static int run_length(const PpuInput *in, PpuFrame *F, int line)
{
    int n = PPU_H + 1 - line;
    if (F->logi < in->nlog && in->log[F->logi].line - line < n) n = in->log[F->logi].line - line;
    if (F->segi < in->noamseg && in->oamseg[F->segi].line - line < n) n = in->oamseg[F->segi].line - line;
    for (int i = 0; i < 4; i++) from_ch[i] = -1;
    for (int ch = 0; ch < 8 && n > 0; ch++) {
        const Hdma *c = &F->h[ch];
        if (!c->active) continue;
        if (c->count - 1 < n) n = c->count - 1;
        if (!c->dotransfer) continue;
        if (!c->repeat || c->m7i < 0 || c->m7i > 3 || c->n != 2 || from_ch[c->m7i] >= 0) return 0;
        uint32_t len = c->ind ? c->ilen : c->tlen, a = c->ind ? c->indirect : c->table;
        if (!len) return 0;
        int t = (int)((len - 1) / 2), u = (int)((0xFFFF - (a & 0xFFFF)) / 2);
        if (t < n) n = t;
        if (u < n) n = u;
        from_ch[c->m7i] = (int8_t)ch;
        from[c->m7i] = c->ind ? c->ip : c->tp;
    }
    return n > 0 ? n : 0;
}

static void run_take(PpuFrame *F, int line, int n)
{
    Regs *s = &F->s;
    int last = -1;
    for (int i = 0; i < 4; i++) {
        int16_t *m = &mat[line - 1][i];
        if (from_ch[i] < 0) {
            for (int k = n; k--; m += 4) *m = s->m7[i];
            continue;
        }
        const uint8_t *q = from[i];
        for (int k = n; k--; m += 4, q += 2) *m = (int16_t)(q[1] << 8 | q[0]);
        Hdma *c = &F->h[from_ch[i]];
        uint32_t b = 2u * (uint32_t)n;
        s->m7[i] = m[-4];
        s->r[c->breg] = q[-1];
        if (from_ch[i] > last) { last = from_ch[i]; s->m7old = q[-1]; }
        if (c->ind) { c->ip += b; c->ilen -= b; c->indirect += b; }
        else { c->tp += b; c->tlen -= b; c->table += b; }
    }
    for (int ch = 0; ch < 8; ch++) if (F->h[ch].active) F->h[ch].count = (uint8_t)(F->h[ch].count - n);
}

static int same_layers(const Part *a, const Part *b)
{
    for (int i = 0x08; i <= 0x0C; i++) if (a->r[i] != b->r[i]) return 0;
    return 1;
}

/* The race sets up every frame alike: the same HDMA channels and tables, the
 * same writes at the same lines, only other scroll values and matrices. known
 * is what frames that were read row by row had in common with them. A frame
 * with the same has the same parts, and only the values are read. Two, as
 * there are two shapes on courses with animated characters: with the writes
 * that load them and without. */
#define LOG_MAX 256
enum { BOUND, FREE, SCROLL, CENTRE };      /* a register: must be the same; does not matter; $210D-$2114; $211B-$2120 */
static const uint8_t bound[] = {0x00, 0x01, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x1A, 0x23, 0x24, 0x25,
                                0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F};
#define NBOUND ((int)sizeof bound)
typedef struct {
    int ok, two, nlog, nseg;
    uint8_t channels, start[NBOUND], dma[8][4], table[2][9];
    uint8_t what[LOG_MAX], value[LOG_MAX];
    uint16_t line[LOG_MAX], reg[LOG_MAX], segline[PPU_OAMSEG_MAX];
    int8_t seg[2];                         /* the OAM of the upper and the lower half */
    Part part[PARTS];
} Known;
static Known known[2];
static const Known *shape_of;              /* the one part[] has the registers of, or 0 */

static const uint8_t matrix_counts[2][5] = {{24, 128 | 84, 7, 128 | 105, 0}, {24, 128 | 84, 28, 128 | 84, 0}};

static const uint8_t *bytes_at(const PpuInput *in, uint32_t bank, const uint8_t *lohi, uint32_t n)
{
    uint32_t len = 0;
    const uint8_t *p = in->aptr(bank << 16 | (uint32_t)lohi[1] << 8 | lohi[0], in->ctx, &len);
    return len >= n ? p : 0;
}

/* The matrices of both halves, if the tables of channels 1-4 have the shape
 * they always have */
static int matrices(const PpuInput *in, int players2, const uint8_t *m[2][4])
{
    const uint8_t *counts = matrix_counts[players2];
    for (int i = 0; i < 4; i++) {
        const uint8_t *d = in->io + 0x2310 + i * 16, *t = bytes_at(in, d[4], d + 2, 13);
        if (!t || t[0] != counts[0] || t[3] != counts[1] || t[6] != counts[2] || t[9] != counts[3] || t[12]) return 0;
        if (!(m[0][i] = bytes_at(in, d[7], t + 4, 2 * 84))) return 0;
        if (!(m[1][i] = bytes_at(in, d[7], t + 10, 2 * 105))) return 0;
    }
    return 1;
}

static void learn(const PpuInput *in, Known *k)
{
    static const uint8_t shape[8][2] = {{0, 0}, {0x42, 0x1B}, {0x42, 0x1C}, {0x42, 0x1D}, {0x42, 0x1E}, {0, 0x05}, {0, 0x2C}, {0x44, 0x26}};
    const uint8_t *io = in->io, *m[2][4];
    k->ok = 0;
    k->channels = io[0x220C];
    if ((k->channels & 0x7F) != 0x7E || in->nlog > LOG_MAX || !matrices(in, two, m)) return;
    for (int c = 1; c < 8; c++) {
        const uint8_t *d = io + 0x2300 + c * 16;
        if (!(k->channels >> c & 1)) continue;
        if (d[0] != shape[c][0] || d[1] != shape[c][1]) return;
        k->dma[c][0] = d[0]; k->dma[c][1] = d[1]; k->dma[c][2] = d[4]; k->dma[c][3] = d[7];
    }
    for (int c = 0; c < 2; c++) {
        const uint8_t *d = io + 0x2350 + c * 16, *t = bytes_at(in, d[4], d + 2, 9);
        if (!t || t[8]) return;
        for (int i = 0; i < 9; i++) k->table[c][i] = t[i];
    }
    for (int i = 0; i < NBOUND; i++) k->start[i] = io[0x100 + bound[i]];
    for (int i = 0; i < in->nlog; i++) {
        int line = in->log[i].line, n = in->log[i].reg - 0x2100, w = FREE;
        if (line < TRACK_END + 1 || (line > LOW + 1 && line <= LOW_END)) return;
        for (int b = 0; b < NBOUND; b++) if (n == bound[b]) w = BOUND;
        if (line <= LOW_END && n >= 0x0D && n <= 0x14) w = SCROLL;
        if (line <= LOW_END && n >= 0x1B && n <= 0x20) w = CENTRE;
        k->line[i] = (uint16_t)line;
        k->reg[i] = in->log[i].reg;
        k->value[i] = in->log[i].value;
        k->what[i] = (uint8_t)w;
    }
    k->seg[0] = k->seg[1] = -1;
    for (int i = 0; i < in->noamseg; i++) {
        k->segline[i] = in->oamseg[i].line;
        if (part[P_TRACK].oam == in->oamseg[i].oam) k->seg[0] = (int8_t)i;
        if (part[P_LOW].oam == in->oamseg[i].oam) k->seg[1] = (int8_t)i;
    }
    k->nlog = in->nlog;
    k->nseg = in->noamseg;
    k->two = two;
    for (int i = 0; i < PARTS; i++) k->part[i] = part[i];
    k->ok = 1;
    shape_of = k;
}

static int is_known(const PpuInput *in, const Known *kn)
{
    const uint8_t *io = in->io, *m[2][4];
    if (!kn->ok || in->nlog != kn->nlog || in->noamseg != kn->nseg || io[0x220C] != kn->channels) return 0;
    for (int i = 0; i < NBOUND; i++) if (io[0x100 + bound[i]] != kn->start[i]) return 0;
    for (int c = 1; c < 8; c++) {
        const uint8_t *d = io + 0x2300 + c * 16, *k = kn->dma[c];
        if (kn->channels >> c & 1 && (d[0] != k[0] || d[1] != k[1] || d[4] != k[2] || d[7] != k[3])) return 0;
    }
    for (int c = 0; c < 2; c++) {
        const uint8_t *d = io + 0x2350 + c * 16, *t = bytes_at(in, d[4], d + 2, 9), *k = kn->table[c];
        if (!t) return 0;
        for (int i = 0; i < 9; i++) if (t[i] != k[i]) return 0;
    }
    for (int i = 0; i < in->noamseg; i++) if (in->oamseg[i].line != kn->segline[i]) return 0;
    if (!matrices(in, kn->two, m)) return 0;
    uint16_t bgofs[8], m7ofs[2] = {in->m7ofs[0], in->m7ofs[1]};
    int16_t m7[6];
    uint8_t bgold = 0, m7old = m[0][3][2 * 83 + 1];
    for (int i = 0; i < 8; i++) bgofs[i] = in->bgofs[i];
    for (int i = 0; i < 6; i++) m7[i] = (int16_t)in->m7[i];
    const uint8_t *what = kn->what, *value = kn->value;
    const uint16_t *line = kn->line, *reg = kn->reg;
    for (const PpuWrite *l = in->log, *end = l + in->nlog; l != end; l++, value++) {
        int w = *what++;
        if (l->line != *line++ || l->reg != *reg++) return 0;
        if (w == FREE) continue;
        int v = l->value, n = l->reg & 0xFF;
        if (w == BOUND) {
            if (v != *value) return 0;
        } else if (w == CENTRE) {
            m7[n - 0x1B] = (int16_t)(v << 8 | m7old);
            m7old = (uint8_t)v;
        } else {
            uint16_t *b = &bgofs[n - 0x0D];
            *b = (uint16_t)(n & 1 ? (v << 8) | (bgold & 0xF8) | (*b >> 8 & 7) : (v << 8) | bgold);
            bgold = (uint8_t)v;
            if (n <= 0x0E) {
                m7ofs[n - 0x0D] = (uint16_t)(v << 8 | m7old);
                m7old = (uint8_t)v;
            }
        }
    }
    two = kn->two;                         /* it is one: the parts' kinds and registers are those of then */
    if (shape_of != kn) for (int i = 0; i < PARTS; i++) part[i] = kn->part[i];
    shape_of = kn;
    for (int low = 0; low < 2; low++) {
        Part *sky = &part[low ? P_LOW_SKY : P_SKY], *plane = &part[low ? P_LOW : P_TRACK];
        for (int i = 0; i < 8; i++) sky->bgofs[i] = low ? bgofs[i] : in->bgofs[i];
        for (int i = 0; i < 2; i++) plane->m7ofs[i] = low ? m7ofs[i] : in->m7ofs[i];
        plane->x0 = low ? m7[4] : (int16_t)in->m7[4];
        plane->y0 = low ? m7[5] : (int16_t)in->m7[5];
        sky->oam = plane->oam = kn->seg[low] < 0 ? in->oam : in->oamseg[kn->seg[low]].oam;
        for (int i = 0; i < 4; i++) plane->m[i] = m[low][i];
    }
    return 1;
}

static int walk_rows(const PpuInput *in)
{
    static PpuFrame F;
    if (in->io[0x100] & 0x80 || !in->io[0x220C]) return 0;     /* blank, or no HDMA: no race */
    ppu_frame_start(in, &F);
    ppu_frame_line(in, &F, 0);
    at_part = at_row = two = 0;
    for (int line = 1; line <= PPU_H;) {
        int n = line > 1 ? run_length(in, &F, line) : 0;
        if (n) {
            run_take(&F, line, n);
        } else {
            n = 1;
            ppu_frame_line(in, &F, line);
            for (int i = 0; i < 4; i++) mat[line - 1][i] = F.s.m7[i];
        }
        if (!rows_are(&F.s, n, F.s.dirty != 0)) return 0;
        F.s.dirty = 0;
        line += n;
    }
    return part[P_SKY].oam == part[P_TRACK].oam && part[P_SKY].r[1] == part[P_TRACK].r[1] &&
           part[P_SKY].r[0] == part[P_TRACK].r[0] && part[P_LOW].r[0] == part[P_TRACK].r[0] &&
           (!two || (same_layers(&part[P_SKY], &part[P_LOW_SKY]) && part[P_LOW_SKY].oam == part[P_LOW].oam && part[P_LOW_SKY].r[1] == part[P_LOW].r[1] &&
                     part[P_LOW_SKY].r[0] == part[P_LOW].r[0]));
}

/* 1: a race frame; part[] and two are its */
static int walk_known(const PpuInput *in)
{
    if (shape_of && is_known(in, shape_of)) return 1;
    for (int i = 0; i < 2; i++) if (&known[i] != shape_of && is_known(in, &known[i])) return 1;
    return 0;
}

static int walk(const PpuInput *in)
{
    static uint8_t rows[4][PPU_H * 2];     /* mat[] as the game's tables have it */
    if (walk_known(in)) { WALKS_AGREE(in); return 1; }
    Known *k = shape_of == &known[0] ? &known[1] : &known[0];     /* the one that was not the last */
    shape_of = 0;                          /* (part[] changes) */
    if (!walk_rows(in)) return 0;
    COUNT(RACE_WALKS);
    for (int i = 0; i < 4; i++) {
        for (int row = SKY_END; row < LOW_END; row++) {
            rows[i][row * 2] = (uint8_t)mat[row][i];
            rows[i][row * 2 + 1] = (uint8_t)(mat[row][i] >> 8);
        }
        part[P_TRACK].m[i] = rows[i] + SKY_END * 2;
        part[P_LOW].m[i] = rows[i] + (two ? LOW_SKY_END : LOW) * 2;
    }
    learn(in, k);
    return 1;
}

static int clip13(int v) { return v & 0x2000 ? v | ~0x3FF : v & 0x3FF; }
static int sext13(int v) { v &= 0x1FFF; return v & 0x1000 ? v - 0x2000 : v; }

static int plane_h(const Part *p) { return (int16_t)clip13(sext13(p->m7ofs[0]) - sext13(p->x0)); }
static int plane_v(const Part *p) { return (int16_t)clip13(sext13(p->m7ofs[1]) - sext13(p->y0)); }

/* ppu_mode7_setup for a row of the track or of the map */
static const PpuM7Line *line_at(int row)
{
    const Part *p = &part[row < TRACK_END ? P_TRACK : P_LOW];
    int k = (row - (row < TRACK_END ? SKY_END : two ? LOW_SKY_END : LOW)) * 2, m[4];
    int sel = p->r[0x1A], h = plane_h(p), v = plane_v(p), y = sel & 2 ? 254 - row : row + 1;
    PpuM7Line *l = &line7[row];
    for (int i = 0; i < 4; i++) m[i] = (int16_t)(p->m[i][k + 1] << 8 | p->m[i][k]);
    int vx = ((m[0] * h) & ~63) + ((m[1] * v) & ~63) + ((m[1] * y) & ~63) + sext13(p->x0) * 256;
    int vy = ((m[2] * h) & ~63) + ((m[3] * v) & ~63) + ((m[3] * y) & ~63) + sext13(p->y0) * 256;
    if (sel & 1) {
        vx += m[0] * 255;
        vy += m[2] * 255;
        m[0] = -m[0];
        m[2] = -m[2];
    }
    l->vx = vx;
    l->vy = vy;
    l->a = m[0];
    l->c = m[2];
    l->sel = (uint8_t)sel;
    return l;
}

/* ---- The DSP --------------------------------------------------------------- */

#define FLUSH 33                           /* as in racetc.asm */
#define DSP_ROWS 0x2A00                    /* its table of rows, its room and the byte offset between rows */
#define DSP_ROWS_MAX 0xE00
#define DSP_SKIP 0x295C
#define PATTERN 0x35A7C9u
#define TEST_BLOCKS 16
#define WAIT (2 * 38400u)                  /* no answer after this: it never comes */

/* 256 pixels at three units at worst, and the offset to the next row */
#define CODE_UNITS ((LOW_END - LOW + TRACK_END - SKY_END) * (PPU_W * 3 + 2) + 256)
static uint16_t code[CODE_UNITS];

static int dead;                           /* the DSP took no word for a long time */

static void put(uint32_t w)
{
    if (HP_FULL) {
        uint32_t t = prof_now();
        while (HP_FULL)
            if (dead || prof_now() - t > WAIT) { dead = 1; return; }
    }
    HP_PUT(w);
}

/* A word of 16 bits, low byte first in memory */
static inline void put_swapped(const uint8_t *p)
{
    uint16_t w;
#ifdef RACE_HOST
    w = (uint16_t)(p[1] << 8 | p[0]);
#else
    w = *(const uint16_t *)(const void *)p;
    w = (uint16_t)(w << 8 | w >> 8);
#endif
    if (HP_FULL) {
        uint32_t t = prof_now();
        while (HP_FULL)
            if (dead || prof_now() - t > WAIT) { dead = 1; return; }
    }
    HP_PUT16(w);
}

static int32_t answer(void)
{
    uint32_t t = prof_now();
    while (!HP_ANSWER) if (dead || prof_now() - t > WAIT) { dead = 1; return -1; }
    return (int32_t)(HP_GET() & 0xFFFFFF);
}

static uint32_t word24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }

static void load_y(uint32_t at, uint32_t n) { put(6); put(2); put(at); put(n); }

static uint32_t words[DSP_ROWS_MAX], nwords;

static void order_code(void)
{
    race_record(code, sizeof code);
    put(14);
    put(nwords);
    for (uint32_t i = 0; i < nwords; i++) put(words[i]);
}

/* The code is in: its rts is where the DSP says, and so is a nop behind it.
 * Else a unit was lost on the way, and running it would be fatal. */
static int code_is_whole(int32_t units)
{
    int32_t more = (int32_t)((const uint16_t *)race_recorded() - code) - units;
    race_flush();
    return units > 1 && more >= 1 && more <= 2 * FLUSH && code[units - 1] == 0x4E75 && code[units] == 0x4E71;
}

static int link_works(int fast)
{
    race_clock(fast);
    for (int i = 0; i < TEST_BLOCKS; i++) words[i] = 0x100;
    words[TEST_BLOCKS] = 0xFFFFFF;
    nwords = TEST_BLOCKS + 1;
    order_code();
    if (!code_is_whole(answer())) return 0;
    uint32_t w = 0;
    for (int i = 1; i <= TEST_BLOCKS * 256; i++) {
        w = (w + PATTERN) & 0xFFFFFF;
        if (code[i] != (uint16_t)(w >> 8)) return 0;
    }
    return 1;
}

static int dsp_start(void)
{
    dead = 0;
    rt_dsp_boot(race_image, (uint32_t)(race_image_end - race_image));
    for (const uint8_t *e = race_ext; e + 9 <= race_ext_end;) {
        uint32_t n = word24(e + 6);
        put(6);
        for (int k = 0; k < 9; k += 3) put(word24(e + k));
        for (e += 9; n--; e += 3) put(word24(e));
    }
    put(13);                               /* its tables */
    load_y(DSP_SKIP, 1);
    put((uint32_t)(2 * 2 * RACE_PAD) << 8);
    put(4);
    if (answer() != 0x524D4B) return 0;
    smkx_race_stat[RACE_LINK] = 32;            /* 32 MHz, or 25 if that loses something */
    if (link_works(1)) return 1;
    smkx_race_stat[RACE_LINK] = 25;
    return !dead && link_works(0);
}

/* ---- Pictures as code -------------------------------------------------------- */

/* Registers d0-d7/a0-a5 hold a sprite palette's colours but the rarest one in
 * the race (0.7% of the pixels), which lies in race_fifth. A layer's three colours
 * are in d0-d2, the backdrop in d3. */
#define FIFTH 5
uint32_t race_fifth;
#define REG(c) ((c) < FIFTH ? (c) - 1 : (c) - 2)

/* The code lies in a ring, and what was made first goes first, whether it is
 * in use or not: before a picture HEAP_SPARE units are cleared, so that
 * nothing a list calls is overwritten while the picture is made. In front of
 * the code: the place that points to it, its units with these four, and
 * where the code that restores the map begins, bit 15: it uses race_fifth. */
#ifndef HEAP_UNITS
#define HEAP_UNITS 131072
#endif
#define HEAP_SPARE 32768                   /* a picture's new code at most; what does not fit comes with the next */
#define BLOCK_MAX 1280                     /* 256 pixels of three units and their gaps, and the code to restore the map */
static uint16_t heap[HEAP_UNITS];
static uint32_t heap_head, heap_tail, heap_used;
static uint32_t heap_total;                /* units given out since the start */
static const uint16_t *obj_code[4][2048];  /* 8 x 8: [flip][VRAM word / 16] */
static const uint16_t *obj16_code[2][4][2048];     /* 16 x 16, by its first character; [half]: the lower one's can restore the map */
static uint8_t shadow[65536] __attribute__((aligned(4)));  /* the VRAM as the pictures have it */
const uint16_t race_empty[2] = {0x4E75, 0x4E75};     /* the code of what has no pixel */
#define EMPTY race_empty

static inline uint16_t *u32(uint16_t *o, uint32_t v)
{
    *o++ = (uint16_t)(v >> 16);
    *o++ = (uint16_t)v;
    return o;
}

static void heap_clear(void)
{
    while (HEAP_UNITS - heap_used < HEAP_SPARE) {
        const uint16_t *b = heap + heap_tail;
        uint32_t n = b[2];
        if (!n) {                          /* the rest of the ring was too short for a block */
            n = HEAP_UNITS - heap_tail;
        } else {
            const uint16_t **owner = POINTER((uint32_t)b[0] << 16 | b[1]);
            if (*owner == b + 4) *owner = 0;
        }
        heap_used -= n;
        heap_tail += n;
        if (heap_tail == HEAP_UNITS) heap_tail = 0;
    }
}

static uint16_t *heap_block(void)          /* room for BLOCK_MAX units, or 0 */
{
    if (HEAP_UNITS - heap_head < BLOCK_MAX) {
        if (HEAP_UNITS - heap_used < HEAP_UNITS - heap_head) return 0;
        heap[heap_head + 2] = 0;
        heap_used += HEAP_UNITS - heap_head;
        heap_total += HEAP_UNITS - heap_head;
        heap_head = 0;
    }
    return HEAP_UNITS - heap_used < BLOCK_MAX ? 0 : heap + heap_head + 4;
}

static const uint16_t *heap_keep(const uint16_t **owner, const uint16_t *end, unsigned flags)
{
    uint16_t *b = heap + heap_head;
    uint32_t n = (uint32_t)(end - b);
    if (n & 1) n++;                        /* (so that at least a header fits before the end) */
    if ((n & 2)) n += 2;
    u32(b, ADDRESS(owner));
    b[2] = (uint16_t)n;
    b[3] = (uint16_t)flags;
    heap_head += n;
    heap_used += n;
    heap_total += n;
    if (heap_head == HEAP_UNITS) heap_head = 0;
    return *owner = b + 4;
}

static inline uint16_t *skip(uint16_t *o, int pixels)
{
    if (!pixels) return o;
    if (pixels <= 4) {
        *o++ = (uint16_t)(0x508E | ((pixels * 2) & 7) << 9);       /* addq.l #,a6 */
    } else {
        *o++ = 0x4DEE;                                             /* lea n(a6),a6 */
        *o++ = (uint16_t)(pixels * 2);
    }
    return o;
}

/* The pixels of a row of 8 of a character by its planes' bytes: spread[flip][byte] has bit 7 - x in byte x */
static uint32_t spread[2][256][2];

static void make_spread(void)
{
    for (int b = 0; b < 256; b++) {
        uint8_t *p = (uint8_t *)(void *)spread[0][b], *q = (uint8_t *)(void *)spread[1][b];
        for (int x = 0; x < 8; x++) p[x] = q[7 - x] = (uint8_t)(b >> (7 - x) & 1);
    }
}

/* flip: 1 left to right, 2 upside down; pitch in longs */
static void decode(uint32_t *px, int pitch, uint32_t at, int planes, int flip)
{
    const uint32_t (*s)[2] = (const uint32_t (*)[2])spread[flip & 1];
    const uint8_t *v = shadow + at * 2;
    int step = 2;
    if (flip & 2) { v += 14; step = -2; }
    for (int y = 8; y--; px += pitch, v += step) {
        const uint32_t *a = s[v[0]], *b = s[v[1]];
        px[0] = a[0] | b[0] << 1;
        px[1] = a[1] | b[1] << 1;
        if (planes != 4) continue;
        a = s[v[16]];
        b = s[v[17]];
        px[0] |= a[0] << 2 | b[0] << 3;
        px[1] |= a[1] << 2 | b[1] << 3;
    }
}

/* The instructions for rows of wide pixels. op[colour]: for one pixel, for
 * two; a colour without one is transparent */
typedef struct {
    uint32_t flags;                        /* bit 15: with race_fifth */
    int32_t gap;                           /* pixels to skip before the first, and after the last */
} Compiled;
#ifdef RACE_HOST
/* (The Falcon's: falcon/smkx_race.s) */
static uint16_t *race_compile(const uint8_t *px, uint16_t *o, int wide, int rows, const uint16_t (*op)[2], Compiled *k)
{
    int gap = k->gap;
    for (; rows--; gap += RACE_PITCH - wide)
        for (int x = wide; x > 0;) {
            int c = *px;
            if (!op[c][0]) { gap++; x--; px++; continue; }
            if (gap) { o = skip(o, gap); gap = 0; }
            int pair = x > 1 && px[1] == c;
            *o++ = op[c][pair];
            if (c == FIFTH) { o = u32(o, ADDRESS(&race_fifth)); k->flags |= 0x8000; }
            x -= 1 + pair;
            px += 1 + pair;
        }
    k->gap = gap;
    return o;
}
#else
extern uint16_t *race_compile(const uint8_t *px, uint16_t *o, int wide, int rows, const uint16_t (*op)[2], Compiled *k);
#endif

/* The code that copies the background at (a5) to (a6) where the sprite was:
 * each row from its first pixel to its last */
static uint16_t *make_restore(const uint8_t *px, uint16_t *o, int wide)
{
    int gap = 0;
    for (int y = wide; y--; px += wide) {
        int a = 0, b = wide;
        while (a < wide && !px[a]) a++;
        if (a == wide) { gap += RACE_PITCH; continue; }
        while (!px[b - 1]) b--;
        gap += a;
        if (gap) {
            *o++ = 0x4BED;                 /* lea n(a5),a5 */
            *o++ = (uint16_t)(gap * 2);
            *o++ = 0x4DEE;                 /* lea n(a6),a6 */
            *o++ = (uint16_t)(gap * 2);
        }
        gap = RACE_PITCH - b;
        for (; b - a >= 2; a += 2) *o++ = 0x2CDD;                  /* move.l (a5)+,(a6)+ */
        if (b > a) *o++ = 0x3CDD;          /* move.w (a5)+,(a6)+ */
    }
    *o++ = 0x4E75;
    return o;
}

/* A sprite's code: its characters are across to a row and as many rows */
static const uint16_t *make_sprite(const uint16_t **owner, uint32_t at, int flip, int across, int restores)
{
#define OPS(c) {0x3CC0 + REG(c), 0x2CC0 + REG(c)}                  /* move.w, move.l Rn,(a6)+ */
    static const uint16_t op[16][2] = {{0, 0}, OPS(1), OPS(2), OPS(3), OPS(4), {0x3CF9, 0x2CF9}, OPS(6), OPS(7), OPS(8),
                                       OPS(9), OPS(10), OPS(11), OPS(12), OPS(13), OPS(14), OPS(15)};
    static uint32_t image[64 + 1];
    uint16_t *start = heap_block(), *o = start;
    Compiled k = {0, 0};
    if (!start) return 0;
    for (int cy = 0; cy < across; cy++)
        for (int cx = 0; cx < across; cx++) {
            uint32_t c = at >> 4, tx = (c + (uint32_t)(flip & 1 ? across - 1 - cx : cx)) & 15,
                     ty = (c + (uint32_t)(flip & 2 ? across - 1 - cy : cy) * 16) & 0xF0;
            decode(image + cy * across * 16 + cx * 2, across * 2, ((c & ~0xFFu) | ty | tx) << 4, 4, flip);
        }
    o = race_compile((const uint8_t *)image, o, across * 8, across * 8, op, &k);
    if (o == start) return *owner = EMPTY;
    *o++ = 0x4E75;
    if (restores) {
        k.flags |= (uint32_t)(o - start);
        o = make_restore((const uint8_t *)image, o, across * 8);
    }
    return heap_keep(owner, o, k.flags);
}

static inline const uint16_t *obj_char(uint32_t at, int flip)
{
    const uint16_t **p = &obj_code[flip][at >> 4];
    return *p ? *p : make_sprite(p, at, flip, 1, 1);
}

static void forget_block(uint32_t at)                              /* 16 words from there on */
{
    uint32_t c = at >> 4, t = c & ~0xFFu;
    for (int f = 0; f < 8; f++) {
        const uint16_t **p = obj16_code[0][f];
        if (f < 4) obj_code[f][c] = 0;
        p[c] = 0;
        p[t | (c & 0xF0) | ((c - 1) & 15)] = 0;
        p[t | ((c - 16) & 0xF0) | (c & 15)] = 0;
        p[t | ((c - 16) & 0xF0) | ((c - 1) & 15)] = 0;
    }
}

/* ---- Colours ----------------------------------------------------------------- */

#define REGS 14
static uint16_t cgram[256] __attribute__((aligned(4))), colour[256];       /* as last seen (its bytes), on the Falcon */
static int brightness;
static uint32_t obj_pal[8][REGS], cell_pal[32][3];
static uint32_t backdrop;

/* A half's sprites on their way into a list; falcon/smkx_race.s knows the
 * places in here and in Rows */
typedef struct { uint32_t row[256]; int8_t load[320] __attribute__((aligned(4))); } Rows;     /* where a row begins on the page; characters it has more
                                                                       than the one before */
typedef struct { uint32_t at, code; } Spot;                        /* a sprite on the map */
typedef struct {
    const uint8_t *oam;
    const uint16_t **codes;                /* obj16_code[half] */
    Rows *rows;
    uint16_t *out;                         /* the list so far */
    Spot *spots;                           /* the map's sprites so far, or 0 */
    uint16_t base[2];                      /* the tables' first characters / 16 */
    uint8_t first, span;                   /* rows from first on in which a sprite of 16 x 16 can be seen */
    uint8_t least, range;                  /* and those, least to least + range, in which it is drawn whole */
    int16_t pal, fifth;                    /* the palettes loaded, times 2 */
    const uint32_t *pals[8];
    uint32_t five[8];                      /* colour FIFTH of the palettes */
    uint32_t stop;                         /* something in the frame is not covered */
    uint32_t singles;                      /* sprites of which a row has one character only */
    const uint16_t **small;                /* obj_code */
} Objects;
static Objects obj;
#ifdef RACE_HOST
static void race_restore(const Spot *s, int n, int32_t from);
#else
extern void race_objects(Objects *o);
extern void race_restore(const Spot *s, int n, int32_t from);        /* runs their second code: from (a6 + from) to a6 */
#endif
static uint32_t sky_colours;               /* counts up when one of the sky's colours changes */

static uint32_t weight[256];               /* pixels an index has on the course */
static uint8_t used[256];
static int nused;
static uint32_t track_regs[REGS];
static uint8_t leader[REGS], reg_of[256];  /* the index that sets a register; an index' register or REGS */
static uint32_t unit[256];                 /* what the DSP writes for an index */
static int units_due;                      /* the course shows an index it did not when it was weighed */

static uint16_t c565(const uint8_t *c, int bright)
{
    unsigned v = c[0] | (unsigned)c[1] << 8, r = v & 31, g = v >> 5 & 31, b = v >> 10 & 31;
    if (bright != 15) {
        r = (r << 3 | r >> 2) * (unsigned)(bright + 1) >> 7;
        g = (g << 3 | g >> 2) * (unsigned)(bright + 1) >> 7;
        b = (b << 3 | b >> 2) * (unsigned)(bright + 1) >> 7;
    }
    return (uint16_t)(r << 11 | g << 6 | b);
}

/* How often the course shows each index; before the registers are given out */
static void weigh(void)
{
    static uint16_t tiles[256];
    for (int i = 0; i < 256; i++) weight[i] = tiles[i] = 0;
    for (int i = 0; i < 16384; i++) tiles[shadow[i * 2]]++;
    const uint8_t *t = shadow + 1;
    for (int i = 0; i < 256; i++) {
        uint32_t n = tiles[i];
        if (!n) { t += 128; continue; }
        for (int k = 0; k < 64; k++, t += 2) weight[*t] += n;
    }
    nused = 0;
    for (int i = 0; i < 256; i++) if (weight[i]) used[nused++] = (uint8_t)i;
}

static void note_index(int i) { if (!weight[i]) { weight[i] = 1; units_due = 1; } }

/* The most frequent colours of the course into the registers */
static void choose_registers(void)
{
    static uint32_t sum[256];
    for (int i = 0; i < 256; i++) reg_of[i] = REGS;
    for (int i = 0; i < nused; i++) {
        int k = 0;
        while (cgram[used[k]] != cgram[used[i]]) k++;
        if (k == i) sum[i] = 0;
        sum[k] += weight[used[i]];
        if (k != i) sum[i] = 0;
    }
    for (int r = 0; r < REGS; r++) {
        int best = 0;
        for (int i = 1; i < nused; i++) if (sum[i] > sum[best]) best = i;
        leader[r] = used[best];
        if (!sum[best]) continue;
        sum[best] = 0;
        for (int i = 0; i < nused; i++) if (cgram[used[i]] == cgram[leader[r]]) reg_of[used[i]] = (uint8_t)r;
    }
}

/* Registers and units for the colours as they are; an index that has no
 * longer its leader's colour loses its register */
static void set_units(int all)
{
    int first = -1, i;
    for (int r = 0; r < REGS; r++) track_regs[r] = colour[leader[r]] * 0x10001u;
    static uint32_t now[256];
    for (i = 0; i < 256; i++) {
        if (reg_of[i] < REGS && colour[i] != (uint16_t)track_regs[reg_of[i]]) reg_of[i] = REGS;
        now[i] = reg_of[i] < REGS ? (0x3CC0u + reg_of[i]) << 8 : 0xD00000u | colour[i];
    }
    for (i = 0; i <= 256; i++) {
        int differs = i < 256 && (all || now[i] != unit[i]);
        if (differs && first < 0) first = i;
        if (differs || first < 0) continue;
        load_y((uint32_t)first, (uint32_t)(i - first));
        for (; first < i; first++) put(unit[first] = now[first]);
        first = -1;
    }
}

/* ---- The map ------------------------------------------------------------------- */

/* The course's map stands still while the race runs. clean is its picture
 * without sprites, with the blank rows around it. What the game changes on
 * the course (coins, animated characters) is found through the map's pixels
 * of a character, and each page takes the changes from a list. */
#define MAP_ROWS (LOW_END - LOW)
#define MAP_PIXELS (MAP_ROWS * PPU_W)
#define CLEAN_ROWS (PPU_H + RACE_SPARE - TRACK_END)
#define NO_PIXEL 0xFFFF
#define NO_WORD 0xFFFF                     /* a pixel outside the course that is empty */
#define CHANGES 4096                       /* more than a page has missed of them: the whole map is copied */
static uint16_t clean_memory[(RACE_SPARE + CLEAN_ROWS) * RACE_PITCH] __attribute__((aligned(4)));
#define CLEAN(row) (clean_memory + (RACE_SPARE + (row) - TRACK_END) * RACE_PITCH + RACE_PAD)
static int map_valid;
static uint32_t map_version;
static uint8_t map_mat[4][MAP_ROWS * 2 + 2] __attribute__((aligned(4)));
static Part map_part;
static uint16_t map_word[MAP_PIXELS], map_next[MAP_PIXELS], map_head[256];
static uint32_t map_bits[256];             /* a character's indices, modulo 32 */
static uint16_t map_count[256];            /* how many pixels of the map it has */
static uint16_t change[CHANGES];
static uint32_t nchange;
static void forget_all(void);

static uint16_t map_colour(uint32_t w) { return colour[w == NO_WORD ? 0 : shadow[w * 2 + 1]]; }

static uint16_t map_texel(const PpuM7Line *l, int x)
{
    int tx = (l->vx + x * l->a) >> 8, ty = l->vy >> 8, tile = 0;
    if (((tx | ty) & ~1023) && (l->sel & 0x80)) {
        if (!(l->sel & 0x40)) return NO_WORD;
    } else {
        tile = shadow[(((ty & 1023) >> 3) * 128 + ((tx & 1023) >> 3)) * 2];
    }
    return (uint16_t)(tile * 64 + (ty & 7) * 8 + (tx & 7));
}

static void map_link(uint32_t p)
{
    uint32_t w = map_word[p];
    if (w == NO_WORD) return;
    map_next[p] = map_head[w >> 6];
    map_head[w >> 6] = (uint16_t)p;
    map_count[w >> 6]++;
}

static void find_bits(int tile)
{
    uint32_t bits = 0;
    const uint8_t *t = shadow + tile * 128 + 1;
    for (int k = 0; k < 64; k++, t += 2) bits |= 1u << (*t & 31);
    map_bits[tile] = bits;
}

static void map_paint(void)
{
    const uint16_t *w = map_word;
    for (int r = LOW; r < LOW_END; r++) {
        uint16_t *to = CLEAN(r);
        for (int x = 0; x < PPU_W; x++) *to++ = map_colour(*w++);
    }
    map_version++;
    nchange = 0;
}

static void map_make(void)
{
    COUNT(RACE_MAPS);
    for (int i = 0; i < 256; i++) { map_head[i] = NO_PIXEL; map_count[i] = 0; }
    uint32_t p = 0;
    for (int r = LOW; r < LOW_END; r++) {
        const PpuM7Line *l = line_at(r);
        for (int x = 0; x < PPU_W; x++, p++) {
            map_word[p] = map_texel(l, x);
            map_link(p);
        }
    }
    for (int i = 0; i < 256; i++) if (map_head[i] != NO_PIXEL) find_bits(i);
    map_paint();
    map_valid = 1;
}

static void map_set(uint32_t p)
{
    CLEAN(LOW + (int)(p >> 8))[p & 255] = map_colour(map_word[p]);
    change[nchange++ % CHANGES] = (uint16_t)p;
}

/* Words of the course that have changed: 1 the texel, 2 the character */
static uint8_t word_changed[16384] __attribute__((aligned(4)));

/* Texels of a character have changed: one way through its pixels for all of
 * them, as an animated character has most of its 64 changed at once */
static void map_texels_changed(int tile)
{
    static uint8_t is[64];
    static uint16_t now[64];
    for (int k = 0; k < 64; k++) {
        is[k] = word_changed[tile * 64 + k] & 1;
        now[k] = colour[shadow[(tile * 64 + k) * 2 + 1]];
    }
    const uint16_t *word = map_word, *next = map_next;
    uint16_t *clean = CLEAN(LOW);
    uint32_t count = nchange;
    for (uint32_t p = map_head[tile]; p != NO_PIXEL; p = next[p]) {
        uint32_t k = word[p] & 63u;
        if (!is[k]) continue;
        clean[p + ((p & 0xFF00) >> 8) * (RACE_PITCH - PPU_W)] = now[k];              /* (map_set) */
        change[count++ % CHANGES] = (uint16_t)p;
    }
    nchange = count;
    find_bits(tile);
}

/* The course has another character at word w */
static void map_tile_changed(uint32_t w)
{
    for (int r = LOW; r < LOW_END; r++) {
        const PpuM7Line *l = &line7[r];
        if ((((l->vy >> 8) & 1023) >> 3) != (int)(w >> 7)) continue;
        uint32_t p = (uint32_t)(r - LOW) * PPU_W;
        for (int x = 0; x < PPU_W; x++, p++) {
            uint32_t old = map_word[p], now = map_texel(l, x);
            if (old == now) continue;
            if (old != NO_WORD) {
                uint16_t *q = &map_head[old >> 6];
                while (*q != p) q = &map_next[*q];
                *q = map_next[p];
                map_count[old >> 6]--;
            }
            map_word[p] = (uint16_t)now;
            if (map_head[now >> 6] == NO_PIXEL) find_bits((int)(now >> 6));
            map_link(p);
            map_set(p);
        }
    }
}

/* All changed words in one pass over the map, for when another course comes
 * in: the course select loads it a thousand words a frame, and one by one,
 * each through its character's list of pixels, they took ten seconds */
static void map_words_changed(void)
{
    uint32_t p = 0;
    for (int r = LOW; r < LOW_END; r++, p += PPU_W) {
        const PpuM7Line *l = &line7[r];
        const uint8_t *row = word_changed + ((((l->vy >> 8) & 1023) >> 3) << 7);
        int another = 0;
        for (int i = 0; i < 128 && !another; i++) another = row[i] & 2;
        if (!another) continue;
        for (int x = 0; x < PPU_W; x++) {
            uint32_t now = map_texel(l, x);
            if (map_word[p + (uint32_t)x] == now) continue;
            map_word[p + (uint32_t)x] = (uint16_t)now;
            map_set(p + (uint32_t)x);
        }
    }
    for (int i = 0; i < 256; i++) { map_head[i] = NO_PIXEL; map_count[i] = 0; }
    for (p = 0; p < MAP_PIXELS; p++) {
        uint32_t w = map_word[p];
        if (w == NO_WORD) continue;
        map_link(p);
        if (word_changed[w] & 1) map_set(p);
    }
    for (int i = 0; i < 256; i++) if (map_head[i] != NO_PIXEL) find_bits(i);
}

static void map_colour_changed(int index)
{
    uint32_t bit = 1u << (index & 31);
    for (int t = 0; t < 256; t++) {
        if (map_head[t] == NO_PIXEL || !(map_bits[t] & bit)) continue;
        for (uint32_t p = map_head[t]; p != NO_PIXEL; p = map_next[p])
            if (shadow[map_word[p] * 2u + 1] == index) map_set(p);
    }
}

/* ---- The sky --------------------------------------------------------------------- */

/* BG4 (which draws the backdrop where it is empty), BG3, BG2, and the cells
 * of BG2 that are in front of the sprites; by columns of cells. A column's
 * code draws exactly the sky's rows. */
enum { BACK, MIDDLE, FRONT, OVER, LAYERS };
#define SKY_ROWS SKY_END                   /* of the upper sky, which is the taller one */
typedef struct {
    uint8_t r[5];                          /* $2108-$210C: what it was set up for */
    uint16_t v[3];
    int top, rows;                         /* on the screen */
    uint32_t map[LAYERS], chars[LAYERS];
    uint8_t wide[LAYERS], tall[LAYERS], bg[LAYERS];
    int firsty[LAYERS], finey[LAYERS];
} Sky;
static Sky sky[2];
static const uint16_t *column[2][LAYERS][64];
static uint8_t made[2][LAYERS][64];        /* it was, since it last changed; its code may be gone from the ring again */
static uint32_t stamp[2][LAYERS][64];      /* sky_version when it last changed */
static uint32_t sky_version, sky_page;     /* the layers come from the VRAM pages from there on */
static uint32_t char_changed[64], char_used[64];   /* a bit for 16 words of VRAM: written; in a column that was made */
static int chars_changed;

static void drop_columns(int low)
{
    const uint16_t **c = column[low][0];
    uint32_t *t = stamp[low][0];
    uint8_t *m = made[low][0];
    sky_version++;
    for (int i = 0; i < LAYERS * 64; i++) { *c++ = 0; *m++ = 0; *t++ = sky_version; }
}

static uint32_t cell_at(const Sky *k, int l, int tx, int ty)
{
    ty &= k->tall[l] ? 63 : 31;
    return k->map[l] + (uint32_t)(ty & 31) * 32 + (ty & 32 ? k->wide[l] ? 0x800u : 0x400u : 0u) + (uint32_t)(tx & 31) +
           (tx & 32 ? 0x400u : 0u);
}

/* The layers' registers as this frame has them; 0: they do not fit */
static int set_sky(int low)
{
    static const uint8_t bg_of[LAYERS] = {3, 2, 1, 1};
    const Part *p = &part[low ? P_LOW_SKY : P_SKY];
    Sky *k = &sky[low];
    int same = k->rows != 0;
    for (int i = 0; i < 5; i++) same &= k->r[i] == p->r[i + 8];
    for (int i = 0; i < 3; i++) same &= k->v[i] == (p->bgofs[i * 2 + 3] & 0x3FF);
    if (same) return 1;
    for (int i = 0; i < 5; i++) k->r[i] = p->r[i + 8];
    for (int i = 0; i < 3; i++) k->v[i] = p->bgofs[i * 2 + 3] & 0x3FF;
    k->top = low ? LOW : 0;
    k->rows = low ? LOW_SKY_END - LOW : SKY_END;
    int fits = 1;
    uint32_t first = 127;
    for (int l = 0; l < LAYERS; l++) {
        int b = bg_of[l], sc = p->r[7 + b], y = k->top + 1 + k->v[b - 1];
        k->bg[l] = (uint8_t)b;
        k->map[l] = (uint32_t)(sc & 0xFC) << 8;
        k->wide[l] = sc & 1;
        k->tall[l] = sc >> 1 & 1;
        k->chars[l] = (uint32_t)(p->r[0x0B + (b >> 1)] >> (b & 1) * 4 & 15) << 12;
        k->firsty[l] = y >> 3;
        k->finey[l] = y & 7;
        for (int ty = y >> 3; ty <= (y + k->rows - 1) >> 3; ty++) fits &= cell_at(k, l, 63, ty) < 0x8000;
        if (k->map[l] >> 8 < first) first = k->map[l] >> 8;
        if (k->chars[l] >> 8 < first) first = k->chars[l] >> 8;
    }
    if (!low || first < sky_page) sky_page = first;
    if (!fits) k->rows = 0;
    drop_columns(low);
    return fits;
}

/* Is a cell in a layer's column of this frame? Its number, or -1 */
static int column_of(const Sky *k, int l, uint32_t w)
{
    uint32_t i = w - k->map[l];
    int tx = (int)(i & 31), ty = (int)(i >> 5 & 31);
    i >>= 10;
    if (i >= (1u << (k->wide[l] + k->tall[l]))) return -1;
    if (k->wide[l]) { tx += (i & 1) * 32; i >>= 1; }
    ty += (int)i * 32;
    return ((ty - k->firsty[l]) & (k->tall[l] ? 63 : 31)) <= (k->finey[l] + k->rows - 1) >> 3 ? tx : -1;
}

static void cell_changed(uint32_t w)
{
    for (int low = 0; low < 2; low++)
        for (int l = 0; l < LAYERS && sky[low].rows; l++) {
            int c = column_of(&sky[low], l, w);
            if (c < 0) continue;
            column[low][l][c] = 0;
            made[low][l][c] = 0;
            stamp[low][l][c] = sky_version;
        }
}

static void find_changed_chars(void)
{
    for (int low = 0; low <= two; low++) {
        const Sky *k = &sky[low];
        for (int l = 0; l < LAYERS && k->rows; l++)
            for (int tx = 0; tx < (k->wide[l] ? 64 : 32); tx++) {
                if (!made[low][l][tx]) continue;
                for (int ty = k->firsty[l]; ty <= k->firsty[l] + ((k->finey[l] + k->rows - 1) >> 3); ty++) {
                    const uint8_t *e = shadow + cell_at(k, l, tx, ty) * 2;
                    uint32_t c = (k->chars[l] + (uint32_t)(e[0] | (e[1] & 3) << 8) * 8) >> 4 & 2047;
                    if (!(char_changed[c >> 5] >> (c & 31) & 1)) continue;
                    column[low][l][tx] = 0;
                    made[low][l][tx] = 0;
                    stamp[low][l][tx] = sky_version;
                    break;
                }
            }
    }
    for (int i = 0; i < 64; i++) char_changed[i] = 0;
    chars_changed = 0;
}

static const uint16_t *make_column(int low, int l, int tx)
{
#define NONE {0, 0}
#define COLOURS {0x3CC0, 0x2CC0}, {0x3CC1, 0x2CC1}, {0x3CC2, 0x2CC2}               /* d0-d2; the backdrop is in d3 */
    static const uint16_t op[2][4][2] = {{NONE, COLOURS}, {{0x3CC3, 0x2CC3}, COLOURS}};
    static uint32_t image[8 * 2 + 1];
    const Sky *k = &sky[low];
    uint16_t *start = heap_block(), *o = start;
    int last = k->finey[l] + k->rows, loaded = -1;
    Compiled c = {0, 0};
    if (!start) return 0;
    for (int y = k->finey[l], i = 0, to; y < last; y = to, i++) {
        to = (y & ~7) + 8;
        if (to > last) to = last;
        const uint8_t *e = shadow + cell_at(k, l, tx, k->firsty[l] + i) * 2;
        int v = e[0] | e[1] << 8, q = k->bg[l] * 8 + (v >> 10 & 7);
        if (l < FRONT && v & 0x2000) return 0;                     /* a cell of BG4 or BG3 in front of others */
        if (l == OVER && !(v & 0x2000)) { c.gap += (to - y) * RACE_PITCH; continue; }
        uint32_t at = (k->chars[l] + (uint32_t)(v & 0x3FF) * 8) & 0x7FFF, any = 0;
        char_used[at >> 9] |= 1u << (at >> 4 & 31);
        decode(image, 2, at, 2, v >> 14);
        for (int j = 0; j < 16; j++) any |= image[j];
        if (!any && l != BACK) { c.gap += (to - y) * RACE_PITCH; continue; }
        if (any && q != loaded) {
            loaded = q;
            *o++ = 0x4CF9;                 /* movem.l the palette,d0-d2 */
            *o++ = 7;
            o = u32(o, ADDRESS(cell_pal[q]));
        }
        o = race_compile((const uint8_t *)image + (y & 7) * 8, o, 8, to - y, op[l == BACK], &c);
    }
    made[low][l][tx] = 1;
    if (o == start) return column[low][l][tx] = EMPTY;
    *o++ = 0x4E75;
    return heap_keep(&column[low][l][tx], o, 0);
}

/* ---- What the game has changed since the last picture ---------------------------- */

static void take_colours(const PpuInput *in, int all)
{
    static uint8_t list[256];
    int n = 0, track = 0, sky = 0, fresh = 0, b = part[P_SKY].r[0] & 15;
    const uint16_t *cg = (const uint16_t *)(const void *)in->cgram;
    if (b != brightness) all = 1;
    brightness = b;
    const uint32_t *new2 = (const uint32_t *)(const void *)in->cgram, *old2 = (const uint32_t *)(const void *)cgram;
    for (int i = 0; i < 256; i++) {
        if (!all && !(i & 1) && *new2++ == *old2++) { i++; continue; }
        if (cg[i] != cgram[i]) fresh += weight[i] != 0;
        else if (!all) continue;
        cgram[i] = cg[i];
        uint16_t c = c565(in->cgram + i * 2, b);
        if (!all && c == colour[i]) continue;
        colour[i] = c;
        list[n++] = (uint8_t)i;
        uint32_t both = c * 0x10001u;
        if (i >= 128) {
            if ((i & 15) == FIFTH) obj.five[(i >> 4) - 8] = both;
            else if (i & 15) obj_pal[(i >> 4) - 8][REG(i & 15)] = both;
        } else if (!i) {
            backdrop = both;
            sky = 1;
        } else if (i & 3) {
            cell_pal[i >> 2][(i & 3) - 1] = both;
            sky |= i >= 32;
        }
        track |= weight[i] != 0;
    }
    sky_colours += (uint32_t)sky;
    if (all || fresh > 8) choose_registers();                      /* (a few colours that move on are none) */
    if (track || all || units_due) set_units(all);
    units_due = 0;
    if (!map_valid) return;
    if (n > 24) { map_paint(); return; }
    for (int i = 0; i < n; i++) if (weight[list[i]]) map_colour_changed(list[i]);
}

static void forget_all(void)
{
    const uint16_t **p = obj_code[0], **q = obj16_code[0][0];
    for (int i = 0; i < 4 * 2048; i++) { *p++ = 0; *q++ = 0; *q++ = 0; }
    drop_columns(0);
    drop_columns(1);
    for (int i = 0; i < 64; i++) char_used[i] = 0;
    heap_head = heap_tail = heap_used = 0;
    heap_total += HEAP_UNITS;
}

#define MAX_WORDS 1024                     /* more than that is another course */

static int take_vram(int all)              /* 1: everything is new */
{
    static uint16_t changed[MAX_WORDS], cells[32];
    int n = 0, ncells = 0, skies = 0;
    const uint32_t *v = (const uint32_t *)(const void *)rt_vram;
    uint32_t *s = (uint32_t *)(void *)shadow;
    for (int p = 0; p < 128; p++, v += 128, s += 128) {
        if (!all && !rt_vram_dirty[p]) continue;
        rt_vram_dirty[p] = 0;
        uint8_t *written = rt_vram_blocks + p * 16;
        if (all) {
            for (int i = 0; i < 128; i++) s[i] = v[i];
            for (int i = 0; i < 16; i++) written[i] = 0;
            continue;
        }
        if (p < 64) {
            for (int i = 0; i < 128; i++) {
                if (!(i & 7)) {
                    if (!written[i >> 3]) { i += 7; continue; }
                    written[i >> 3] = 0;
                }
                if (v[i] == s[i]) continue;
                if (n + 2 > MAX_WORDS) { n = MAX_WORDS + 1; break; }
                const uint16_t *a = (const uint16_t *)(const void *)&v[i], *b = (const uint16_t *)(const void *)&s[i];
                if (a[0] != b[0]) changed[n++] = (uint16_t)(p * 256 + i * 2);
                if (a[1] != b[1]) changed[n++] = (uint16_t)(p * 256 + i * 2 + 1);
            }
            if (n > MAX_WORDS) {
                for (int i = 0; i < 128; i++) s[i] = v[i];
                n = MAX_WORDS - 1;
                all = 2;                   /* (the pages from here on are copied whole) */
            }
            continue;
        }
        for (int i = 0; i < 128; i += 8) {
            if (!*written++) continue;
            written[-1] = 0;
            if (v[i] == s[i] && v[i + 1] == s[i + 1] && v[i + 2] == s[i + 2] && v[i + 3] == s[i + 3] &&
                v[i + 4] == s[i + 4] && v[i + 5] == s[i + 5] && v[i + 6] == s[i + 6] && v[i + 7] == s[i + 7]) continue;
            uint32_t at = (uint32_t)(p * 256 + i * 2);
            if ((uint32_t)p >= sky_page) {
                if (!skies++) sky_version++;
                const uint16_t *o = (const uint16_t *)(const void *)(s + i), *w = (const uint16_t *)(const void *)(v + i);
                for (uint32_t k = 0; k < 16; k++) if (o[k] != w[k]) cells[ncells++ & 31] = (uint16_t)(at + k);
                if (char_used[at >> 9] >> (at >> 4 & 31) & 1) {
                    char_changed[at >> 9] |= 1u << (at >> 4 & 31);
                    chars_changed = 1;
                }
            }
            for (int k = i; k < i + 8; k++) s[k] = v[k];
            forget_block(at);
            for (; ncells; ncells--) cell_changed(cells[ncells - 1]);
        }
    }
    if (all) {
        if (all == 2) for (int i = 0; i < 65536; i++) shadow[i] = rt_vram[i];
        forget_all();
        map_valid = 0;
        put(5);
        put(0);
        put(16384);
        const uint8_t *b = shadow;
        for (int i = 0; i < 16384; i++, b += 2) put((uint32_t)b[1] << 8 | b[0]);
        weigh();
        return 1;
    }
    if (chars_changed) find_changed_chars();
    if (!n) return 0;
    static uint32_t noted[256], touched[256], call;
    static uint8_t texels[256];            /* the characters with another texel */
    uint32_t steps = 0;                    /* through the map's lists for all this */
    int ntexels = 0;
    call++;
    for (int i = 0; i < n; i++) {
        uint32_t w = changed[i];
        uint8_t *b = shadow + w * 2, tile = b[0], texel = b[1];
        b[0] = rt_vram[w * 2];
        b[1] = rt_vram[w * 2 + 1];
        put(5);
        put(w);
        put(1);
        put((uint32_t)b[1] << 8 | b[0]);
        if (b[1] != texel) {
            note_index(b[1]);
            word_changed[w] |= 1;
            if (touched[w >> 6] != call) {
                touched[w >> 6] = call;
                texels[ntexels++] = (uint8_t)(w >> 6);
                steps += map_count[w >> 6];
            }
        }
        if (b[0] != tile) {
            word_changed[w] |= 2;
            steps += PPU_W + map_count[tile];
        }
    }
    for (int i = 0; i < n; i++) {          /* (with the texels as they all are now) */
        uint32_t tile = shadow[changed[i] * 2];
        if (!(word_changed[changed[i]] & 2) || noted[tile] == call) continue;
        noted[tile] = call;
        for (int k = 0; k < 64; k++) note_index(shadow[tile * 128 + (uint32_t)k * 2 + 1]);
    }
    if (map_valid && steps > MAP_PIXELS) {
        map_words_changed();
    } else if (map_valid) {
        for (int i = 0; i < ntexels; i++) map_texels_changed(texels[i]);
        for (int i = 0; i < n; i++) if (word_changed[changed[i]] & 2) map_tile_changed(changed[i]);
    }
    for (int i = 0; i < n; i++) word_changed[changed[i]] = 0;
    return 0;
}

/* ---- Pages --------------------------------------------------------------------- */

#define PAGES 3
#define PAGE_UNITS (RACE_PITCH * (PPU_H + 2 * RACE_SPARE))
#define SPOTS 256
#define SPANS 8

typedef struct { int16_t from, to; } Span;

/* What a sky shows: the version of its columns and its colours, its layers'
 * scroll; and where it is spoilt. version 0: nothing of it is right */
typedef struct { uint32_t version, colours; uint16_t h[3]; int nspans; Span span[SPANS]; } SkyState;

typedef struct {
    uint16_t *base;                        /* pixel 0, 0 */
    SkyState sky[2];
    uint32_t map, taken;                   /* the map's version, 0: none; its changes taken */
    int spill;                             /* blank rows that something ran into: 1 middle, 2 bottom */
    uint32_t heap;                         /* heap_total when it was drawn */
    int nspots, nwhole;                    /* the map's sprites: single characters, as (row - TRACK_END + 8) * RACE_PITCH + */
    uint16_t spot[SPOTS];                  /*   x + RACE_PAD; and those of 16 x 16 */
    Spot whole[128];
    Rows rows;
} Page;

static uint16_t page_memory[PAGES * PAGE_UNITS + 128];
static Page page[PAGES];
static int next_page, shown_page;

#define AT(p, row, x) ((p)->base + (row) * RACE_PITCH + (x))

static void open_pages(void)
{
    uint16_t *m = page_memory + RACE_SPARE * RACE_PITCH + RACE_PAD;
#ifndef RACE_HOST
    m = (uint16_t *)((ADDRESS(m) + 255) & ~255u);
#endif
    for (int i = 0; i < PAGES; i++, m += PAGE_UNITS) {
        page[i].base = m;
        page[i].sky[0].version = page[i].sky[1].version = page[i].map = 0;
        page[i].spill = 3;
        page[i].nspots = page[i].nwhole = 0;
        for (int y = 0; y < 256; y++) page[i].rows.row[y] = ADDRESS(AT(&page[i], y, 0));
        for (int y = 0; y < 320; y++) page[i].rows.load[y] = 0;
    }
    make_spread();
}

static void clear_rows(Page *p, int row, int end)
{
    uint32_t *to = (uint32_t *)(void *)AT(p, row, -RACE_PAD);
    for (int n = (end - row) * RACE_PITCH / 8; n--;) { *to++ = 0; *to++ = 0; *to++ = 0; *to++ = 0; }
}

/* The map's background: whole, or where sprites were and what has changed */
static void put_map(Page *p)
{
    /* The sprites' code of then is in the ring for certain if no more than its spare part has been used since */
    if (p->map != map_version || nchange - p->taken > CHANGES || heap_total - p->heap > HEAP_SPARE) {
        const uint32_t *f = (const uint32_t *)(const void *)(CLEAN(TRACK_END) - RACE_PAD);
        uint32_t *t = (uint32_t *)(void *)AT(p, TRACK_END, -RACE_PAD);
        for (int n = CLEAN_ROWS * RACE_PITCH / 8; n--;) { *t++ = *f++; *t++ = *f++; *t++ = *f++; *t++ = *f++; }
        p->map = map_version;
        p->spill = 0;
    } else {
        const uint16_t *f0 = clean_memory;
        uint16_t *t0 = AT(p, TRACK_END - RACE_SPARE, -RACE_PAD);
        for (int i = 0; i < p->nspots; i++) {
            const uint32_t *f = (const uint32_t *)(const void *)(f0 + p->spot[i]);
            uint32_t *t = (uint32_t *)(void *)(t0 + p->spot[i]);
            for (int y = 8; y--; f += RACE_PITCH / 2 - 4, t += RACE_PITCH / 2 - 4) {
                *t++ = *f++; *t++ = *f++; *t++ = *f++; *t++ = *f++;
            }
        }
        race_restore(p->whole, p->nwhole, (int32_t)(ADDRESS(CLEAN(TRACK_END)) - ADDRESS(AT(p, TRACK_END, 0))));
        for (; p->taken != nchange; p->taken++) {
            uint32_t c = change[p->taken % CHANGES];
            int r = LOW + (int)(c >> 8), x = (int)(c & 255);
            *AT(p, r, x) = CLEAN(r)[x];
        }
    }
    p->taken = nchange;
}

/* ---- Lists: code that calls the characters' -------------------------------------- */

#define LIST_UNITS 24576
#define SLOW_UNITS 16384
static uint16_t list[LIST_UNITS];
static uint16_t slow[SLOW_UNITS];          /* characters for one picture */
static uint32_t picture;                   /* counts them */
static uint32_t slow_at;

static inline uint16_t *call(uint16_t *o, const uint16_t *to, const uint16_t *what)
{
    *o++ = 0x2C7C;                         /* movea.l #to,a6 */
    o = u32(o, ADDRESS(to));
    *o++ = 0x4EB9;                         /* jsr what */
    return u32(o, ADDRESS(what));
}

static void spoil(SkyState *s, int from, int to)
{
    if (s->nspans && from <= s->span[s->nspans - 1].to && to >= s->span[s->nspans - 1].from) {
        Span *l = &s->span[s->nspans - 1];
        if (from < l->from) l->from = (int16_t)from;
        if (to > l->to) l->to = (int16_t)to;
    } else if (s->nspans == SPANS) {
        s->version = 0;
    } else {
        s->span[s->nspans++] = (Span){(int16_t)from, (int16_t)to};
    }
}

/* A layer's columns that touch the span, which then is as wide as they are */
static uint16_t *columns(uint16_t *o, Page *to, int low, int l, Span *span)
{
    const Sky *k = &sky[low];
    const uint16_t **codes = column[low][l];
    int h = part[low ? P_LOW_SKY : P_SKY].bgofs[k->bg[l] * 2] & 0x3FF, fine = h & 7, mask = k->wide[l] ? 63 : 31;
    int i = (span->from + fine) >> 3, end = (span->to + fine + 7) >> 3;
    if (i < 0) i = 0;
    if (end > 33) end = 33;
    span->from = (int16_t)(i * 8 - fine);
    span->to = (int16_t)(end * 8 - fine);
    uint16_t *at = AT(to, k->top, span->from);
    for (int tx = (h >> 3) + i; i < end; i++, tx++, at += 8) {
        const uint16_t *c = codes[tx & mask];
        if (!c) c = make_column(low, l, tx & mask);
        if (c == EMPTY) continue;
        if (!c) { obj.stop = 1; return o; }
        o = call(o, at, c);
    }
    return o;
}

#ifdef RACE_HOST
/* (The Falcon's: falcon/smkx_race.s) */
static int race_columns(const uint16_t **codes, uint16_t *at, int tx, int n, int mask, uint32_t ground)
{
    uint32_t regs[REGS] = {0, 0, 0, ground};
    uint16_t two[8], *o;
    for (; n; n--, tx++, at += 8) {
        const uint16_t *c = codes[tx & mask];
        if (!c) break;
        if (c == EMPTY) continue;
        o = call(two, at, c);
        *o = 0x4E75;
        race_run(two, regs);
    }
    return n;
}
#else
extern int race_columns(const uint16_t **codes, uint16_t *at, int tx, int n, int mask, uint32_t ground);
#endif

/* The same, but drawn at once: the way of the three layers behind the sprites */
static void draw_columns(Page *to, int low, int l, Span *span)
{
    const Sky *k = &sky[low];
    int h = part[low ? P_LOW_SKY : P_SKY].bgofs[k->bg[l] * 2] & 0x3FF, fine = h & 7, mask = k->wide[l] ? 63 : 31;
    int i = (span->from + fine) >> 3, end = (span->to + fine + 7) >> 3;
    if (i < 0) i = 0;
    if (end > 33) end = 33;
    span->from = (int16_t)(i * 8 - fine);
    span->to = (int16_t)(end * 8 - fine);
    uint16_t *at = AT(to, k->top, -fine);
    while (i < end) {
        int left = race_columns(column[low][l], at + i * 8, (h >> 3) + i, end - i, mask, backdrop);
        if (!left) return;
        i = end - left;
        if (!make_column(low, l, ((h >> 3) + i) & mask)) { obj.stop = 1; return; }
        race_flush();                      /* (the instruction cache may have what was there before) */
    }
}

static void draw_sky(Page *to, int low)
{
    const Part *p = &part[low ? P_LOW_SKY : P_SKY];
    const Sky *k = &sky[low];
    SkyState *s = &to->sky[low];
    int whole = !s->version || s->colours != sky_colours;
    for (int l = BACK; l <= FRONT; l++) {
        uint16_t h = p->bgofs[k->bg[l] * 2] & 0x3FF;
        whole |= s->h[l] != h;
        s->h[l] = h;
    }
    if (!whole && s->version != sky_version)
        for (int l = BACK; l <= FRONT; l++) {
            const uint32_t *t = stamp[low][l];
            for (int i = 0, tx = s->h[l] >> 3, x = -(s->h[l] & 7), mask = k->wide[l] ? 63 : 31; i < 33; i++, tx++, x += 8)
                if (t[tx & mask] > s->version) spoil(s, x, x + 8);
        }
    if (whole || !s->version) {
        s->nspans = 1;
        s->span[0] = (Span){0, PPU_W};
    }
    s->version = sky_version;
    s->colours = sky_colours;
    if (!s->nspans) return;
    /* What a layer draws beyond the span has the ones in front of it drawn again, too */
    for (int i = 0; i < s->nspans; i++)
        for (int l = BACK; l <= FRONT; l++) draw_columns(to, low, l, &s->span[i]);
    s->nspans = 0;
}

/* ---- Sprites ---------------------------------------------------------------------- */

static const uint8_t obj_size[8][2][2] = {
    {{8, 8}, {16, 16}}, {{8, 8}, {32, 32}}, {{8, 8}, {64, 64}}, {{16, 16}, {32, 32}},
    {{16, 16}, {64, 64}}, {{32, 32}, {64, 64}}, {{16, 32}, {32, 64}}, {{16, 32}, {32, 32}},
};

typedef struct { int16_t x, y; uint8_t w, h, chr, attr; int cut; } Sprite;   /* w, h in characters */
static Sprite sprite[128];
static int nsprites;

/* Characters the SNES leaves out: at most 32 sprites and 34 characters a row */
#define DROPS 1024
static struct { uint8_t row, sprite, columns; } drop[DROPS];
static int ndrops;

static int columns_of(const Sprite *s)
{
    int c = 0;
    for (int k = 0; k < s->w; k++) c += s->x + k * 8 > -8 && s->x + k * 8 < 256;
    return c;
}

static void find_drops(int top, int end)
{
    static int16_t n[PPU_H + 1], c[PPU_H + 1];
    int total = 0, sprites_here = 0, chars_here = 0;
    ndrops = 0;
    for (int i = 0; i < nsprites; i++) total += sprite[i].w;
    if (nsprites <= 32 && total <= 34) return;
    for (int r = top; r <= end; r++) n[r] = c[r] = 0;
    for (int i = 0; i < nsprites; i++) {
        const Sprite *s = &sprite[i];
        int a = s->y < top ? top : s->y, b = s->y + s->h * 8, k = columns_of(s);
        if (b > end) b = end;
        n[a]++; n[b]--;
        c[a] = (int16_t)(c[a] + k); c[b] = (int16_t)(c[b] - k);
    }
    for (int r = top; r < end; r++) {
        sprites_here += n[r];
        chars_here += c[r];
        if (sprites_here <= 32 && chars_here <= 34) continue;
        int in[128], m = 0, count = 0;
        for (int i = 0; i < nsprites; i++) if (r >= sprite[i].y && r < sprite[i].y + sprite[i].h * 8) in[m++] = i;
        for (int k = m - 1; k >= 0; k--) {
            Sprite *s = &sprite[in[k]];
            int columns = 0;
            for (int q = 0; q < s->w; q++) {
                if (s->x + q * 8 <= -8 || s->x + q * 8 >= 256) continue;
                if (k >= 32 || ++count > 34) columns |= 1 << q;
            }
            if (!columns) continue;
            if (ndrops == DROPS) { obj.stop = 1; return; }
            drop[ndrops].row = (uint8_t)r;
            drop[ndrops].sprite = (uint8_t)in[k];
            drop[ndrops++].columns = (uint8_t)columns;
            s->cut = 1;
        }
    }
}

/* A character for this picture alone, its colours in it: without some of its
 * rows, or behind the track, where that is not empty */
/* A row's line, for the sprites behind the track: they lie in a few rows and
 * ask for them again and again */
static uint32_t line_made[PPU_H];          /* the picture it is from */

static const PpuM7Line *line_of(int row)
{
    if (line_made[row] == picture) return &line7[row];
    line_made[row] = picture;
    return line_at(row);
}

/* The code for a character of which only some rows are drawn, for this
 * picture only */
static const uint16_t *cut_char(uint32_t at, int flip, int pal, int rows)
{
    static uint32_t image[16];
    const uint8_t *q = (const uint8_t *)image;
    if (slow_at > SLOW_UNITS - 256) { obj.stop = 1; return EMPTY; }
    uint16_t *start = slow + slow_at, *o = start;
    int gap = 0;
    decode(image, 2, at, 4, flip);
    for (int y = 0; y < 8; y++, gap += RACE_PITCH - 8) {
        if (!(rows >> y & 1)) { gap += 8; q += 8; continue; }
        for (int x = 0; x < 8; x++, q++) {
            if (!*q) { gap++; continue; }
            o = skip(o, gap);
            gap = 0;
            *o++ = 0x3CFC;                 /* move.w #colour,(a6)+ */
            *o++ = colour[pal + *q];
        }
    }
    *o++ = 0x4E75;
    slow_at = (uint32_t)(o - slow);
    return start;
}

/* And for one behind the track: where that has a texel, its colour comes
 * once more, over the sprites that were drawn before */
static const uint16_t *behind_char(uint32_t at, int flip, int pal, int x0, int y0, int rows)
{
    static uint32_t image[16];
    const uint32_t *four = image;
    if (slow_at > SLOW_UNITS - 256) { obj.stop = 1; return EMPTY; }
    uint16_t *start = slow + slow_at, *o = start;
    int gap = 0;
    decode(image, 2, at, 4, flip);
    for (int y = y0; y < y0 + 8; y++, rows >>= 1, four += 2) {
        if (!(rows & 1) || !(four[0] | four[1])) { gap += RACE_PITCH; continue; }
        const uint8_t *q = (const uint8_t *)four;
        if (!two && map_valid && y >= LOW) {                       /* on the course's map, which stands, they are known */
            const uint16_t *texel = map_word + (y - LOW) * PPU_W + x0;
            for (int x = x0; x < x0 + 8; x++, q++, texel++) {
                if (!*q || (unsigned)x > 255) { gap++; continue; }
                int t = *texel == NO_WORD ? 0 : shadow[*texel * 2 + 1];
                if (gap) { o = skip(o, gap); gap = 0; }
                *o++ = 0x3CFC;
                *o++ = colour[t ? t : pal + *q];
            }
        } else {
            const PpuM7Line *l = line_of(y);
            int32_t a = l->a, c = l->c, u = l->vx + x0 * a, v = l->vy + x0 * c;
            for (int x = x0; x < x0 + 8; x++, q++, u += a, v += c) {
                if (!*q || (unsigned)x > 255) { gap++; continue; }
                int t;
                if ((u | v) & ~0x3FFFF) {
                    t = ppu_m7_texel(shadow, l->sel, u, v);
                } else {
                    int tile = shadow[(v >> 3 & 0x7F00) + (u >> 10 & 0xFE)];
                    t = shadow[tile * 128 + (v >> 4 & 0x70) + (u >> 7 & 0xE) + 1];
                }
                if (gap) { o = skip(o, gap); gap = 0; }
                *o++ = 0x3CFC;
                *o++ = colour[t ? t : pal + *q];
            }
        }
        gap += RACE_PITCH - 8;
    }
    *o++ = 0x4E75;
    slow_at = (uint32_t)(o - slow);
    return start;
}

static inline uint16_t *load_palette(uint16_t *o, int q, int uses_fifth)
{
    if (q * 2 != obj.pal) {
        obj.pal = (int16_t)(q * 2);
        *o++ = 0x4CF9;                     /* movem.l the palette,d0-d7/a0-a5 */
        *o++ = 0x3FFF;
        o = u32(o, ADDRESS(obj_pal[q]));
    }
    if (uses_fifth && q * 2 != obj.fifth) {
        obj.fifth = (int16_t)(q * 2);
        *o++ = 0x23FC;                     /* move.l #,race_fifth */
        o = u32(o, obj.five[q]);
        o = u32(o, ADDRESS(&race_fifth));
    }
    return o;
}

typedef struct { int top, end, plane, low, map; uint32_t chars[2]; } Half;

/* A sprite character by character: at an edge, in the sky, behind the track,
 * cut, or of another size than 16 x 16 */
static uint16_t *pieces(uint16_t *o, Page *to, const Half *f, const Sprite *s)
{
    int flip = s->attr >> 6, prio = s->attr >> 4 & 3, q = s->attr >> 1 & 7;
    for (int cy = 0; cy < s->h; cy++) {
        int y = s->y + cy * 8, tr = (s->chr >> 4) + (flip & 2 ? s->h - 1 - cy : cy);
        if (y >= f->end || y + 8 <= f->top) continue;
        for (int cx = 0; cx < s->w; cx++) {
            int x = s->x + cx * 8, tc = (s->chr & 15) + (flip & 1 ? s->w - 1 - cx : cx), rows = 255;
            if (x <= -8 || x >= 256) continue;
            uint32_t at = (f->chars[s->attr & 1] + (uint32_t)((tr & 15) << 4 | (tc & 15)) * 16) & 0x7FFF;
            const uint16_t *c = obj_char(at, flip);
            if (c == EMPTY) continue;
            if (!c) { obj.stop = 1; return o; }
            if (y < f->plane && f->plane > f->top) {
                if (prio != 2) { obj.stop = 1; return o; }
                spoil(&to->sky[f->low], x, x + 8);
            }
            if (s->cut)
                for (int k = 0; k < ndrops; k++)
                    if (&sprite[drop[k].sprite] == s && drop[k].columns >> cx & 1 && drop[k].row >= y && drop[k].row < y + 8)
                        rows &= ~(1 << (drop[k].row - y));
            if (y < f->top) to->spill |= 1;
            if (y + 8 > f->end) to->spill |= f->low ? 2 : 1;
            if (rows != 255 || !prio) {
                if (!prio)                 /* only its rows on the track have a texel */
                    for (int k = 0; k < 8; k++) if (y + k < f->plane || y + k >= f->end) rows &= ~(1 << k);
                c = prio ? cut_char(at, flip, 128 + q * 16, rows) : behind_char(at, flip, 128 + q * 16, x, y, rows);
            } else {
                o = load_palette(o, q, c[-1] >> 15);
            }
            o = call(o, AT(to, y, x), c);
            if (f->map) {
                if (to->nspots == SPOTS) { obj.stop = 1; return o; }
                to->spot[to->nspots++] = (uint16_t)((y - TRACK_END + RACE_SPARE) * RACE_PITCH + x + RACE_PAD);
            }
        }
    }
    return o;
}

static int read_sprite(Sprite *s, const uint8_t *oam, int i, int obsel, int top, int end)
{
    const uint8_t *e = oam + i * 4;
    int b = oam[512 + (i >> 2)] >> (i & 3) * 2 & 3, w = obj_size[obsel >> 5][b >> 1][0], h = obj_size[obsel >> 5][b >> 1][1];
    int x = e[0] - (b & 1 ? 256 : 0), y = e[1];
    if (y + h > 256) y -= 256;
    if (y >= end || y + h <= top || x <= -w) return 0;
    *s = (Sprite){(int16_t)x, (int16_t)y, (uint8_t)(w >> 3), (uint8_t)(h >> 3), e[2], e[3], 0};
    return 1;
}

static Half half;
static Page *half_page;
static int half_obsel;

/* What race_objects leaves to C: a sprite that is not simply drawn whole, and
 * a code that is not there */
uint32_t race_special(uint16_t *o, uint32_t i)
{
    Sprite s;
    if (!read_sprite(&s, obj.oam, (int)i, half_obsel, half.top, half.end)) return ADDRESS(o);
    int k = columns_of(&s);
    obj.singles += k == 1;
    obj.rows->load[s.y < 0 ? 0 : s.y] += (int8_t)k;
    obj.rows->load[s.y + s.h * 8] -= (int8_t)k;
    return ADDRESS(pieces(o, half_page, &half, &s));
}

uint32_t race_make(uint32_t index, uint32_t is16)            /* flip << 11 | VRAM word / 16 */
{
    const uint16_t *c = is16 ? make_sprite(&obj.codes[index], (index & 2047) << 4, (int)(index >> 11), 2, half.map)
                             : obj_char((index & 2047) << 4, (int)(index >> 11));
    if (!c) obj.stop = 1;
    return ADDRESS(c);
}

#ifdef RACE_HOST
/* The sprites of a half into the list, the last first. (The Falcon's: smkx_race.s) */
static void race_objects(Objects *o)
{
    for (int i = 127; i >= 0 && !o->stop; i--) {
        const uint8_t *e = o->oam + i * 4;
        int y = e[1], b = o->oam[512 + (i >> 2)] >> (i & 3) * 2 & 3, x = e[0] - (b & 1 ? 256 : 0), attr = e[3];
        if ((uint8_t)(y - o->first) >= o->span || x <= (b & 2 ? -16 : -8)) continue;
        if ((uint8_t)(y - o->least) > o->range || (b & 2 && (x < -8 || x > 248)) || !(attr & 0x30)) {
            o->out = POINTER(race_special(o->out, (uint32_t)i));
            continue;
        }
        uint32_t index = (uint32_t)(attr & 0xC0) << 5 | ((o->base[attr & 1] + (uint32_t)e[2]) & 2047);
        const uint16_t *c = (b & 2 ? o->codes : o->small)[index];
        if (!c) c = POINTER(race_make(index, b & 2));
        if (o->stop) return;
        o->singles += !(b & 2);            /* (one without a pixel counts, too) */
        o->rows->load[y] += b & 2 ? 2 : 1;
        o->rows->load[y + (b & 2 ? 16 : 8)] -= b & 2 ? 2 : 1;
        if (c == EMPTY) continue;
        o->out = load_palette(o->out, attr >> 1 & 7, c[-1] >> 15);
        uint16_t *at = (uint16_t *)POINTER(o->rows->row[y]) + x;
        o->out = call(o->out, at, c);
        if (o->spots) *o->spots++ = (Spot){ADDRESS(at), ADDRESS(c)};
    }
}
#endif

/* The sprites of the upper or the lower half */
static uint16_t *sprites(uint16_t *o, Page *to, int low)
{
    const Part *p = &part[low ? P_LOW : P_TRACK];
    int obsel = p->r[1], most = obj_size[obsel >> 5][0][1];
    if (obj_size[obsel >> 5][1][1] > most) most = obj_size[obsel >> 5][1][1];
    half = (Half){low ? LOW : 0, low ? LOW_END : TRACK_END, low ? two ? LOW_SKY_END : LOW : SKY_END, low, low && !two, {0, 0}};
    half.chars[0] = (uint32_t)(obsel & 7) << 13;
    half.chars[1] = half.chars[0] + ((uint32_t)((obsel >> 3 & 3) + 1) << 12);
    half_page = to;
    half_obsel = obsel;
    obj.singles = 0;
    obj.small = obj_code[0];
    obj.oam = p->oam;
    obj.codes = obj16_code[low][0];
    obj.rows = &to->rows;
    obj.out = o;
    obj.spots = half.map ? to->whole : 0;
    obj.base[0] = (uint16_t)(half.chars[0] >> 4);
    obj.base[1] = (uint16_t)(half.chars[1] >> 4);
    obj.first = (uint8_t)(half.top - most + 1);
    obj.span = (uint8_t)(half.end - half.top + most - 1);
    /* A sprite may run into the blank rows, but not out of them */
    obj.least = (uint8_t)(low ? two ? LOW_SKY_END : TRACK_END : SKY_END);
    obj.range = (uint8_t)((low ? PPU_H + RACE_SPARE - 16 : LOW - 16) - obj.least);
    obj.pal = obj.fifth = -1;
    for (int i = 0; i < 8; i++) obj.pals[i] = obj_pal[i];
    if (obsel >> 5) {
        for (int i = 127; i >= 0 && !obj.stop; i--) obj.out = POINTER(race_special(obj.out, (uint32_t)i));
    } else {
        race_objects(&obj);
    }
    /* How full are the rows? */
    int8_t *load = to->rows.load;
    int n = 0, fullest = 0, row = low ? half.top - most + 1 : 0;
    for (; row < half.end; row++) {
        if (!(row & 3) && row + 4 <= half.end && !*(const uint32_t *)(const void *)(load + row) &&
            (!n || row + 4 <= TRACK_END || row >= LOW)) {
            row += 3;                      /* (nothing changes in four rows) */
            continue;
        }
        n += load[row];
        load[row] = 0;
        if (n > fullest) fullest = n;
        if (n && low && row >= TRACK_END && row < LOW) to->spill |= 1;
    }
    if (n + load[row]) to->spill |= low ? 2 : 1;
    for (; row < half.end + 64; row++) load[row] = 0;
    if (!obj.stop && (fullest > 34 || (fullest > 32 && obj.singles > 30))) {
        nsprites = 0;
        for (int i = 0; i < 128; i++) nsprites += read_sprite(&sprite[nsprites], obj.oam, i, obsel, half.top, half.end);
        find_drops(half.top, half.end);
        if (ndrops) {                      /* once more, without the characters that are too many */
            obj.out = o;
            obj.pal = obj.fifth = -1;
            if (half.map) { obj.spots = to->whole; to->nspots = 0; }
            for (int i = nsprites - 1; i >= 0 && !obj.stop; i--) obj.out = pieces(obj.out, to, &half, &sprite[i]);
        }
    }
    if (half.map) to->nwhole = (int)(obj.spots - to->whole);
    o = obj.out;
    if (half.plane > half.top && to->sky[low].nspans) {            /* BG2 goes in front of the sprites in the sky */
        Span whole = {0, PPU_W};
        o = columns(o, to, low, OVER, &whole);
    }
    return o;
}

/* ---- Pictures ------------------------------------------------------------------------ */

static int active, busy, failures, deaths;
static uint32_t ordered_at;

/* The rows of a half for the DSP as the game's registers have them: it works
 * out the coordinates and where a row leaves the course */
#define BLOCK 0x101
static void put_rows(const Part *p, const uint16_t *to, int row, int end)
{
    put(0);
    put(ADDRESS(to) >> 16 << 8);
    put((ADDRESS(to) & 0xFFFF) << 8);
    put(BLOCK);
    put((uint32_t)(end - row));
    put((uint32_t)plane_h(p) << 13);
    put((uint32_t)plane_v(p) << 13);
    put((uint32_t)(row + 1) << 13);
    put((uint32_t)sext13(p->x0) << 6);
    put((uint32_t)sext13(p->y0) << 6);
    const uint8_t *a = p->m[0], *b = p->m[1], *c = p->m[2], *d = p->m[3];
    for (int n = end - row; n--; a += 2, b += 2, c += 2, d += 2) {
        put_swapped(a);
        put_swapped(b);
        put_swapped(c);
        put_swapped(d);
    }
}
#define BLOCK_WORDS(rows) (10 + 4 * (uint32_t)(rows))

/* The same with the coordinates worked out here, for what the DSP does not
 * know: a course that is flipped, or repeats itself */
static int order_rows(const uint16_t *to, int row, int end)
{
    uint32_t *w = words + nwords;
    *w++ = 0;
    *w++ = ADDRESS(to) >> 16 << 8;
    *w++ = (ADDRESS(to) & 0xFFFF) << 8;
    for (; row < end; row++) {
        const PpuM7Line *l = line_at(row);
        int32_t u1 = l->vx + 255 * l->a, v1 = l->vy + 255 * l->c;
        if (w > words + DSP_ROWS_MAX - 8) return 0;
        if (!((l->vx | l->vy | u1 | v1) & ~0x3FFFF)) {
            *w++ = 1;
            *w++ = M7_INSIDE;
            *w++ = PPU_W;
            *w++ = (uint32_t)l->vx;
            *w++ = (uint32_t)l->vy;
            *w++ = (uint32_t)l->a;
            *w++ = (uint32_t)l->c;
            continue;
        }
        static M7Seg seg[M7_MAX_SEGS];
        int n = m7_plan(l, seg);
        if (w + 1 + n * 6 + 1 > words + DSP_ROWS_MAX) return 0;
        *w++ = (uint32_t)n;
        for (int i = 0; i < n; i++) {
            *w++ = seg[i].kind;
            *w++ = seg[i].count;
            if (seg[i].kind == M7_FILL) continue;
            *w++ = (uint32_t)seg[i].u;
            *w++ = (uint32_t)seg[i].v;
            *w++ = (uint32_t)seg[i].du;
            *w++ = (uint32_t)seg[i].dv;
        }
    }
    nwords = (uint32_t)(w - words);
    return 1;
}

/* Is the lower half the map that clean has? 0: no, and it moves, so that the
 * DSP draws it like a track; 1: yes. A map that stands still for a second
 * frame is made. */
static int map_stands(void)
{
    const Part *p = &part[P_LOW];
    int same = map_part.r[0x1A] == p->r[0x1A] && map_part.m7ofs[0] == p->m7ofs[0] && map_part.m7ofs[1] == p->m7ofs[1] &&
               map_part.x0 == p->x0 && map_part.y0 == p->y0;
    for (int i = 0; i < 4; i++) {
        const uint32_t *a = (const uint32_t *)(const void *)p->m[i];
        uint32_t *b = (uint32_t *)(void *)map_mat[i];
        for (int k = 0; k < MAP_ROWS / 2; k++) if (a[k] != b[k]) { b[k] = a[k]; same = 0; }
        const uint8_t *e = p->m[i] + MAP_ROWS * 2 - 2, *g = map_mat[i] + MAP_ROWS * 2 - 2;
        if (e[0] != g[0] || e[1] != g[1]) { map_mat[i][MAP_ROWS * 2 - 2] = e[0]; map_mat[i][MAP_ROWS * 2 - 1] = e[1]; same = 0; }
    }
    if (same && map_valid) return 1;
    map_valid = 0;
    map_part = *p;
    for (int k = 0; same && k < MAP_ROWS * 2; k++) same = !p->m[2][k];
    if (!same) return 0;
    map_make();
    return 1;
}

/* A picture of the frame walk() has read: 0 if it cannot be drawn */
static int start_picture(const PpuInput *in)
{
    Page *p = &page[next_page];
    uint32_t t = prof_now();
    obj.stop = 0;
    slow_at = 0;
    picture++;
    heap_clear();
    uint32_t heap = heap_total;
    static int players2;
    if (two != players2) {                 /* the lower half's sprites restore the map, or they do not */
        for (int f = 0; f < 4; f++)
            for (int i = 0; i < 2048; i++) obj16_code[1][f][i] = 0;
        players2 = two;
    }
    take_colours(in, take_vram(0));
    SINCE(RACE_T_INPUT, t);
    t = prof_now();
    if (!set_sky(0) || (two && !set_sky(1))) return 0;
    int map = !two && map_stands();
    if (two || !map) p->map = 0;
    if (two) map_valid = 0;
    const Part *up = &part[P_TRACK], *down = &part[P_LOW];
    int low = two ? LOW_SKY_END : LOW;
    if (up->r[0x1A] == 0xC0 && down->r[0x1A] == 0xC0) {
        race_record(code, sizeof code);
        put(14);
        put(BLOCK_WORDS(TRACK_END - SKY_END) + (map ? 0 : BLOCK_WORDS(LOW_END - low)) + 1);
        put_rows(up, AT(p, SKY_END, 0), SKY_END, TRACK_END);
        if (!map) put_rows(down, AT(p, low, 0), low, LOW_END);
        put(0xFFFFFF);
    } else {
        nwords = 0;
        if (!order_rows(AT(p, SKY_END, 0), SKY_END, TRACK_END) ||
            (!map && !order_rows(AT(p, low, 0), low, LOW_END))) return 0;
        words[nwords++] = 0xFFFFFF;
        order_code();
    }
    ordered_at = prof_now();
    busy = 1;
    SINCE(RACE_T_ORDER, t);
    t = prof_now();
    draw_sky(p, 0);
    if (two) draw_sky(p, 1);
    else p->sky[1].version = 0;
    SINCE(RACE_T_SKY, t);
    t = prof_now();
    if (map) put_map(p);
    p->nspots = p->nwhole = 0;
    p->heap = heap;
    uint16_t *o = sprites(list, p, 0);
    if (!obj.stop) o = sprites(o, p, 1);
    *o = 0x4E75;
    if (obj.stop) p->sky[0].version = p->sky[1].version = p->map = 0;
    SINCE(RACE_T_SPRITES, t);
    return 1;
}

/* The DSP has answered: 1 if the picture is up */
static int finish_picture(void)
{
    Page *p = &page[next_page];
    int32_t units = answer();
    busy = 0;
    if (dead || !code_is_whole(units)) {
        COUNT(RACE_LOST);
        if (dead || ++failures > 8) dead = 1;
        return 0;
    }
    failures = 0;
    if (obj.stop) return 0;
    uint32_t t = prof_now();
    race_run(code + 1, track_regs);          /* (behind the padding) */
    SINCE(RACE_T_TRACK, t);
    t = prof_now();
    race_run(list, track_regs);
    if (p->spill & 1) clear_rows(p, TRACK_END, LOW);
    if (p->spill & 2) clear_rows(p, LOW_END, PPU_H);
    p->spill = 0;
    SINCE(RACE_T_LIST, t);
    race_show(p->base);
    shown_page = next_page;
    next_page = next_page == PAGES - 1 ? 0 : next_page + 1;
    COUNT(RACE_PICTURES);
    return 1;
}

/* 0: nothing in the works, or it came to nothing; 1: up; 2: not yet */
static int poll(void)
{
    if (!busy) return 0;
    if (HP_ANSWER) return finish_picture();
    if (prof_now() - ordered_at < WAIT) return 2;
    COUNT(RACE_TIMEOUTS);
    race_recorded();
    busy = 0;
    dead = 1;
    return 0;
}

int smkx_race_active(void) { return active; }
const uint16_t *smkx_race_page(void) { return page[shown_page].base; }
int smkx_race_poll(void) { return active && poll() == 1; }

#ifndef SMKX_RACE_EVERY
#define SMKX_RACE_EVERY 1                    /* pictures: one of so many steps of the game */
#endif

static int off;                            /* the DSP or the link failed: the other renderer from now on */

static int leave(void)
{
    if (busy) race_recorded();
    race_clock(0);
    active = busy = 0;
    smkx_m7_stale = 1;
    COUNT(RACE_LEFT);
    return -1;
}

static int enter(const PpuInput *in)
{
    uint32_t t = prof_now();
    COUNT(RACE_ENTERED);
    active = 1;
    if (!dsp_start()) { off = 1; return 0; }
    open_pages();
    map_valid = failures = 0;
    map_part.x0 = 0x7FFF;
    for (int i = 0; i < 256; i++) cgram[i] = ((const uint16_t *)(const void *)in->cgram)[i];
    take_colours(in, take_vram(1));
    SINCE(RACE_T_ENTER, t);
    return !dead;
}

#define PATIENCE 8                         /* frames left out before the other renderer takes over */
#define PAUSE 25                           /* race frames that it then keeps at least */

int smkx_race_render(const PpuInput *in, int sync)
{
    static int others, pause, step;
    int up = 0;
    if (off) return -1;
    if (active) {
        int r;
        while ((r = poll()) == 2 && sync) {}
        if (r == 2) return 5;
        up = r == 1 ? 4 : 5;
        if (dead) {                        /* once more from the start, but not for ever */
            pause = 0;
            if (++deaths > 3) off = 1;
            return leave();
        }
        if (++step < SMKX_RACE_EVERY && !sync) return up;
        step = 0;
    }
    uint32_t t = prof_now();
    int race = walk(in);
    SINCE(RACE_T_WALK, t);
    if (!race) {
        if (!active) return -1;
        COUNT(RACE_REFUSED);
        if (++others < PATIENCE && !(in->io[0x100] & 0x80) && !sync) return up;
        return leave();
    }
    if (!active) {
        if (pause) { pause--; return -1; }
        others = 0;
        if (!enter(in)) return leave();
        up = 5;
    }
    if (!start_picture(in)) { obj.stop = 1; busy = 0; }
    if (obj.stop) {
        COUNT(RACE_REFUSED);
        if (++others >= PATIENCE || sync) {
            pause = PAUSE;
            return leave();
        }
        return up;
    }
    others = 0;
    if (!sync) return up;
    int r;
    while ((r = poll()) == 2) {}
    return r == 1 ? 4 : leave();
}
