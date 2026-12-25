/* s2_pic.c: stage 2's pictures, the 68030's part.  True colour, 256 x 224.
 *
 * One background layer is "locked": a clean bitmap holds it alone, and the page
 * shows it with everything else on top.  The window moves over both with the
 * layer's scroll, so scrolling costs a column of new tiles now and then.  A
 * bitmap line is 512 pixels long and simply runs on into the next one.
 *
 * Everything else is the DSP's (falcon/dsp/s2obj.asm): sprites, the walker's
 * head, the status line, what hides what, and what of it differs from the
 * picture before.  It answers with a list of runs, which falcon/s2_walk.s
 * carries out on the one page, ahead of the beam.
 *
 * This side only follows events: VRAM tiles changed (the runtime marks them as it
 * writes), pens changed, the window reaching a new column.  A picture without
 * any costs a look at the flags. */
#include "s2_pic.h"
#include "s2_dsp.h"

struct s2p_stat s2p_stat;
u32 s2p_left_out;
u8 *s2p_origin;

#ifdef __m68k__
#define PUT16(p, v) (*(u16 *)(p) = (u16)(v))
#else
static void PUT16(void *p, u32 v) { u8 *b = p; b[0] = (u8)(v >> 8); b[1] = (u8)v; }
#endif
#define VW(a) (vr[a] | vr[(a) + 1] << 8)  /* a VRAM word at byte address a */

#define STAGE __attribute__((noinline)) static  /* (its own line in a profile) */

static const struct s2p_in *cur;
static const u8 *vr;            /* the SNES's VRAM: nothing writes it during a picture */
static u8 *clean, *page;
static s32 wx, wy;              /* the window's top left corner in the bitmaps (pixels) */
static s32 lock_h, lock_v;      /* the locked layer's scroll it stands for */
static int lock;                /* 0: BG1, 1: BG2 */
static const struct s2_band *lb;/* the band the locked layer is read with */
static u32 picture;
s32 s2p_shift;                  /* the window's place has moved by so many bytes: before this picture's list is walked, */
u8 *s2p_shift_from;             /* the page's window from here on (S2D_ROW pixels, 224 rows) must be copied there */
static s32 was_x, was_y;        /* the last picture's window */
static int all_new;             /* nothing on the page is right */
static int repaint;             /* the cells are, their colours are not */
static int lazy;                /* set_cell does not draw: a repaint follows */
static int mute;                /* mixed_cell does not tell the DSP: it has moved its lines itself */
static int headed;              /* the DSP has the walker's head's code in, not the second layer's */

/* The clean bitmap: which cells it holds, and what of */
#define EMPTY 0x10000           /* cell: backdrop only */
#define MIXED 0x20000           /* cell: made of pieces (mix) */
#define NOTHING 0xFFFFFFFFu
#define IS_MIXED(e) (((e) & (MIXED | EMPTY)) == MIXED)
static s32 cc0, cc1, cr0, cr1;  /* valid cells */
static u32 cell[S2_LINES / 8][64];      /* the map entry, or EMPTY; bits 20-23: where the layer stops inside the cell */
static u8 used[2048];           /* cells that show a tile (counts up to 255) */

/* ---- colours ---------------------------------------------------------- */

static u16 pal555[256];
static u8 live[256];            /* the game cycles it: only the cells that use it are redrawn */
static u16 livemask[16];
static u8 old_bright;
#define SHADES 48              /* (the flash at the walker's end has 31 greys, and none may be made anew for each picture) */
static u8 shade_rgb[SHADES][3];
static int nshade = 1;
static u8 back_shaded, lay_shaded, shades_for;  /* the backdrop, the locked layer takes the fixed colour */
static u16 shadepal[SHADES][128];
static u8 shade_ok[SHADES];
static u8 cshade[S2_LINES];
static s32 one_shade = -1;      /* what all of cshade is, or -1 */

/* The DSP's pens with a fixed colour that is the same on all rows, dsp_shade: bit 0 pens 0-31 (BG3), 1 32-127
 * (the second layer or the head), 2 192-255 (sprites; the SNES leaves those with 128-191 alone) */
static u8 dsp_bits, dsp_shade[3];
static u8 dsp_lined;            /* or one that changes from row to row, pens 192-255 only (S2D_SHADE) */
static u8 all_again;            /* the DSP is to send all of the picture */
static const u8 *pen_shade(int i) { return dsp_bits & (i < 32 ? 1 : i < 128 ? 2 : i < 192 ? 0 : 4) ? dsp_shade : 0; }

static u32 rgb565(u32 r, u32 g, u32 b) { return r << 11 | g << 6 | (g >> 4) << 5 | b; }

static u32 dim(u32 c, const u8 *f)      /* a CGRAM colour with a shade's fixed colour and the brightness */
{
    if (!f && old_bright == 15) return rgb565(c & 31, c >> 5 & 31, c >> 10 & 31);
    s32 v[3] = {(s32)(c & 31), (s32)(c >> 5 & 31), (s32)(c >> 10 & 31)};
    for (int k = 0; k < 3; k++) {
        if (f) {
            v[k] += f[k] & 0x80 ? -(f[k] & 31) : f[k] & 31;
            v[k] = v[k] < 0 ? 0 : v[k] > 31 ? 31 : v[k];
        }
        if (old_bright < 15) v[k] = old_bright ? v[k] * (old_bright + 1) >> 4 : 0;
    }
    return rgb565((u32)v[0], (u32)v[1], (u32)v[2]);
}
/* The same for many colours with one f: what each component's 32 levels give */
static u16 lev[3][32];
static void levels(const u8 *f)
{
    static u32 known = ~0u;
    u32 key = (f ? f[0] | (u32)f[1] << 8 | (u32)f[2] << 16 : 0) | (u32)old_bright << 24;
    if (key == known) return;
    known = key;
    for (u32 v = 0; v < 32; v++) {
        u32 c = dim(v | v << 5 | v << 10, f);
        lev[0][v] = (u16)(c & 0xF800); lev[1][v] = (u16)(c & 0x07E0); lev[2][v] = (u16)(c & 0x001F);
    }
}
static u32 dimmed(u32 c) { return (u32)(lev[0][c & 31] | lev[1][c >> 5 & 31] | lev[2][c >> 10 & 31]); }
/* The background's pens under shade s; every palette's pen 0 is the backdrop's */
static const u16 *shade_table(int s)
{
    if (!shade_ok[s]) {
        u32 back = dim(pal555[0], s && back_shaded ? shade_rgb[s] : 0);
        levels(s && lay_shaded ? shade_rgb[s] : 0);
        for (int i = 0; i < 128; i++)
            PUT16(&shadepal[s][i], i & 15 ? dimmed(pal555[i]) : back);
        shade_ok[s] = 1;
    }
    return shadepal[s];
}

/* ---- tiles ------------------------------------------------------------ */

static u32 spread[256];         /* 8 bits as 8 nibbles, leftmost pixel on top */
static u16 penuse[2048];        /* pens of a 4-plane tile */
static u8 tile_is[2048];        /* what is known of it: 0 nothing, or bit 0 and bit 1: not blank, bit 2: penuse */
static u8 high_seen;            /* somebody asked about a tile or cell from HIGH on */
#define HIGH 0x600              /* the sprites' tiles: the DSP's */

static u32 row4(u32 t, int y)
{
    const u8 *p = vr + t * 32 + y * 2;
    return spread[p[0]] | spread[p[1]] << 1 | spread[p[16]] << 2 | spread[p[17]] << 3;
}
static int blank(u32 t)
{
    if (!tile_is[t]) {
        const u32 *q = (const u32 *)(vr + t * 32);
        tile_is[t] = q[0] | q[1] | q[2] | q[3] | q[4] | q[5] | q[6] | q[7] ? 3 : 1;
        if (t >= HIGH) high_seen = 1;
    }
    return !(tile_is[t] & 2);
}
static u32 pens_used(u32 t)
{
    if (blank(t))
        return 1;
    if (!(tile_is[t] & 4)) {
        u32 m = 0, was = 0;
        for (int y = 0; y < 8; y++) {
            u32 v = row4(t, y);
            if (v == was && y) continue;
            was = v;
            for (int i = 0; i < 8; i++, v >>= 4) m |= 1u << (v & 15);
        }
        penuse[t] = (u16)m;
        tile_is[t] |= 4;
    }
    return penuse[t];
}

/* ---- the locked layer ---------------------------------------------------- */

/* The picture's rows: same: the layer is shown with lb's scroll; its map may be another one, and
 * other rows of it (dty).  cols: in mode 2 BG3's map has heights for its columns: those that
 * are not at the layer's own are left empty here and go to the DSP as the second layer */
static struct part { s16 y0, y1, same, dty; u8 sc, cols, fine; } parts[S2_BANDS];
static int nparts, any_fine;    /* fine: and so many lines further on; any_fine: some part is, or was: at every
                                 * eighth line of the wall's way the ceiling is at whole cells for one picture */
static u8 stale[S2_LINES];      /* lines of rows in pieces that are not drawn yet (nor has the DSP their masks) */
static struct part old_parts[S2_BANDS];         /* the last picture's, if it had such a part, and its window's top */
static int old_nparts;
static s32 old_wy;

/* Rows of cells with more than one row of the map in them, since a part's lines are not at the cells'
 * edges (the wall of stage 2 goes up and down between a ceiling and a floor that stay), in pieces: lines
 * y0 to y1 - 1 of the cell show line y + off of the map's row r + ty; layer 0: they are backdrop */
struct piece { signed char y0, y1, off; u8 layer, sc, cols; s16 ty; };
struct mixed { int n; struct piece p[4]; };
static struct mixed mix[S2_LINES / 8];
static const struct mixed *mix_now;                     /* what row_kind() has found */
static u32 window;              /* counts place_window: rows' kinds are kept from one to the next */
static u32 mixe[S2_LINES / 8][4][64];                   /* the pieces' map entries, EMPTY without */
static u8 moved[64];            /* map columns that are elsewhere */
static s32 behind[2];           /* rows before and from which on all of them are */

static u32 map_at(u32 sc, u32 tx, u32 ty)       /* where a map entry is (byte address) */
{
    u32 a = (sc & 0xFC) << 9;
    a += ((ty & 31) << 5 | (tx & 31)) << 1;
    if (sc & 1 && tx & 32) a += 0x800;
    if (sc & 2 && ty & 32) a += sc & 1 ? 0x1000 : 0x800;
    return a & 0xFFFF;
}
static u32 map_entry(u32 sc, u32 tx, u32 ty) { u32 a = map_at(sc, tx, ty); return VW(a); }
static u32 tile_base;                   /* the locked layer's (place_window) */
static u32 tile_of(u32 e) { return (tile_base + (e & 0x3FF)) & 2047; }

/* Cells with a live pen */
#define LIVES 512
static struct { u8 r, c; u16 pens; u8 pal; } lives[LIVES];
static int nlives;
static u32 inlive[S2_LINES / 8][2];     /* the cells that are among them */
static void live_gone(s32 r, s32 c)
{
    for (int i = nlives; i-- > 0;)
        if (lives[i].r == r && lives[i].c == (c & 63)) lives[i] = lives[--nlives];
    inlive[r][c >> 5 & 1] &= ~(1u << (c & 31));
}

/* n rows of a tile: row k's planes 0, 1 at t[k step], planes 2, 3 16 bytes on; col: what
 * its 16 pens look like, plane: four tables of a plane's bits as nibbles */
#ifdef __m68k__
void s2_rows(u16 *o, const u8 *t, const u16 *col, const u32 *plane, s32 step, s32 n);   /* falcon/s2_walk.s */
void s2_fill(u16 *o, u32 colour);       /* eight rows of eight pixels */
void s2_move(u8 *to, const u8 *from, u32 longs, u32 rows, s32 pitch);  /* rows of long words */
/* line y (0-7) of the n cells from column c on; row: 64 of them */
void s2_line(u16 *o, const u32 *row, u32 c, u32 n, const u8 *vram, u32 y, const u16 *tab, const u32 *plane, u32 base);
void s2_fill_line(u16 *o, u32 colour, u32 n);  /* n x 8 pixels */
void s2_dsp_cell(u32 col, u32 row, u32 flips, const u8 *tile);  /* S2D_CELL */
#else
void s2_move(u8 *to, const u8 *from, u32 longs, u32 rows, s32 pitch)
{
    for (; rows--; to += pitch, from += pitch) for (u32 i = 0; i < longs * 4; i++) to[i] = from[i];
}
static void s2_fill(u16 *o, u32 colour)
{
    for (int y = 0; y < 8; y++, o += S2_PITCH / 2)
        for (int x = 0; x < 8; x++) o[x] = (u16)colour;
}
static void s2_fill_line(u16 *o, u32 colour, u32 n) { for (n *= 8; n--;) *o++ = (u16)colour; }
static void s2_dsp_cell(u32 col, u32 row, u32 flips, const u8 *tile)
{
    s2_dsp_put(S2D_CELL);
    s2_dsp_put(col);
    s2_dsp_put(row);
    s2_dsp_put(flips);
    s2_dsp_words(tile, 16);
}
static void s2_rows(u16 *o, const u8 *t, const u16 *col, const u32 *plane, s32 step, s32 n)
{
    for (; n--; o += S2_PITCH / 2, t += step) {
        u32 v = plane[t[0]] | plane[256 + t[1]] | plane[512 + t[16]] | plane[768 + t[17]];
        for (int x = 0; x < 8; x++, v <<= 4) o[x] = col[v >> 28];
    }
}
static void s2_line(u16 *o, const u32 *row, u32 c, u32 n, const u8 *vram, u32 y, const u16 *tab, const u32 *plane, u32 base)
{
    for (; n--; c++, o += 8) {
        u32 e = row[c & 63];
        static const u8 none[32];
        const u8 *t = e & EMPTY ? none : vram + ((base + (e & 0x3FF)) & 2047) * 32 + (e & 0x8000 ? 7 - y : y) * 2;
        s2_rows(o, t, tab + (e & EMPTY ? 0 : e >> 6 & 0x70), plane + (e >> 14 & 1) * 1024, 2, 1);
    }
}
#endif
static u32 planes[2][4][256];           /* as they are, and mirrored */
static void draw_lines(s32 c, s32 r, u32 e, int y0, int y1, int off)    /* line y shows the tile's y + off */
{
    static const u8 none[32] __attribute__((aligned(4)));
    const u32 *plane = planes[e >> 14 & 1][0];
    const u8 *t = none, *sh = cshade + r * 8;
    u32 pal = 0;
    s32 step = e & EMPTY ? 0 : 2;
    if (!(e & EMPTY)) {
        t = vr + tile_of(e) * 32;
        pal = e >> 6 & 0x70;
        if (e & 0x8000) { t += 14; step = -2; }
        t += off * step;
    }
    u16 *o = (u16 *)(clean + r * 8 * S2_PITCH + c * 16);
    if (y1 - y0 == 8 && (one_shade >= 0 || (((const u32 *)sh)[0] == ((const u32 *)sh)[1] && ((const u32 *)sh)[0] == sh[0] * 0x01010101u))) {
        s2_rows(o, t, shade_table(sh[0]) + pal, plane, step, 8);
        return;
    }
    for (int y = y0, k; y < y1; y = k) {
        for (k = y + 1; k < y1 && sh[k] == sh[y]; k++) ;
        s2_rows(o + y * (S2_PITCH / 2), t + y * step, shade_table(sh[y]) + pal, plane, step, k - y);
    }
}

/* What the cells of row r have in common: 0, EMPTY, or bits 20-23 k and bit 24: only the
 * lines above k (1) or from k on (0) are the layer's, the rest is backdrop.  *q: whose map it is.
 * (Two parts of the layer that meet a line off a cell's edge meet at the edge.) */
static u32 kind_fine(s32 r, struct mixed *m, const struct part **q)
{
    s32 y = (r << 3) - wy;
    const struct part *of[4] = {parts, parts, parts, parts};
    int p = 0;
    m->n = 0;
    for (int l = 0; l < 8;) {
        s32 at = y + l < 0 ? 0 : y + l > 223 ? 223 : y + l;
        while (p < nparts - 1 && parts[p].y1 <= at) p++;
        const struct part *g = &parts[p];
        int end = p < nparts - 1 && g->y1 - y < 8 ? g->y1 - y : 8, next = g->same && l + g->fine >= 8;
        if (g->same && !next && end + g->fine > 8) end = 8 - g->fine;
        struct piece w = {.y0 = (signed char)l, .y1 = (signed char)end, .layer = (u8)g->same};
        if (g->same) {
            w.off = (signed char)(g->fine - (next ? 8 : 0));
            w.ty = (s16)(g->dty + next);
            w.sc = g->sc;
            w.cols = g->cols;
        }
        struct piece *o = &m->p[m->n - 1];
        if (m->n && o->layer == w.layer && o->off == w.off && o->ty == w.ty && o->sc == w.sc && o->cols == w.cols) o->y1 = w.y1;
        else if (m->n == 4) { s2p_stat.unsupported |= 32; o->y1 = 8; break; }
        else { of[m->n] = g; m->p[m->n++] = w; }
        l = end;
    }
    const struct piece *a = &m->p[0], *b = &m->p[1];
    *q = of[0];
    if (m->n == 1 && !a->layer) return EMPTY;
    if (m->n == 1) return a->ty ? MIXED : 0;    /* (a whole cell is never at an offset, but it may have been) */
    if (m->n == 2 && a->layer != b->layer && !(a->layer ? a : b)->off && !(a->layer ? a : b)->ty && (a->layer ? a : b)->ty == of[!a->layer]->dty) {
        *q = of[!a->layer];
        return (u32)a->y1 << 20 | (u32)a->layer << 24;
    }
    return MIXED;
}
static u32 row_kind_fine(s32 r, const struct part **q)  /* (it is asked for up to four times a picture) */
{
    static struct known { u32 kind, window; const struct part *q; struct mixed m; } known[S2_LINES / 8];
    struct known *k = &known[r];
    if (k->window != window) {
        k->window = window;
        k->kind = kind_fine(r, &k->m, &k->q);
    }
    mix_now = &k->m;
    *q = k->q;
    return k->kind;
}
static u32 row_kind(s32 r, const struct part **q)
{
    if (any_fine) return row_kind_fine(r, q);
    s32 y = (r << 3) - wy, y0 = y < 0 ? 0 : y, y1 = y > 216 ? 224 : y + 8;
    int p = 0;
    while (p < nparts - 1 && parts[p].y1 <= y0 + (parts[p].same & parts[p + 1].same)) p++;
    *q = &parts[p];
    if (parts[p].y1 < y1 && parts[p].same != parts[p + 1].same) {
        if (!parts[p].same) ++*q;
        return (u32)(parts[p].y1 - y) << 20 | (u32)parts[p].same << 24;
    }
    return parts[p].same ? 0 : EMPTY;
}
static void draw_cell(s32 c, s32 r, u32 e)
{
    int k = e >> 20 & 15;
    s2p_stat.cells++;
    if (IS_MIXED(e)) {
        for (int i = 0; i < mix[r].n; i++)
            draw_lines(c, r, mixe[r][i][c & 63], mix[r].p[i].y0, mix[r].p[i].y1, mix[r].p[i].off);
        return;
    }
    if (!k && one_shade >= 0) {         /* most of them */
        u16 *o = (u16 *)(clean + r * 8 * S2_PITCH + c * 16);
        const u16 *tab = shade_ok[one_shade] ? shadepal[one_shade] : shade_table(one_shade);
        if (e & EMPTY)
            s2_fill(o, tab[0]);
        else {
            const u8 *t = vr + tile_of(e) * 32;
            int up = e >> 15 & 1;
            s2_rows(o, up ? t + 14 : t, tab + (e >> 6 & 0x70), planes[e >> 14 & 1][0], up ? -2 : 2, 8);
        }
        return;
    }
    if (!k)
        draw_lines(c, r, e, 0, 8, 0);
    else {
        draw_lines(c, r, e & 0x1000000 ? e & 0xFFFF : EMPTY, 0, k, 0);
        draw_lines(c, r, e & 0x1000000 ? EMPTY : e & 0xFFFF, k, 8, 0);
    }
}
static void tell_cell(s32 c, s32 r, u32 e)      /* the DSP's mask of the layer, and that the page is to have the cell anew */
{
    u32 rc = (u32)c % (S2D_RING / 8), rr = (u32)r & 31, t = tile_of(e);
    if (IS_MIXED(e)) {                  /* a tile put together from the pieces */
        static u32 tile[8];
        static u8 mirror[256];
        const struct piece *w = mix[r].p;
        u16 *b = (u16 *)tile;
        int some = 0;
        if (!mirror[1]) for (int i = 0; i < 256; i++) for (int k = 0; k < 8; k++) mirror[i] |= (u8)((i >> k & 1) << (7 - k));
        for (int i = 0; i < mix[r].n; i++, w++) {
            u32 x = mixe[r][i][c & 63], g = tile_of(x);
            int k = w->y1 - w->y0;
            if (x & EMPTY || blank(g)) {
                do { b[0] = b[8] = 0; b++; } while (--k);
                continue;
            }
            some = 1;
            const u8 *p = vr + g * 32;
            s32 y = (w->y0 + w->off) * 2, step = 2;
            if (x & 0x8000) { p += 14; y = -y; step = -2; }
            p += y;
            if (x & 0x4000)
                do {
                    b[8] = (u16)(mirror[p[16]] | mirror[p[17]] << 8);
                    b[0] = (u16)(mirror[p[0]] | mirror[p[1]] << 8);
#ifdef __m68k__
                    b[8] = (u16)(b[8] << 8 | b[8] >> 8);
                    b[0] = (u16)(b[0] << 8 | b[0] >> 8);
#endif
                    b++;
                    p += step;
                } while (--k);
            else
                do { b[0] = *(const u16 *)p; b[8] = *(const u16 *)(p + 16); b++; p += step; } while (--k);
        }
        if (some) {
            s2_dsp_cell(rc, rr, 0, (const u8 *)tile);
            return;
        }
        e = EMPTY;
    }
    if (e & EMPTY || blank(t)) {
        s2_dsp_put(S2D_BLANK);
        s2_dsp_put(rc);
        s2_dsp_put(rr);
    } else
        s2_dsp_cell(rc, rr, e >> 14 & 3, vr + t * 32);
}
static u8 colholes[64];
static void not_used(u32 e)
{
    u8 *n = &used[tile_of(e)];
    if (!(e & EMPTY) && *n && *n < 255) --*n;
}
static void cell_gone(s32 c, s32 r)     /* what is there is about to be another */
{
    u32 e = cell[r][c & 63];
    if (IS_MIXED(e)) for (int i = 0; i < 4; i++) not_used(mixe[r][i][c & 63]);
    else if (e != NOTHING) not_used(e);
    if (inlive[r][c >> 5 & 1] >> (c & 31) & 1) live_gone(r, c);
}
/* A cell of a row in pieces, as the map has it now; known: only if that is another one */
static void mixed_cell(s32 c, s32 r, int known)
{
    const struct mixed *m = &mix[r];
    s32 tx = c + ((lock_h - wx) >> 3), ty = r + ((lock_v - wy) >> 3);
    u32 e[4], other = !IS_MIXED(cell[r][c & 63]);
    for (int i = 0; i < 4; i++) {
        const struct piece *w = &m->p[i];
        e[i] = i >= m->n || !w->layer || (w->cols && moved[tx & 63]) ? EMPTY : map_entry(w->sc, (u32)tx, (u32)(ty + w->ty));
        other |= !other && e[i] != mixe[r][i][c & 63];
    }
    if (known && !other) return;
    cell_gone(c, r);
    cell[r][c & 63] = MIXED;
    int first = nlives;
    for (int i = 0; i < 4; i++) {
        mixe[r][i][c & 63] = e[i];
        if (i < m->n && (e[i] & EMPTY || pens_used(tile_of(e[i])) & 1)) colholes[c & 63] = 1;
        if (e[i] & EMPTY) continue;
        u32 t = tile_of(e[i]), p = e[i] >> 10 & 7, l = livemask[p] ? pens_used(t) & livemask[p] : 0;
        if (used[t] < 255) used[t]++;
        if (!l) continue;
        int k = first;
        while (k < nlives && lives[k].pal != p) k++;
        if (k == LIVES) continue;
        if (k == nlives) {
            lives[nlives].r = (u8)r;
            lives[nlives].c = (u8)(c & 63);
            lives[nlives].pal = (u8)p;
            lives[nlives++].pens = 0;
            inlive[r][c >> 5 & 1] |= 1u << (c & 31);
        }
        lives[k].pens |= (u16)l;
    }
    if (!lazy) draw_cell(c, r, MIXED);
    if (!mute) tell_cell(c, r, MIXED);
}
static void set_cell(s32 c, s32 r, u32 e)
{
    cell_gone(c, r);
    cell[r][c & 63] = e;
    if (!(e & EMPTY)) {
        u32 t = tile_of(e), p = e >> 10 & 7, m = livemask[p] ? pens_used(t) & livemask[p] : 0;
        if (used[t] < 255) used[t]++;
        if (m && nlives < LIVES) {
            lives[nlives].r = (u8)r;
            lives[nlives].c = (u8)(c & 63);
            lives[nlives].pal = (u8)p;
            lives[nlives++].pens = (u16)m;
            inlive[r][c >> 5 & 1] |= 1u << (c & 31);
        }
    }
    if (e & 0x1F00000 || e & EMPTY || pens_used(tile_of(e)) & 1) colholes[c & 63] = 1;
    if (!lazy) draw_cell(c, r, e);
    tell_cell(c, r, e);
}
static s32 col_of(int c)        /* the valid column that column c & 63 stands for */
{
    return cc0 + ((c - cc0) & 63);
}

STAGE void clean_all(void)     /* from nothing */
{
    for (int r = 0; r < S2_LINES / 8; r++)
        for (int c = 0; c < 64; c++) cell[r][c] = NOTHING;
    for (int i = 0; i < 2048; i++) used[i] = 0;
    nlives = 0;
    for (int r = 0; r < S2_LINES / 8; r++) inlive[r][0] = inlive[r][1] = 0;
    cc0 = cr0 = 0;
    cc1 = cr1 = -1;
    all_new = 1;
}
/* Line l of the valid cells, as they are, in its shade.  What is known of its row stays from call to call:
 * painting() before the first after cells or tiles may have changed. */
static s32 pl_row;
static u32 pl_e;
static u8 pl_some[4];                   /* its map entries (the pieces'): 0 not looked at yet, 1 only blank tiles, 2 others */
static void painting(void) { pl_row = -1; }
static int shows(const u32 *e, int i)
{
    if (!pl_some[i]) {
        pl_some[i] = 1;
        for (s32 c = cc0; c <= cc1; c++)
            if (!(e[c & 63] & EMPTY) && !blank(tile_of(e[c & 63]))) { pl_some[i] = 2; break; }
    }
    return pl_some[i] == 2;
}
static void paint_line(s32 l)
{
    s32 r = l >> 3, i = 0;
    u16 *o = (u16 *)(clean + l * S2_PITCH + cc0 * 16);
    const u16 *tab = shade_table(cshade[l]);
    u32 e, k, n = (u32)(cc1 - cc0 + 1), y = (u32)l & 7;
    const u32 *row = cell[r];
    if (r != pl_row) {
        /* where the layer stops inside the cells is the same for the whole row */
        e = EMPTY;
        for (s32 c = cc0; c <= cc1 && e & EMPTY; c++) e = cell[r][c & 63];
        pl_row = r;
        pl_e = e;
        for (int j = 0; j < 4; j++) pl_some[j] = 0;
    }
    e = pl_e;
    k = e >> 20 & 15;
    if (IS_MIXED(e)) {
        while (mix[r].p[i].y1 <= (s32)y) i++;
        row = mixe[r][i];
        y += (u32)mix[r].p[i].off;
    } else if (e & EMPTY || (k && !((y < k) == (e >> 24 & 1))))
        row = 0;
    if (row && shows(row, i)) s2_line(o, row, (u32)cc0, n, vr, y, tab, planes[0][0], tile_base);
    else s2_fill_line(o, tab[0], n);
}
STAGE void paint_all(void)
{
    painting();
    for (s32 l = cr0 * 8; l < cr1 * 8 + 8; l++) paint_line(l);
}
/* What a row of cells shows of the layer: another picture may cut it elsewhere */
static u32 row_sig[S2_LINES / 8];
static int same_pieces(const struct mixed *a, const struct mixed *b)
{
    if (a->n != b->n) return 0;
    for (int i = 0; i < a->n; i++) {
        const struct piece *p = &a->p[i], *q = &b->p[i];
        if (p->y0 != q->y0 || p->y1 != q->y1 || p->off != q->off || p->layer != q->layer || p->sc != q->sc || p->cols != q->cols || p->ty != q->ty) return 0;
    }
    return 1;
}
static u32 sig_of(u32 kind, const struct part *q)
{
    return kind & (EMPTY | MIXED) ? kind : kind | q->sc | ((u32)q->dty & 63) << 8 | (u32)q->cols << 15;
}
static void row_cells(s32 r, u32 kind, const struct part *q, s32 c0, s32 c1, int known)
{
    if (kind == MIXED) {
        for (s32 c = c0; c <= c1; c++) mixed_cell(c, r, known);
        return;
    }
    u32 sc = q->sc, a = map_at(sc, 0, (u32)(r + q->dty) + (u32)((lock_v - wy) >> 3)), tx = (u32)((lock_h - wx) >> 3);
    for (s32 c = c0; c <= c1; c++) {
        u32 x = (u32)c + tx, at = (a + ((x & 31) << 1) + (sc & 1 && x & 32 ? 0x800 : 0)) & 0xFFFF;
        u32 e = kind & EMPTY || (q->cols && moved[x & 63]) ? EMPTY : kind | VW(at);
        if (!known || cell[r][c & 63] != e) set_cell(c, r, e);
    }
}
/* All of a row in pieces, but for the drawing.  Most of the time only the pieces have moved */
static void mixed_row(s32 r)
{
    const struct mixed *m = &mix[r];
    u8 other[64];
    for (s32 c = cc0; c <= cc1; c++) other[c & 63] = !IS_MIXED(cell[r][c & 63]);
    for (int i = 0; i < 4; i++) {
        const struct piece *w = &m->p[i];
        const u32 *was = mixe[r][i];
        if (i >= m->n || !w->layer) {
            for (s32 c = cc0; c <= cc1; c++) if (!(was[c & 63] & EMPTY)) other[c & 63] = 1;
            continue;
        }
        u32 a = map_at(w->sc, 0, (u32)(r + w->ty + ((lock_v - wy) >> 3))), tx = (u32)((lock_h - wx) >> 3);
        for (s32 c = cc0; c <= cc1; c++) {
            u32 x = (u32)c + tx, at = (a + ((x & 31) << 1) + (w->sc & 1 && x & 32 ? 0x800 : 0)) & 0xFFFF;
            u32 e = w->cols && moved[x & 63] ? EMPTY : VW(at);
            if (was[c & 63] != e) other[c & 63] = 1;
        }
    }
    lazy = 1;
    for (s32 c = cc0; c <= cc1; c++)
        if (other[c & 63]) mixed_cell(c, r, 0);
        else if (!mute) tell_cell(c, r, MIXED);
    lazy = 0;
}
static const struct part *part_at(const struct part *p, int n, s32 y)
{
    while (--n > 0 && p->y1 <= y) p++;
    return p;
}
/* Line l of the bitmap with part a shows the same as line k with part b */
static int same_line(const struct part *a, s32 l, const struct part *b, s32 k)
{
    return a->same == b->same && (!a->same || (a->sc == b->sc && a->cols == b->cols && l + a->dty * 8 + a->fine == k + b->dty * 8 + b->fine));
}
/* The same map entries in the same pieces, only at other lines */
static int same_entries(const struct mixed *a, const struct mixed *b)
{
    if (a->n != b->n) return 0;
    for (int i = 0; i < a->n; i++) {
        const struct piece *p = &a->p[i], *q = &b->p[i];
        if (p->layer != q->layer || p->sc != q->sc || p->cols != q->cols || p->ty != q->ty) return 0;
    }
    return 1;
}
/* Rows that show another part of the map, or cut elsewhere, in a picture (or after one) that has parts at
 * offsets of their own.  When the wall moves by a line, so does the window, and the ceiling's lines are all
 * there, a line off: they are copied, before anything is drawn over them, and so does the DSP with its
 * masks (S2D_SLIDE).  Lines outside the window wait until they are seen (stale). */
static void rows_changed_fine(s32 r0, s32 r1)
{
    static u8 what[32], todo[256];      /* rows: 1: changed, 2: and in pieces; lines: 1: moved, 2: draw, 3: not now */
    s32 d = wy - old_wy, l0 = r0 * 8, n = (r1 - r0 + 1) * 8;
    int moves = 0;
    const struct part *q;
    for (s32 r = r0; r <= r1; r++) {
        u32 kind = row_kind(r, &q), sig = sig_of(kind, q);
        what[r - r0] = sig == row_sig[r] && (sig != MIXED || same_pieces(&mix[r], mix_now)) ? 0 : kind == MIXED ? 2 : 1;
        if (!what[r - r0] && kind == MIXED && r > r0 && r < r1)
            for (int k = 0; k < 8; k++) if (stale[r * 8 + k]) what[r - r0] = 2;
        if (!what[r - r0] && kind == MIXED && (r == r0 || r == r1))
            for (s32 l = r * 8; l < r * 8 + 8; l++) if (stale[l] && l >= wy && l < wy + 224) what[r - r0] = 2;
    }
    for (s32 i = 0; i < n; i++) {
        s32 l = l0 + i, k = l - d;
        todo[i] = 0;
        if (what[i >> 3] != 2) continue;
        const struct part *g = part_at(parts, nparts, l - wy);
        if (old_nparts && !stale[l] && same_line(g, l, part_at(old_parts, old_nparts, l - old_wy), l)) continue;
        if (old_nparts && d && d <= 32 && d >= -32 && k >= cr0 * 8 && k < cr1 * 8 + 8 && !stale[k] && same_line(g, l, part_at(old_parts, old_nparts, k - old_wy), k)) todo[i] = moves = 1;
        else todo[i] = l < wy || l >= wy + 224 ? 3 : 2;
    }
    if (moves)
        for (s32 i = 0; i < n;) {       /* from the end the lines move to */
            s32 k = i;
            while (k < n && todo[d > 0 ? n - 1 - k : k] == 1) k++;
            if (k > i) {
                s32 l = l0 + (d > 0 ? n - 1 - i : i);
                u8 *o = clean + l * S2_PITCH + cc0 * 16;
                if (one_shade >= 0 && !repaint) s2_move(o, o - d * S2_PITCH, (u32)(cc1 - cc0 + 1) * 4, (u32)(k - i), d > 0 ? -S2_PITCH : S2_PITCH);
#ifdef S2D_SLIDE
                if (!headed) {
                    s2_dsp_put(S2D_SLIDE);
                    s2_dsp_put((u32)(d > 0 ? l - (k - i) + 1 : l) & 255);
                    s2_dsp_put((u32)(k - i));
                    s2_dsp_put((u32)d & 0xFFFFFF);
                }
#endif
            }
            i = k + 1;
        }
    for (s32 r = r0; r <= r1; r++) {
        if (!what[r - r0]) continue;
        u32 kind = row_kind(r, &q);
        if (kind == MIXED) {
            int same = row_sig[r] == MIXED && same_entries(&mix[r], mix_now);
            mix[r] = *mix_now;
            row_sig[r] = MIXED;
#ifdef S2D_SLIDE
            mute = !headed;
#endif
            for (int k = 0; k < 8; k++) if (todo[(r - r0) * 8 + k] == 2) mute = 0;
            if (!same) mixed_row(r);
            else if (!mute) for (s32 c = cc0; c <= cc1; c++) tell_cell(c, r, MIXED);
            mute = 0;
        } else {
            row_sig[r] = sig_of(kind, q);
            row_cells(r, kind, q, cc0, cc1, 1);
            for (int k = 0; k < 8; k++) stale[r * 8 + k] = 0;
        }
    }
    painting();
    for (s32 i = 0; i < n; i++) {
        if (!todo[i]) continue;
        stale[l0 + i] = todo[i] == 3;
        if (!repaint && (todo[i] == 2 || (todo[i] == 1 && one_shade < 0))) paint_line(l0 + i);
    }
}
STAGE void rows_changed(void)
{
    s32 r0 = wy >> 3, r1 = (wy + 223) >> 3;
    if (cc1 < cc0) return;
    if (r0 < cr0) r0 = cr0;
    if (r1 > cr1) r1 = cr1;
    if (any_fine) {
        if (r0 <= r1) rows_changed_fine(r0, r1);
        return;
    }
    for (s32 r = r0; r <= r1; r++) {
        const struct part *q;
        u32 kind = row_kind(r, &q), sig = sig_of(kind, q);
        if (sig == row_sig[r]) continue;
        row_sig[r] = sig;
        row_cells(r, kind, q, cc0, cc1, 1);
    }
}
STAGE int clean_moved(void)    /* cells the window has reached */
{
    s32 c0 = (wx - 2) >> 3, c1 = (wx + 260) >> 3, r0 = wy >> 3, r1 = (wy + 223) >> 3;
    if (c0 >= cc0 && c1 <= cc1 && r0 >= cr0 && r1 <= cr1)
        return 0;
    if (cc1 >= cc0 && (c0 > cc1 || c1 < cc0 || r0 > cr1 || r1 < cr0))
        clean_all();                    /* nothing of it is left */
    if (cc1 < cc0) { cc0 = c0; cc1 = c0 - 1; cr0 = r0; cr1 = r1; repaint = 1; }
    u8 lines[32];                       /* rows to draw at the end */
    int nlines = 0;
    s32 k0 = c0 > cc0 ? c0 : cc0, k1 = c1 < cc1 ? c1 : cc1;     /* the columns that stay */
    for (s32 c = c0; c <= c1; c++)
        if (c < k0 || c > k1) colholes[c & 63] = 0;
    for (s32 r = r0; r <= r1; r++) {
        int whole = r < cr0 || r > cr1 || k1 < k0;
        if (!whole && c0 >= k0 && c1 <= k1)
            continue;
        const struct part *q;
        u32 kind = row_kind(r, &q);
        row_sig[r] = sig_of(kind, q);
        if (kind == MIXED) mix[r] = *mix_now;
        if (whole) {                    /* a line of a row is much cheaper than its cells */
            lazy = 1;
            row_cells(r, kind, q, c0, c1, 0);
            lazy = 0;
            if (!repaint) lines[nlines++] = (u8)r;
            for (int k = 0; k < 8; k++) stale[r * 8 + k] = 0;
        }
        else {
            row_cells(r, kind, q, c0, k0 - 1, 0);
            row_cells(r, kind, q, k1 + 1, c1, 0);
        }
    }
    cc0 = c0; cc1 = c1; cr0 = r0; cr1 = r1;
    painting();
    for (int i = 0; i < nlines; i++)
        for (int k = 0; k < 8; k++) paint_line(lines[i] * 8 + k);
    /* live cells that are gone */
    int n = 0;
    for (int i = 0; i < nlives; i++) {
        s32 c = col_of(lives[i].c);
        if (c <= cc1 && lives[i].r >= cr0 && lives[i].r <= cr1) lives[n++] = lives[i];
        else inlive[lives[i].r][lives[i].c >> 5] &= ~(1u << (lives[i].c & 31));
    }
    nlives = n;
    return 1;
}

/* Mode 2: which columns of the locked layer are at other heights now */
static u32 column_v(const struct s2_band *d, int k, int layer)  /* the V scroll of the screen's column k: BG3's map has it, from the second one on */
{
    u32 tx = (u32)(k - 1 + (d->hx[2] >> 3)), e;
    if (!k) return (u32)d->vy[layer] & 0x3FF;
    if (map_entry(d->sc[2], tx, (u32)d->vy[2] >> 3) & 0x2000u << layer) s2p_stat.unsupported |= 32;
    e = map_entry(d->sc[2], tx, ((u32)d->vy[2] >> 3) + 1);
    return (e & 0x2000u << layer ? e : (u32)d->vy[layer]) & 0x3FF;
}
static const struct s2_band *cols_band(void)    /* the band that has them */
{
    for (int b = 0; b < cur->nband; b++)
        if (cur->band[b].mode == 2 && cur->band[b].tm >> lock & 1) return &cur->band[b];
    return 0;
}
static int any_moved;                   /* columns in the window */
STAGE void columns_moved(void)
{
    const struct s2_band *d = cols_band();
    static int some;
    if (!d && !some)
        return;
    u8 now[64] = {0};
    any_moved = some = 0;
    for (int k = 1; d && k < 33; k++)
        if (column_v(d, k, lock) != ((u32)d->vy[lock] & 0x3FF)) { now[((d->hx[lock] >> 3) + k) & 63] = 1; any_moved = some = 1; }
    if (some)                           /* the first one has none: what it had while it was the second stays */
        now[(d->hx[lock] >> 3) & 63] = moved[(d->hx[lock] >> 3) & 63];
    s32 tx = (lock_h - wx) >> 3;
    for (s32 c = cc0; c <= cc1; c++) {
        u32 x = (u32)(c + tx) & 63;
        if (now[x] == moved[x]) continue;
        moved[x] = now[x];
        for (s32 r = cr0; r <= cr1; r++) {
            const struct part *q;
            if (row_sig[r] == MIXED) { mixed_cell(c, r, 1); continue; }
            u32 kind = row_kind(r, &q);
            if (!(kind & (EMPTY | MIXED)) && q->cols) set_cell(c, r, moved[x] ? EMPTY : kind | map_entry(q->sc, x, (u32)(r + q->dty + ((lock_v - wy) >> 3))));
        }
    }
    for (int x = 0; x < 64; x++) moved[x] = now[x];
}

/* ---- the second layer ----------------------------------------------------- */

/* The background that is not locked goes to the DSP in cells of its own (src/s2_dsp.h):
 * the SNES's map entries round the window, a band of the picture each, and
 * the tiles they show, each in a place that is kept while a cell uses it. */
#ifdef S2D_LAYER
static int sec = -1;                    /* which one it is; -1: none is shown */
static struct seg {
    s16 y0, y1;
    u8 sc, nba, opt, rows;              /* opt: its columns have heights of their own (mode 2); rows of cells */
    s16 row, ty;                        /* the first one in the table and in the map */
    s16 h, v;                           /* the scroll registers */
    s32 x;                              /* the scroll without its end at 1,024 */
    s32 c0, c1;                         /* map columns that are in the table */
} seg[4];
static int nseg;
static u16 sent[S2D_NROWS][S2D_NCOLS];  /* the map entries in the table */
static u8 place_of[2048];               /* a tile's place, or 0 */
static int sec_short;
static u16 place_tile[S2D_NTILES], place_uses[S2D_NTILES];
static u8 colholes[64];                 /* cells of a column of the locked layer that something can be seen through */

static u32 sec_tile(const struct seg *g, u32 e) { return (((u32)g->nba >> 4 * sec & 15) << 8) + (e & 0x3FF) & 2047; }
static void send_place(u32 p)
{
    s2_dsp_put(S2D_NTILE);
    s2_dsp_put(p);
    s2_dsp_words(vr + place_tile[p] * 32, 16);
}
static u32 place_for(u32 t)
{
    static u32 last;
    if (place_of[t])
        return place_of[t];
    for (int i = 1; i < S2D_NTILES; i++) {
        if (++last >= S2D_NTILES) last = 1;
        if (!place_uses[last]) {
            if (place_tile[last] || place_of[0] == last) place_of[place_tile[last]] = 0;
            place_of[t] = (u8)last;
            place_tile[last] = (u16)t;
            send_place(last);
            return last;
        }
    }
    s2p_stat.unsupported |= 4;          /* more tiles than places: all of it again with the next picture */
    sec_short = 1;
    return 0;
}
/* Cell r, c of band g becomes map entry e; what the DSP is to have for it */
static u32 sec_word(const struct seg *g, s32 r, s32 c, u32 e)
{
    u16 *q = &sent[g->row + r][(u32)c % S2D_NCOLS];
    u32 t = sec_tile(g, e), p;
    *q = (u16)e;
    if (blank(t))
        return 0;
    p = place_for(t);
    if (!p)
        return 0;
    place_uses[p]++;
    return p | (e >> 14 & 3) << 8 | (e >> 13 & 1 && sec == 0 ? S2D_FRONT : 0) | (e >> 6 & 0x70) << 16;
}
static void sec_leaves(const struct seg *g, s32 r, s32 c)       /* what is there now goes */
{
    u32 t = sec_tile(g, sent[g->row + r][(u32)c % S2D_NCOLS]);
    if (place_of[t] && !blank(t) && place_uses[place_of[t]]) place_uses[place_of[t]]--;
}
static void sec_cells(u32 at, u32 step, u32 n)
{
    s2_dsp_put(S2D_NCELLS);
    s2_dsp_put(at);
    s2_dsp_put(step);
    s2_dsp_put(n);
}
static void sec_column(const struct seg *g, s32 c, int anew)
{
    static u32 w[S2D_NROWS];
    u32 a = map_at(g->sc, (u32)c, 0);
    for (int r = 0; r < g->rows; r++) {
        u32 at = a + ((u32)(g->ty + r) & 31) * 64;
        if (!anew) sec_leaves(g, r, c);
        w[r] = sec_word(g, r, c, VW(at));
    }
    sec_cells((u32)g->row * S2D_NCOLS + (u32)c % S2D_NCOLS, S2D_NCOLS, g->rows);
    for (int r = 0; r < g->rows; r++) s2_dsp_put(w[r]);
}
static void sec_nothing(void)
{
    nseg = 0;
    for (int i = 0; i < S2D_NTILES; i++) place_uses[i] = 0;
}
static void sec_map_changed(u32 unit)   /* 16 entries of some map */
{
    for (struct seg *g = seg; g < seg + nseg; g++) {
        u32 a = (unit * 32 - ((g->sc & 0xFCu) << 9)) & 0xFFFF;
        if (a >= 0x800u << (g->sc & 1))
            continue;
        s32 r = ((s32)(a >> 6 & 31) - g->ty) & 31, tx = (s32)(a >> 1 & 31) + (a >= 0x800 ? 32 : 0), m = g->sc & 1 ? 63 : 31;
        if (r >= g->rows)
            continue;
        const u8 *p = vr + unit * 32;
        for (int i = 0; i < 16; i++, p += 2)
            for (s32 c = g->c0 + ((tx + i - g->c0) & m); c <= g->c1; c += m + 1) {
                u32 e = p[0] | (u32)p[1] << 8;
                if (e == sent[g->row + r][(u32)c % S2D_NCOLS])
                    continue;
                sec_leaves(g, r, c);
                e = sec_word(g, r, c, e);
                sec_cells((u32)(g->row + r) * S2D_NCOLS + (u32)c % S2D_NCOLS, 0, 1);
                s2_dsp_put(e);
            }
    }
}
/* The tile's data changed; was: it was known to be blank, or not to be */
static void sec_tile_changed(u32 t, u32 was)
{
    u32 p = place_of[t];
    if (was & 1 && (was & 2) == (blank(t) ? 2u : 0)) {    /* cells come or go: the table anew */
        sec_nothing();
        for (int i = 0; i < S2D_NTILES; i++) { place_of[place_tile[i]] = 0; place_tile[i] = 0; }
    } else if (p) {
        if (place_uses[p]) send_place(p);
        else { place_of[t] = 0; place_tile[p] = 0; }
    }
}
STAGE void second(void)
{
    static u32 column[33];
    int n = 0, row = 0, holes = 0, anew = 0, cols = 0;
    struct seg want[4];
    int is = any_moved ? lock : lock ? 0 : 1, on = any_moved;
    for (int b = 0; b < cur->nband; b++) on |= cur->band[b].mode != 7 && cur->band[b].tm >> is & 1;
    for (s32 c = wx >> 3; c <= (wx + 255) >> 3; c++) holes += colholes[c & 63];
    if (!on || (!any_moved && is && !holes)) { sec = -1; return; }
    if (sec != is || sec_short) { sec_nothing(); sec = is; }
    sec_short = 0;
    for (int b = 0; b < cur->nband; b++) {
        const struct s2_band *d = &cur->band[b];
        if (d->mode == 7 || !(d->tm >> is & 1) || (any_moved && d->mode != 2))
            continue;
        struct seg g = {.y0 = d->y0, .y1 = d->y1, .sc = d->sc[is], .nba = d->nba[0], .opt = d->mode == 2, .h = d->hx[is], .v = d->vy[is]};
        if (n && want[n - 1].y1 == g.y0 && want[n - 1].sc == g.sc && want[n - 1].opt == g.opt && want[n - 1].h == g.h && want[n - 1].v == g.v) {
            want[n - 1].y1 = g.y1;
            continue;
        }
        if (n == 4 || g.sc & 2) { s2p_stat.unsupported |= 8; break; }
        want[n++] = g;
    }
    for (int i = 0; i < n; i++) {
        struct seg *g = want + i;
        s32 top = g->y0 + g->v + 1;
        g->ty = g->opt ? 0 : (s16)(top >> 3 & 31);
        g->rows = (u8)(g->opt ? 32 : ((top & 7) + g->y1 - g->y0 + 7) >> 3);
        g->row = (s16)row;
        if (row + g->rows > S2D_NROWS) {        /* the table is full: what is above this band stays */
            s2p_stat.unsupported |= 16;
            n = i;
            break;
        }
        row += g->rows;
        if (i >= nseg || seg[i].sc != g->sc || seg[i].nba != g->nba || seg[i].ty != g->ty || seg[i].rows != g->rows || seg[i].row != g->row) anew = 1;
    }
    if (anew || n != nseg) sec_nothing();
    for (int i = 0; i < n; i++) {
        struct seg *g = want + i, *o = seg + i;
        s32 dx = nseg ? ((g->h - o->h + 512) & 1023) - 512 : 0;
        g->x = nseg ? o->x + dx : 1024 + g->h;
        s32 c0 = g->x >> 3, c1 = (g->x + 255) >> 3;
        g->c0 = nseg ? o->c0 : c0;
        g->c1 = nseg ? o->c1 : c0 - 1;
        if (g->x < 512 || (g->c1 >= g->c0 && (c0 > g->c1 + 1 || c1 < g->c0 - 1))) {   /* far from what is there */
            sec_nothing();
            sec = -1;
            second();
            return;
        }
        *o = *g;
        while (o->c1 < c1) {
            o->c1++;
            int over = o->c1 - o->c0 >= S2D_NCOLS;
            sec_column(o, o->c1, !over);
            if (over) o->c0++;
        }
        while (o->c0 > c0) {
            o->c0--;
            int over = o->c1 - o->c0 >= S2D_NCOLS;
            sec_column(o, o->c0, !over);
            if (over) o->c1--;
        }
        cols |= g->opt;
    }
    nseg = n;
    s2_dsp_put(S2D_LAYER);
    s2_dsp_put((u32)n);
    for (int i = 0; i < n; i++) {
        s2_dsp_put((u32)seg[i].y0);
        s2_dsp_put((u32)seg[i].y1);
        s2_dsp_put((u32)-(seg[i].x & 7) & 0xFFFFFF);
        s2_dsp_put((u32)(seg[i].x >> 3) % S2D_NCOLS);
        s2_dsp_put((u32)seg[i].row);
        s2_dsp_put(seg[i].opt ? S2D_COLS : (u32)(seg[i].y0 + seg[i].v + 1) & 7);
    }
    for (int i = 0; cols && i < n; i++)
        if (seg[i].opt) {                       /* the columns' heights */
            const struct s2_band *d = &cur->band[0];
            while (d->y0 < seg[i].y0) d++;
            for (int k = 0; k < 33; k++) {
                column[k] = (u32)seg[i].y0 + column_v(d, k, sec) + 1 & 255;
                if (any_moved && !moved[((d->hx[sec] >> 3) + k) & 63]) column[k] = S2D_COLS;
            }
            s2_dsp_put(S2D_COLUMNS);
            for (int k = 0; k < 33; k++) s2_dsp_put(column[k]);
            break;
        }
}

#endif

/* ---- the head's texture --------------------------------------------------- */

#define ISLE_W 14
#define ISLE_H 12
static int isle_ok, isle_stale = 1;
static s32 isle_u, isle_v;              /* map cell of its corner */
static u8 isle[ISLE_H][ISLE_W] __attribute__((aligned(4)));             /* its characters */
static u8 isle_new[ISLE_H][ISLE_W] __attribute__((aligned(4)));         /* cells to send again */
static u8 isle_char[256];               /* not 0: it uses this character */
static u8 char_new[256] __attribute__((aligned(4)));    /* not 0: and that changed */
static s32 m7_cy;

static int blank_char(u32 t)
{
    const u32 *q = (const u32 *)(vr + t * 128);
    u32 o = 0;
    for (int i = 0; i < 32; i++) o |= q[i];
    return !(((u8 *)&o)[1] | ((u8 *)&o)[3]);
}
static void send_texel(int c, int r)
{
    s2_dsp_put(S2D_TEXEL);
    s2_dsp_put((u32)c);
    s2_dsp_put((u32)r);
    s2_dsp_words(vr + isle[r][c] * 128, 64);
    s2p_stat.texels++;
}
static int isle_row(s32 v, s32 *a, s32 *b)
{
    int any = 0;
    for (s32 x = 0; x < 128; x++)
        if (!blank_char(vr[2 * (v * 128 + x)])) {
            any = 1;
            if (x < *a) *a = x;
            if (x + 1 > *b) *b = x + 1;
        }
    return any;
}
STAGE void isle_find(void)             /* the 14 x 12 characters round the centre of rotation */
{
    s32 a = 128, b = 0, v0 = m7_cy >> 3, v1;
    isle_stale = 0;
    isle_ok = 0;
    s2p_stat.m7scan++;
    v0 = v0 < 0 ? 0 : v0 > 127 ? 127 : v0;
    for (v1 = v0; v1 < 128 && isle_row(v1, &a, &b); v1++) ;
    while (v0 > 0 && isle_row(v0 - 1, &a, &b)) v0--;
    if (a >= b || b - a > ISLE_W || v1 - v0 > ISLE_H)
        return;
    isle_u = a;
    isle_v = v0;
    for (int i = 0; i < 256; i++) isle_char[i] = 0;
    for (int r = 0; r < ISLE_H; r++)
        for (int c = 0; c < ISLE_W; c++) {
            isle_new[r][c] = 0;
            isle[r][c] = vr[2 * ((((u32)v0 + (u32)r) & 127) * 128 + (((u32)a + (u32)c) & 127))];
            isle_char[isle[r][c]] = 1;
            send_texel(c, r);
        }
    isle_ok = 1;
}

/* ---- the status line --------------------------------------------------------- */

static int text_stale;                  /* 1: a map of it changed, 2: a character */
static struct { u8 any, sc, nba; s16 h, v, y0, y1; } text_for;
static u8 text_unit[2048] __attribute__((aligned(4)));  /* the 32-byte tiles of VRAM it is made of: 1 map, 2 characters */
static struct { u16 at, e, tile; u8 x, y, base, shows, cut; } tc[4 * 33];       /* its cells: map address, entry; the characters' address */
static int ntc;

/* BG3's horizontal scroll where a band starts */
static s16 star_at(const struct s2_band *d) { return cur->nstar && !d->y0 ? cur->star0 : d->hx[2]; }
STAGE void text_place(const struct s2_band *d, s32 yend)       /* where its cells are */
{
    s32 sy = d->vy[2] + 1, h = text_for.h;
    ntc = 0;
    for (int i = 0; i < 2048 / 4; i++) ((u32 *)text_unit)[i] = 0;
    for (s32 y = d->y0 - ((d->y0 + sy) & 7); y < yend && y < 32; y += 8)
        for (int col = 0; col < 33; col++) {
            s32 x = col * 8 - (h & 7);
            u32 a = map_at(d->sc[2], (u32)(h >> 3) + (u32)col, (u32)(y + sy) >> 3);
            if (x >= 256 || ntc == 4 * 33)
                continue;
            text_unit[a >> 5] = 1;
            if (a >> 5 >= HIGH) high_seen = 1;
            tc[ntc].at = (u16)a;
            tc[ntc].x = (u8)x; tc[ntc].y = (u8)y;
            tc[ntc++].cut = x < 0 || y < d->y0 || y + 8 > yend;
        }
}
STAGE void text(void)
{
    const struct s2_band *d = 0;
    s16 yend = 0;
    int b = 0, n = 0;
    for (; b < cur->nband && !d; b++)
        if (cur->band[b].mode == 1 && cur->band[b].tm & 4) { d = &cur->band[b]; yend = d->y1; }
    if (!d && !text_for.any)
        return;
    if (d) {                            /* the bands after it that show the same of BG3 */
        for (const struct s2_band *k = d + 1; b < cur->nband && k->mode == 1 && k->tm & 4 && k->sc[2] == d->sc[2] && k->nba[1] == d->nba[1] &&
                                              k->hx[2] == d->hx[2] && k->vy[2] == d->vy[2]; k++, b++) yend = k->y1;
        if (!text_for.any || text_for.sc != d->sc[2] || text_for.nba != d->nba[1] || text_for.h != star_at(d) || text_for.v != d->vy[2] ||
            text_for.y0 != d->y0 || text_for.y1 != yend) {
            text_for.sc = d->sc[2]; text_for.nba = d->nba[1]; text_for.h = star_at(d); text_for.v = d->vy[2];
            text_for.y0 = d->y0; text_for.y1 = yend;
            text_place(d, yend);
            text_stale = 2;
        } else if (!text_stale)
            return;
    }
    text_for.any = d != 0;
    static u8 q[S2D_TEXTS];
    for (int i = 0; d && i < ntc; i++) {
        u32 e = VW(tc[i].at);
        if (e != tc[i].e || text_stale & 2) {
            tc[i].e = (u16)e;
            tc[i].shows = 0;
            if (e >> 13 & 1) {
                u32 t = ((((u32)d->nba[1] & 15) << 9) + (e & 0x3FF)) & 4095;
                const u32 *g = (const u32 *)(vr + t * 16);
                text_unit[t >> 1] |= 2;
                if (t >> 1 >= HIGH) high_seen = 1;
                if (g[0] | g[1] | g[2] | g[3]) {
                    if (tc[i].cut || e >> 14) s2p_stat.unsupported |= 1;
                    else tc[i].shows = 1;
                    tc[i].base = (u8)(e >> 8 & 0x1C);
                    tc[i].tile = (u16)(t * 16);
                }
            }
        }
        if (tc[i].shows) {
            if (n == S2D_TEXTS) s2p_stat.unsupported |= 1;
            else q[n++] = (u8)i;
        }
    }
    text_stale = 0;
    s2_dsp_put(S2D_TEXT);
    s2_dsp_put((u32)n);
    for (int i = 0; i < n; i++) {
        s2_dsp_put((u32)tc[q[i]].x << 8 | tc[q[i]].y);
        s2_dsp_put(tc[q[i]].base);
        s2_dsp_words(vr + tc[q[i]].tile, 8);
    }
    s2p_stat.text += (u32)n;
}

/* ---- the stars ---------------------------------------------------------------- */

/* BG3 below the status line: a few single pixels, which HDMA scrolls row by row */
#ifdef S2D_STARS
static u8 star_unit[2048];              /* the tiles of VRAM they are made of, as text_unit */
static int star_stale = 1;
static struct { u8 sc, nba; s16 v; } star_for;
STAGE void stars(void)
{
    const struct s2_band *d = &cur->band[cur->nband - 1];
    int holes = 0, n = 0;
    static u32 list[S2D_NSTARS];
    static int shown;
    for (s32 c = wx >> 3; c <= (wx + 255) >> 3; c++) holes += colholes[c & 63];
    if (!cur->nstar || d->mode != 1 || !(d->tm & 4) || !holes) {
        if (shown) { s2_dsp_put(S2D_STARS); s2_dsp_put(0); }
        shown = 0;
        return;
    }
    if (!shown || star_stale || star_for.sc != d->sc[2] || star_for.nba != d->nba[1] || star_for.v != d->vy[2]) {
        star_for.sc = d->sc[2]; star_for.nba = d->nba[1]; star_for.v = d->vy[2];
        star_stale = 0;
        for (int i = 0; i < 2048; i++) star_unit[i] = 0;
        for (int y = 24; y < 224; y++) {        /* (above it is the status line) */
            u32 l = (u32)(y + d->vy[2] + 1);
            for (u32 tx = 0; tx < 32; tx++) {
                u32 a = map_at(d->sc[2], tx, l >> 3), e = VW(a), t = ((((u32)d->nba[1] & 15) << 9) + (e & 0x3FF)) & 4095;
                const u8 *p = vr + t * 16 + 2 * (e & 0x8000 ? 7 - (l & 7) : l & 7);
                star_unit[a >> 5] = star_unit[t >> 1] = 1;
                if (a >> 5 >= HIGH || t >> 1 >= HIGH) high_seen = 1;
                if (e & 0x2000 || !(p[0] | p[1]))
                    continue;
                for (u32 k = 0; k < 8; k++) {
                    u32 b = e & 0x4000 ? k : 7 - k, pen = (p[0] >> b & 1) | (p[1] >> b & 1) << 1;
                    if (!pen) continue;
                    if (n == S2D_NSTARS) s2p_stat.unsupported |= 64;
                    else list[n++] = (u32)y << 16 | (tx * 8 + k) << 8 | (e >> 8 & 0x1C) | pen;
                }
            }
        }
        s2_dsp_put(S2D_STARS);
        s2_dsp_put((u32)n);
        for (int i = 0; i < n; i++) s2_dsp_put(list[i]);
        shown = 1;
    }
    for (int i = 0; i < cur->nstar; i++) {
        s2_dsp_put(S2D_STARX);
        s2_dsp_put(cur->star[i].y);
        s2_dsp_put(cur->star[i].n);
        s2_dsp_words(cur->star[i].x, cur->star[i].n);
    }
}

#endif

/* ---- events --------------------------------------------------------------- */

static u8 tile_new[2048];
STAGE void tiles_changed(void)         /* cells of the locked layer whose tile is marked */
{
    for (s32 r = cr0; r <= cr1; r++)
        for (s32 c = cc0; c <= cc1; c++) {
            u32 e = cell[r][c & 63];
            if (IS_MIXED(e)) {
                for (int i = 0; i < 4; i++)
                    if (!(mixe[r][i][c & 63] & EMPTY) && tile_new[tile_of(mixe[r][i][c & 63])]) { mixed_cell(c, r, 0); break; }
            } else if (!(e & EMPTY) && tile_new[tile_of(e)]) set_cell(c, r, e);
        }
}
static int mix_map;             /* a map that rows in pieces may show has changed */
STAGE void map_changed(u32 unit)       /* 16 entries of some map */
{
    u32 done = 0;
    for (int i = 0; i < nparts; i++) {
        const struct part *g = &parts[i], *q;
        u32 sc = g->sc, base = (sc & 0xFC) << 9, a = (unit * 32 - base) & 0xFFFF, w = sc & 1, h = sc >> 1 & 1;
        if (!g->same || a >= 0x800u << (w + h))
            continue;
        mix_map = 1;
        u32 scr = a >> 11, tx = (a >> 1 & 31) + (w && scr & 1 ? 32 : 0), ty = (a >> 6 & 31) + ((w ? scr >> 1 : scr) ? 32 : 0);
        s32 c = (s32)tx - ((lock_h - wx) >> 3), r = (s32)ty - ((lock_v - wy) >> 3) - g->dty;
        s32 pw = 32 << w, ph = 32 << h;
        r = cr0 + ((r - cr0) & (ph - 1));       /* (the window has less than 32 rows, but more than 32 columns) */
        c = cc0 + ((c - cc0) & (pw - 1));
        if (r > cr1 || (c > cc1 && c + 15 < cc0 + pw) || done >> (r - cr0) & 1)
            continue;
        if (row_sig[r] == MIXED) continue;      /* (mixed_map_changed) */
        u32 kind = row_kind(r, &q);
        if (kind & (EMPTY | MIXED) || q->sc != sc || q->dty != g->dty)
            continue;
        done |= 1u << (r - cr0);
        const u8 *p = vr + unit * 32;
        for (int k = 0; k < 16; k++, p += 2, c++) {
            u32 e = kind | p[0] | (u32)p[1] << 8;
            if (c >= cc0 + pw) c -= pw;
            for (s32 x = c; x <= cc1; x += pw)
                if (e != cell[r][x & 63] && !(q->cols && moved[(x + ((lock_h - wx) >> 3)) & 63])) set_cell(x, r, e);
        }
    }
}
static void send_tiles(u32 t, u32 n)    /* sprite tiles */
{
    s2_dsp_put(S2D_TILES);
    s2_dsp_put((t - 0x600) * 16);
    s2_dsp_put(n * 16);
    s2_dsp_words(vr + t * 32, n * 16);
}
static void isle_touched(u32 t)         /* the mode 7 half: maps in the low bytes, characters in the high ones */
{
    if (!isle_ok) { isle_stale = 1; return; }
    s32 v = (s32)(t >> 3) - isle_v, u = (s32)(t * 16 & 127) - isle_u;
    if (v >= 0 && v < ISLE_H && u < ISLE_W && u > -16) {
        const u8 *p = vr + t * 32 - 2 * u;              /* column 0's */
        for (s32 i = u < 0 ? 0 : u, n = u + 16 < ISLE_W ? u + 16 : ISLE_W; i < n; i++)
            if (isle[v][i] != p[2 * i]) {
                isle[v][i] = p[2 * i];
                isle_char[isle[v][i]] = 1;
                isle_new[v][i] = 1;
                isle_stale |= 2;
            }
    }
    if (isle_char[t >> 2]) { char_new[t >> 2] = 1; isle_stale |= 6; }
}
static u16 changed[HIGH];       /* the units of VRAM that are new */
static int nc;
STAGE void take_vram(int whole)
{
    nc = 0;
    u32 run = 0, n = 0;
    for (u32 w = 0; w < HIGH / 32; w++) {
        u32 m = whole ? 0xFFFFFFFFu : cur->vtiles[w];
        while (m) {
            u32 k = (u32)__builtin_clz(m), t = w * 32 + k;
            m &= ~(0x80000000u >> k);
#ifdef S2D_LAYER
            if (sec >= 0) {
                u32 was = tile_is[t];
                tile_is[t] = 0;
                sec_tile_changed(t, was);
            }
            star_stale |= star_unit[t];
#endif
            tile_is[t] = 0;
            text_stale |= text_unit[t];
            changed[nc++] = (u16)t;
            if (t < 0x400) isle_touched(t);
        }
    }
    s2p_stat.units += (u32)nc;
    for (u32 w = HIGH / 32; w < 64; w++) {      /* on to the DSP, neighbours together */
        u32 m = whole ? 0xFFFFFFFFu : cur->vtiles[w];
        while (m) {
            u32 k = (u32)__builtin_clz(m), t = w * 32 + k, rest = ~(m << k), l = rest ? (u32)__builtin_clz(rest) : 32;
            m = k + l == 32 ? 0 : m & 0xFFFFFFFFu >> (k + l);
            if (high_seen)
                for (u32 i = t; i < t + l; i++) {
                    tile_is[i] = 0;
                    text_stale |= text_unit[i];
#ifdef S2D_LAYER
                    star_stale |= star_unit[i];
#endif
                }
            if (run + n != t) {
                if (n) send_tiles(run, n);
                run = t;
                n = 0;
            }
            n += l;
            s2p_stat.units += l;
        }
    }
    if (n) send_tiles(run, n);
#ifdef S2D_LAYER
    if (sec >= 0) for (int i = 0; i < nc; i++) sec_map_changed(changed[i]);
#endif
}
/* A row in pieces: its cells whose entries are in units that have changed */
static void mixed_map_changed(s32 r)
{
    s32 tx = (lock_h - wx) >> 3, ty = r + ((lock_v - wy) >> 3);
    for (int i = 0; i < mix[r].n; i++) {
        const struct piece *w = &mix[r].p[i];
        if (!w->layer) continue;
        for (s32 c = cc0, n; c <= cc1; c += n) {
            u32 a = map_at(w->sc, (u32)(c + tx), (u32)(ty + w->ty));
            n = 16 - ((c + tx) & 15);
            if (n > cc1 - c + 1) n = cc1 - c + 1;
            if (!(cur->vtiles[a >> 10] & 0x80000000u >> (a >> 5 & 31))) continue;
            for (s32 k = 0; k < n; k++, a += 2)
                if ((u32)VW(a) != mixe[r][i][(c + k) & 63]) mixed_cell(c + k, r, 1);
        }
    }
}
STAGE void take_cells(void)     /* and the cells that show them */
{
    int hit = 0;
    if (all_new || cc1 < cc0)
        return;
    mix_map = 0;
    for (int i = 0; i < nc; i++) map_changed(changed[i]);
    for (s32 r = cr0; any_fine && mix_map && r <= cr1; r++)
        if (row_sig[r] == MIXED) {
            if (cur->vtiles) mixed_map_changed(r);
            else row_cells(r, MIXED, 0, cc0, cc1, 1);
        }
    for (int i = 0; i < nc; i++)
        if (used[changed[i]]) hit = tile_new[changed[i]] = 1;
    if (!hit)
        return;
    tiles_changed();
    for (int i = 0; i < nc; i++) tile_new[changed[i]] = 0;
}

STAGE void take_colours(void)
{
    static u8 idx[256];
    static u32 rawpal[128];
    static u16 shown[256];              /* the colours as they were sent */
    int n = 0, forget = cur->bright != old_bright || picture == 1;
    u32 pals = 0, livepens[8] = {0}, pens[8] = {0}, any = 0;
    if (!cur->cgnew && !forget)
        return;
    if (cur->bright != old_bright) {
        old_bright = cur->bright;
        /* A step of a fade: a black backdrop stays as it is, and so do the cells that show nothing else. */
        int all = picture == 1 || nshade > 1 || one_shade > 0;
        for (int i = 0; i < 256; i++) {
            u16 c = (u16)((cur->cgram[2 * i] | cur->cgram[2 * i + 1] << 8) & 0x7FFF);
            pal555[i] = !all && (u16)dim(c, 0) == shown[i] ? c : 0xFFFF;
        }
        for (int i = 0; i < SHADES; i++) shade_ok[i] = 0;
    }
    const u32 *raw = (const u32 *)cur->cgram;
    for (int k = 0;; k++) {             /* two at a time */
        if (!forget) while (k < 128 && raw[k] == rawpal[k]) k++;
        if (k >= 128) break;
        {
            rawpal[k] = raw[k];
            for (int i = 2 * k; i < 2 * k + 2; i++) {
                u16 c = (u16)((cur->cgram[2 * i] | cur->cgram[2 * i + 1] << 8) & 0x7FFF);
                if (c != pal555[i]) { idx[n++] = (u8)i; pal555[i] = c; }
            }
        }
    }
    if (!n)
        return;
    s2_dsp_put(S2D_PENS);
    s2_dsp_put((u32)n);
    for (int j = 0; j < n; j++) {
        int i = idx[j];
        shown[i] = (u16)dim(pal555[i], 0);
        s2_dsp_put((u32)i);
        s2_dsp_put(dsp_bits ? dim(pal555[i], pen_shade(i)) : shown[i]);
        if (i >= 128)
            continue;
        if (live[i]) { livepens[i >> 4] |= 1u << (i & 15); any = 1; }
        else if (i & 15) { pens[i >> 4] |= 1u << (i & 15); pals |= 1; }
        else if (!i) pals = 0xFFFF;
        for (int s = 0; s < nshade; s++)
            if (shade_ok[s]) {
                if (!i || n > 16) shade_ok[s] = 0;
                else if (i & 15) PUT16(&shadepal[s][i], dim(pal555[i], s && lay_shaded ? shade_rgb[s] : 0));
            }
    }
    if (all_new || cc1 < cc0)
        return;
    if (pals >= 0xFFFF) repaint = 1;
    if (repaint) return;
    if (pals) {
        for (s32 r = cr0; r <= cr1; r++)
            for (s32 c = cc0; c <= cc1; c++) {
                u32 e = cell[r][c & 63];
                if (IS_MIXED(e)) {
                    for (int i = 0; i < 4; i++) {
                        u32 x = mixe[r][i][c & 63];
                        if (!(x & EMPTY) && pens_used(tile_of(x)) & pens[x >> 10 & 7]) { draw_cell(c, r, e); tell_cell(c, r, e); break; }
                    }
                } else if (!(e & EMPTY) && pens_used(tile_of(e)) & pens[e >> 10 & 7]) { draw_cell(c, r, e); tell_cell(c, r, e); }
            }
    } else if (any)
        for (int i = 0; i < nlives; i++)
            if (lives[i].pens & livepens[lives[i].pal]) {
                s32 c = col_of(lives[i].c);
                u32 e = cell[lives[i].r][lives[i].c];
                if (e & EMPTY || (!IS_MIXED(e) && (e >> 10 & 7) != lives[i].pal)) continue;
                draw_cell(c, lives[i].r, e);
                tell_cell(c, lives[i].r, e);
                s2p_stat.live++;
            }
}

/* The fixed colour on the locked layer, as numbered shades */
static int shade_of(const u8 *f, u8 sign)
{
    int s;
    if (!(f[0] | f[1] | f[2]))
        return 0;
    for (s = 1; s < nshade; s++)
        if (shade_rgb[s][0] == (f[0] | sign) && shade_rgb[s][1] == (f[1] | sign) && shade_rgb[s][2] == (f[2] | sign))
            return s;
    if (s == SHADES)
        return 0;
    for (int k = 0; k < 3; k++) shade_rgb[s][k] = f[k] | sign;
    nshade++;
    return s;
}
STAGE void take_shades(void)
{
    u8 what = (u8)(cur->cgadsub & (0xC0 | 0x20 | 1 << lock)), sign = cur->cgadsub & 0x80;
    int on = !(cur->cgwsel & 0x30) && cur->cgadsub & (0x20 | 1 << lock);
    static const u8 none[3];
    if (what != shades_for || nshade > SHADES - 12) {
        shades_for = what;
        back_shaded = what >> 5 & 1;
        lay_shaded = what >> lock & 1;
        nshade = 1;
        one_shade = -1;
        for (int i = 0; i < SHADES; i++) shade_ok[i] = 0;
        repaint = 1;
    }
    if (!on || cur->nfix == 1) {
        s32 s = shade_of(on ? cur->fix[0].rgb : none, sign);
        if (s == one_shade)
            return;
        for (int l = 0; l < S2_LINES; l++) cshade[l] = (u8)s;
        one_shade = s;
        repaint = 1;
        return;
    }
    static u16 reshaded[S2_LINES];
    one_shade = -1;
    int bad = 0, end = ((wy + 231) & ~7) - wy;
    for (int i = 0; i < cur->nfix; i++) {
        s32 y = i ? cur->fix[i].y : (wy & ~7) - wy, y1 = i + 1 < cur->nfix ? cur->fix[i + 1].y : end;
        u8 s = (u8)shade_of(cur->fix[i].rgb, sign);
        for (; y < y1; y++)
            if (cshade[wy + y] != s) { cshade[wy + y] = s; reshaded[bad++] = (u16)(wy + y); }
    }
    if (bad > 160) repaint = 1;
    if (repaint || all_new || cc1 < cc0) return;
    painting();
    for (int i = 0; i < bad; i++) {     /* the shades stand still on the screen, the layer moves */
        s32 l = reshaded[i], r = l >> 3;
        if (r < cr0 || r > cr1) continue;
        paint_line(l);
        s2_dsp_put(S2D_FORGET);
        s2_dsp_put((u32)l & 255);
    }
}

/* The fixed colour on what the DSP draws.  Before take_colours() the pens' shade, after it the ones it
 * did not send. */
static u8 pens_again;
STAGE void sprite_shades(void)
{
    u32 n = cur->cgwsel & 0x30 ? 0 : cur->cgadsub;
    int bits = (int)(n >> 2 & 1) | (n & (headed || lock ? 1 : 2) ? 2 : 0) | (int)(n >> 2 & 4), lined = 0;
    const struct s2_fix *f = cur->fix;
    u8 was = dsp_lined;
    for (int i = 1; bits && i < cur->nfix; i++) {
        const u8 *a = cur->fix[i].rgb, *b = cur->fix[0].rgb;
        lined |= a[0] != b[0] || a[1] != b[1] || a[2] != b[2];
        if (cur->fix[i].y <= 112) f = cur->fix + i;
    }
    dsp_lined = 0;
    if (lined && headed) {
        if (n & 0xC0 || bits & 3) s2p_stat.unsupported |= 128;
        dsp_lined = !(n & 0xC0) && bits & 4;
        bits = 0;
    } else if (!(f->rgb[0] | f->rgb[1] | f->rgb[2]))
        bits = 0;
    else if ((lined || n & 0x40) && (bits & 5 || (bits && sec >= 0)))
        s2p_stat.unsupported |= 128;    /* (the one in the middle stands for all) */
    pens_again = (u8)(bits ^ dsp_bits);
    u8 sign = (u8)(n & 0x80);
    for (int k = 0; bits && k < 3; k++)
        if (dsp_shade[k] != (f->rgb[k] | sign)) { dsp_shade[k] = f->rgb[k] | sign; pens_again |= (u8)bits; }
    dsp_bits = (u8)bits;
    if (was && !dsp_lined) pens_again |= 4;
    if (was != dsp_lined) all_again = 1;
}
STAGE void dsp_shades(void)
{
    static u16 base[64];
    static u8 base_bright;
    if (pens_again) {
        u32 n = (pens_again & 1 ? 32 : 0) + (pens_again & 2 ? 96 : 0) + (pens_again & 4 ? 64 : 0);
        s2_dsp_put(S2D_PENS);
        s2_dsp_put(n);
        for (int i = 0; i < 256; i++)
            if (pens_again & (i < 32 ? 1 : i < 128 ? 2 : i < 192 ? 0 : 4)) {
                if (!(i & 31)) levels(pen_shade(i));
                s2_dsp_put((u32)i);
                s2_dsp_put(dimmed(pal555[i]));
            }
        pens_again = 0;
    }
    if (!dsp_lined) return;
    int anew = all_again || base_bright != old_bright, n = 0;
    for (int i = 0; i < 64; i++)
        if (base[i] != pal555[192 + i]) { base[i] = pal555[192 + i]; anew = 1; }
    base_bright = old_bright;
    if (anew) {
        all_again = 1;
        s2_dsp_put(S2D_SHADE);
        s2_dsp_put(0);
        s2_dsp_put(S2D_SHADEL);
        for (int i = 0; i < S2D_LEVELS; i++) { u32 v = i > 31 ? 31 : (u32)i; s2_dsp_put(dim(v | v << 5 | v << 10, 0) << 8 | 1); }
        for (int i = 0; i < 64; i++) for (int k = 0; k < 15; k += 5) s2_dsp_put(base[i] >> k & 31);
    }
    static u32 list[2 * S2D_SHADES + 1];
    for (int i = 0; i < cur->nfix; i++) {
        const u8 *c = cur->fix[i].rgb;
        if (c[0] != c[1] || c[1] != c[2]) s2p_stat.unsupported |= 128;
        if (n && list[n - 1] == c[1] + 1u) continue;
        if (n == 2 * S2D_SHADES) { s2p_stat.unsupported |= 128; break; }
        list[n++] = (u32)(cur->fix[i].y < 0 ? 0 : cur->fix[i].y);
        list[n++] = c[1] + 1u;
    }
    list[n++] = 255;
    s2_dsp_put(S2D_SHADE);
    s2_dsp_put(S2D_SHADEL);
    s2_dsp_put((u32)n);
    for (int i = 0; i < n; i++) s2_dsp_put(list[i]);
}

/* ---- the window --------------------------------------------------------------- */

#define COVER_ALL 56            /* 7 rows of 8 points */
static int coverage(const struct s2_band *d, int n)
{
    int k = 0;
    if (d->mode == 7 || !(d->tm >> n & 1))
        return 0;
    for (int y = 4; y < 224; y += 32)
        for (int x = 4; x < 256; x += 32) {
            u32 e = map_entry(d->sc[n], (u32)(x + d->hx[n]) >> 3, (u32)(y + d->vy[n] + 1) >> 3);
            k += !(pens_used((((u32)d->nba[0] >> 4 * n & 15) << 8) + (e & 0x3FF) & 2047) & 1);
        }
    return k;
}
static int same_for(const struct s2_band *a, const struct s2_band *b, int n)
{
    return a->mode != 7 && a->tm >> n & 1 && a->hx[n] == b->hx[n] &&
           (a->nba[0] >> 4 * n & 15) == (b->nba[0] >> 4 * n & 15);
}
/* The window has come to the end of the bitmaps: what it shows is copied to the other end.  The DSP
 * and the rings here see no difference: 256 lines, 1,536 pixels (its blocks repeat after 384, the cells after 512). */
static int inside(s32 x, s32 y) { return y >= S2_MARGIN && x >= 32 && (y + 224 + S2_MARGIN) * S2_PITCH + (x + 512) * 2 <= S2_BITMAP; }
STAGE int shift_window(s32 dx, s32 dy)
{
    s32 x = 0, y = 0, d, r, n = (cr1 - cr0 + 1) * 8;
    if (all_new || cc1 < cc0 || dx > 64 || dx < -64 || dy > 64 || dy < -64) return 0;
    if (wx + dx < 32) x = 1536;
    else if (wx + dx >= 1536 + 64) x = -1536;
    y = wy + dy < S2_LINES / 2 - 112 ? 256 : -256;
    if (!inside(wx + dx + x, wy + dy + y) || !inside(wx + x, wy + y)) return 0;
    d = y * S2_PITCH + x * 2;
    u8 *o = clean + cr0 * 8 * S2_PITCH + cc0 * 16;
    if (d > 0) o += (n - 1) * S2_PITCH;         /* (they may overlap) */
    s2_move(o + d, o, (u32)(cc1 - cc0 + 1) * 4, (u32)n, d > 0 ? -S2_PITCH : S2_PITCH);
    s2p_shift = d;
    s2p_shift_from = s2p_origin;
    r = y >> 3;
    for (s32 i = 0; i < cr1 - cr0 + 1; i++) {   /* (fewer rows than they move by) */
        s32 a = cr0 + i, b = a + r;
        int pieces = row_sig[a] == MIXED;
        if (pieces) mix[b] = mix[a];
        for (int k = 0; k < 64; k++) {  /* (each keeps being counted in used[]) */
            u32 e = cell[b][k], was = cell[a][k];
            cell[b][k] = was;
            cell[a][k] = e;
            if (IS_MIXED(e) || IS_MIXED(was))
                for (int j = 0; j < 4; j++) { u32 x = mixe[b][j][k]; mixe[b][j][k] = mixe[a][j][k]; mixe[a][j][k] = x; }
        }
        row_sig[b] = row_sig[a];
        inlive[b][0] = inlive[a][0]; inlive[b][1] = inlive[a][1];
        inlive[a][0] = inlive[a][1] = 0;
        for (int k = 0; k < 8; k++) { cshade[b * 8 + k] = cshade[a * 8 + k]; stale[b * 8 + k] = stale[a * 8 + k]; }
    }
    for (int i = 0; i < nlives; i++) lives[i].r = (u8)(lives[i].r + r);
    cr0 += r; cr1 += r;
    cc0 += x >> 3; cc1 += x >> 3;
    wx += x; wy += y;
    was_x += x; was_y += y;
    return 1;
}
/* 1 or 2: BG1 or BG2 alone takes the fixed colour, and it is not black.  Only the locked layer can be shaded. */
static int shaded_alone(void)
{
    int n = cur->cgwsel & 0x30 ? 0 : cur->cgadsub & 3;
    if (n == 3) n = 0;
    for (int i = 0; n && i < cur->nfix; i++)
        if (cur->fix[i].rgb[0] | cur->fix[i].rgb[1] | cur->fix[i].rgb[2]) return n;
    return 0;
}
static const struct s2_band *mb;        /* the band the window stands for */
static int moved_away;                  /* nothing in the bitmap is of use */
STAGE void choose_layer(void)
{
    static int started, had_head, had_shaded;
    static struct s2_band held;
    const struct s2_band *m = &cur->band[cur->nband - 1];
    int was = lock, head = 0, shaded;
    for (int b = 0; b < cur->nband; b++) {
        if (cur->band[b].y0 <= 100 && cur->band[b].y1 > 100) m = &cur->band[b];
        head |= cur->band[b].mode == 7;
    }
    shaded = head ? 0 : shaded_alone();     /* (beside a head the DSP has no second layer: the one that is seen) */
    if (m->mode == 7)
        m = &cur->band[0];
    if (m->mode != 7 && (m->tm & 3) == 1) lock = 0;
    else if (m->mode != 7 && (m->tm & 3) == 2) lock = 1;
    else if (!started || head != had_head || shaded != had_shaded || (shaded == 2 && !was) || (picture & 15) == 0) {
        int a = coverage(m, 0), b = coverage(m, 1);
        /* (nothing is seen of a shaded BG2 behind a BG1 that covers all) */
        lock = shaded && !(shaded == 2 && a == COVER_ALL) ? shaded - 1 : a >= (was == 0 ? 28 : 40) ? 0 : b >= (was == 1 ? 16 : 28) ? 1 : 0;
    }
    had_head = head;
    had_shaded = shaded;
    s32 dx = ((m->hx[lock] - lock_h + 512) & 1023) - 512, dy = ((m->vy[lock] + 1 - lock_v + 512) & 1023) - 512;
    moved_away = !started || lock != was || ((held.nba[0] ^ m->nba[0]) >> 4 * lock & 15) || dx > 256 || dx < -256 || dy > 224 || dy < -224;
    if (moved_away) clean_all();
    started = 1;
    held = *m;
    lb = &held;
    mb = m;
}
STAGE void place_window(void)
{
    const struct s2_band *m = mb;
    s32 h = m->hx[lock], v = m->vy[lock] + 1;
    s32 dx = ((h - lock_h + 512) & 1023) - 512, dy = ((v - lock_v + 512) & 1023) - 512;
    tile_base = ((u32)m->nba[0] >> 4 * lock & 15) << 8;
    if (moved_away || (!inside(wx + dx, wy + dy) && !shift_window(dx, dy))) {
        wx = 64 + (h & 7);
        wy = (dy < 0 ? (S2_LINES >> 1) : 64) + (v & 7);
        clean_all();
        s2p_stat.rebased++;
    } else {
        old_wy = wy;
        wx += dx;
        wy += dy;
    }
    lock_h = h;
    lock_v = v;
    int n = 0;
    old_nparts = any_fine ? nparts : 0;
    for (int i = 0; i < old_nparts; i++) old_parts[i] = parts[i];
    int was_fine = any_fine && !all_new, others = 0;
    any_fine = 0;
    for (int b = 0; b < cur->nband; b++) {
        const struct s2_band *d = &cur->band[b];
        s16 same = (s16)same_for(d, m, lock);
        struct part g = {.y0 = d->y0, .y1 = d->y1, .same = same};
        if (same) { g.sc = d->sc[lock]; g.dty = (s16)((d->vy[lock] - m->vy[lock]) >> 3); g.fine = (d->vy[lock] - m->vy[lock]) & 7; g.cols = d->mode == 2; }
        any_fine |= g.fine;
        others |= g.dty;
        if (n && parts[n - 1].same == same && (!same || (parts[n - 1].sc == g.sc && parts[n - 1].dty == g.dty && parts[n - 1].fine == g.fine && parts[n - 1].cols == g.cols))) parts[n - 1].y1 = d->y1;     /* (one part) */
        else parts[n++] = g;
    }
    nparts = n;
    window++;
    any_fine |= was_fine && others;
    behind[0] = 0;
    behind[1] = 224;
    for (int i = 0; i < n && parts[i].same; i++) behind[0] = parts[i].y1;
    for (int i = n; i-- > 1 && parts[i].same;) behind[1] = parts[i].y0;
}

/* ---- the head's place ------------------------------------------------------------ */

static s32 s13(u32 v) { return (s32)((v & 0x1FFF) ^ 0x1000) - 0x1000; }

/* p / q as 17.6, down */
static s32 ratio(s32 p, s32 q)
{
    s32 n = p * 64, r;
    if (q < 0) { q = -q; n = -n; }
    r = n >= 0 ? n / q : -((-n + q - 1) / q);
    return r < -0x3FFFFF ? -0x3FFFFF : r > 0x3FFFFF ? 0x3FFFFF : r;
}
STAGE void head(s32 *f)
{
    const struct s2_band *d = 0;
    s32 y0 = 224, y1 = 224;
    for (int b = 0; b < cur->nband; b++)
        if (cur->band[b].mode == 7 && cur->band[b].tm & 1) {
            if (!d) { d = &cur->band[b]; y0 = d->y0; }
            y1 = cur->band[b].y1;
        }
    f[S2F_M7Y0] = f[S2F_M7Y1] = 224;
    if (!d)
        return;
    s32 a = (s16)cur->m7[0], b = (s16)cur->m7[1], c = (s16)cur->m7[2], e = (s16)cur->m7[3];
    s32 cx = s13(cur->m7[4]), cy = s13(cur->m7[5]);
    m7_cy = cy;
    if (isle_stale & 1 || !isle_ok)
        isle_find();
    else if (isle_stale) {              /* the eye, the jaw: a few cells */
        if (isle_stale & 4) {
            for (const u8 *p = isle[0]; p < isle[0] + ISLE_H * ISLE_W; p++)
                if (char_new[*p]) {
                    int k = (int)(p - isle[0]);
                    isle_new[0][k] = 0;
                    send_texel(k % ISLE_W, k / ISLE_W);
                }
            for (int i = 0; i < 64; i++) ((u32 *)char_new)[i] = 0;
        }
        if (isle_stale & 2)
            for (int i = 0; i < ISLE_H * ISLE_W; i += 4)
                if (*(u32 *)(isle_new[0] + i))
                    for (int k = i; k < i + 4; k++)
                        if (isle_new[0][k]) { isle_new[0][k] = 0; send_texel(k % ISLE_W, k / ISLE_W); }
        isle_stale = 0;
    }
    if (!isle_ok)
        return;
    /* the scroll registers are 13 bits, and the difference to the centre is cut to 10 and a sign */
    s32 dx = s13((u32)d->hx[0]) - cx, dy = s13((u32)d->vy[0]) - cy;
    dx = dx & 0x2000 ? dx | ~0x3FF : dx & 0x3FF;
    dy = dy & 0x2000 ? dy | ~0x3FF : dy & 0x3FF;
    /* the SNES cuts each product to steps of a quarter texel; the row's own (B y, D y) is the DSP's */
    s32 cu = (a * dx & ~63) + (b * dy & ~63) + (cx << 8) - (isle_u << 11), cv = (c * dx & ~63) + (e * dy & ~63) + (cy << 8) - (isle_v << 11);
    f[S2F_M7Y0] = y0; f[S2F_M7Y1] = y1; f[S2F_M7VR] = 0;
    f[S2F_M7A] = a; f[S2F_M7B] = b; f[S2F_M7C] = c; f[S2F_M7D] = e;
    f[S2F_M7CU] = cu; f[S2F_M7CV] = cv;
    /* where a row enters and leaves the texture: x = (0 - cu - b y) / a and so on */
    const s32 far = 0x3FFFFF, w[2] = {ISLE_W * 8 * 256, ISLE_H * 8 * 256}, p[2] = {a, c}, q[2] = {b, e}, k[2] = {cu + b * (y0 + 1), cv + e * (y0 + 1)};
    for (int i = 0; i < 2; i++) {
        s32 *o = f + (i ? S2F_M7VL : S2F_M7UL), s = p[i] < 0 ? -p[i] : p[i];
        if (!s) {                       /* upright: a row is inside or outside as a whole */
            o[0] = -far; o[1] = 0; o[2] = 2 * far;
            if (!i) { f[S2F_M7Y1] = y0; continue; }
            while (y0 < y1 && (u32)((e * (y0 + 1) & ~63) + cv) >= (u32)w[1]) y0++;
            while (y1 > y0 && (u32)((e * y1 & ~63) + cv) >= (u32)w[1]) y1--;
            f[S2F_M7Y0] = y0; f[S2F_M7Y1] = y1;
            f[S2F_M7UL] += (y0 - d->y0) * f[S2F_M7US];
            continue;
        }
        if (i) f[S2F_M7VR] = 0x7FFFFF / s;
        o[0] = ratio(p[i] > 0 ? -k[i] : w[i] - k[i], p[i]) - 26;    /* (the cut steps: up to a quarter texel) */
        o[1] = ratio(-q[i], p[i]);
        o[2] = ratio(w[i], s) + 52;
    }
}

/* ---- the registers ----------------------------------------------------------------- */

/* The bands are worked out from the registers, the interrupts' writes and the HDMA tables.  What
 * makes them differ from one picture to the next is mostly the scroll values alone, so
 * two lists are kept with them: the bytes the division into bands hangs on (look), and where
 * each band's scroll values were found (take). */
#ifdef __m68k__
enum { HI, LO };                /* the bytes of a u16 */
#else
enum { LO, HI };
#endif
struct pair { const u8 *lo, *hi; };
static struct { const u8 *p; u8 v, pad[3]; } look[256];
static struct { struct pair from; s16 *to; u16 mask; } take[S2_BANDS * 6];
static struct { const u8 *p; s16 y; } fixed[16];        /* and the writes to the fixed colour */
static int nlook, ntake, nfixed, keep;  /* keep: the three are complete */
static struct {
    u8 r[64], old, m7old, changed;
    s16 oldk;                   /* which scroll register was written last, or -1 */
    const u8 *oldp;
    struct pair at[8], m7at[2];
    u8 split[8];                /* its value is not two bytes written one after the other */
    s32 o[8];
    u16 mh, mv;
} rs;
static void hangs_on(const u8 *p)
{
    if (nlook == sizeof look / sizeof *look) { keep = 0; return; }
    look[nlook].p = p;
    look[nlook++].v = *p;
}
static void fix_write(struct s2p_in *in, int y, u32 v)
{
    struct s2_fix *f = &in->fix[in->nfix - 1];
    if (f->y != y && in->nfix < S2_FIXES) {
        f[1] = *f;
        (++f)->y = (s16)y;
        in->nfix++;
    }
    for (int k = 0; k < 3; k++)
        if (v >> (5 + k) & 1) f->rgb[k] = v & 31;
}
static void reg_write(struct s2p_in *in, int y, u32 g, const u8 *p)
{
    u32 v = *p;
    if (g >= 0x0D && g <= 0x14) {
        u32 k = g - 0x0D;
        s32 w = (s32)(k & 1 ? v << 8 | rs.old : v << 8 | (rs.old & ~7u) | ((u32)rs.o[k] >> 8 & 7));
        rs.old = (u8)v;
        rs.split[k] = rs.oldk != (s16)k;
        rs.at[k].lo = rs.oldp;
        rs.at[k].hi = p;
        rs.oldk = (s16)k;
        rs.oldp = p;
        if (k < 2) {
            if (k) rs.mv = (u16)(v << 8 | rs.m7old); else rs.mh = (u16)(v << 8 | rs.m7old);
            rs.m7old = (u8)v;
            rs.m7at[k] = rs.at[k];
        }
        if (k != 4 && k < 6) rs.changed = 1;
        rs.o[k] = w;
    } else if (g == 0x32) {
        if (nfixed == sizeof fixed / sizeof *fixed) keep = 0;
        else { fixed[nfixed].p = p; fixed[nfixed++].y = (s16)y; }
        fix_write(in, y, v);
    } else if (g < 64) {
        hangs_on(p);
        if (rs.r[g] == v)
            return;
        rs.r[g] = (u8)v;
        if (g == 5 || g == 7 || g == 8 || g == 9 || g == 0x0B || g == 0x0C || g == 0x2C) rs.changed = 1;
    }
}
/* An HDMA channel on its way down the picture */
struct chan { s32 y, left; const u8 *t, *d, *regs; };
static const u8 unit_size[8] = {1, 2, 2, 4, 4, 4, 2, 4};
static void chan_next(struct chan *c)   /* its next table entry */
{
    u32 k = *c->t;
    hangs_on(c->t++);
    c->left = 0;
    if (!k) { c->y = 224; return; }
    c->d = c->t;
    if (c->regs[0] & 0x40) {
        hangs_on(c->t);
        hangs_on(c->t + 1);
        c->d = s2_bus(c->regs[7], (u32)(c->t[0] | c->t[1] << 8));
        c->t += 2;
    } else c->t += (k > 0x80 ? k & 0x7F : 1) * unit_size[c->regs[0] & 7];
    c->left = (s32)(k > 0x80 ? k & 0x7F : k);
    if (k > 0x80) c->left |= 0x100;     /* a unit for every line */
}
/* finely: bands that only happen to be alike are kept apart.  0: there are too many of them */
STAGE int bands_anew(struct s2p_in *in, const u8 *regs, const s16 *ofs, const struct s2_event *ev, int nev, int finely)
{
    static const u8 off[8][4] = {{0}, {0, 1}, {0, 0}, {0, 0, 1, 1}, {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0}, {0, 0, 1, 1}};
    static const u8 matter[] = {5, 7, 8, 9, 0x0B, 0x0C, 0x2C}, chregs[] = {0, 1, 2, 3, 4, 7};
    static struct chan ch[8];
    static struct pair from[S2_BANDS][6];
    int n = 0, i = 0, y = 0, nch = 0;
    keep = finely;
    nlook = ntake = nfixed = 0;
    for (u32 k = 0; k < sizeof matter; k++) hangs_on(regs + matter[k]);
    for (int k = 0; k < nev; k++) { hangs_on(&ev[k].line); hangs_on(&ev[k].reg); }
    for (int k = 0; k < 16; k++) ((u32 *)rs.r)[k] = ((const u32 *)regs)[k];
    for (int k = 0; k < 8; k++) {
        rs.o[k] = (u16)ofs[k];
        rs.at[k].lo = (const u8 *)&ofs[k] + LO;
        rs.at[k].hi = (const u8 *)&ofs[k] + HI;
        rs.split[k] = 0;
    }
    rs.mh = in->m7[6]; rs.mv = in->m7[7];
    for (int k = 0; k < 2; k++) {
        rs.m7at[k].lo = (const u8 *)&in->m7[6 + k] + LO;
        rs.m7at[k].hi = (const u8 *)&in->m7[6 + k] + HI;
    }
    rs.old = rs.m7old = 0;
    rs.oldk = -1;
    rs.oldp = 0;
    rs.changed = 1;
    in->fix[0].y = 0;
    in->nfix = 1;
    for (u32 k = 0, on = in->hdmaen; on; k++, on >>= 1)
        if (on & 1) {
            struct chan *c = &ch[nch++];
            c->regs = in->hdma + 16 * k;
            for (u32 j = 0; j < sizeof chregs; j++) hangs_on(c->regs + chregs[j]);
            c->t = s2_bus(c->regs[4], (u32)(c->regs[2] | c->regs[3] << 8));
            c->y = 0;
            chan_next(c);
        }
    while (y < 224) {
        int next = 224;
        for (; i < nev && ev[i].line <= y; i++) reg_write(in, y, ev[i].reg, &ev[i].val);
        if (i < nev && ev[i].line < next) next = ev[i].line;
        for (int k = 0; k < nch; k++) {
            struct chan *c = &ch[k];
            if (c->y == y) {
                u32 mode = c->regs[0] & 7, size = unit_size[mode];
                for (u32 j = 0; j < size; j++) reg_write(in, y, (u32)c->regs[1] + off[mode][j], c->d + j);
                if (c->left > 0x101) { c->left--; c->d += size; c->y++; }
                else {
                    c->y += c->left & 0xFF;
                    chan_next(c);
                }
            }
            if (c->y < next) next = c->y;
        }
        if (rs.changed) {
            struct s2_band *b = &in->band[n];
            rs.changed = 0;
            b->y0 = (s16)y; b->y1 = 224; b->pad = 0;
            b->mode = rs.r[5] & 7; b->tm = rs.r[0x2C];
            for (int k = 0; k < 3; k++) {
                b->sc[k] = rs.r[7 + k];
                b->hx[k] = (s16)(rs.o[2 * k] & 0x3FF);
                b->vy[k] = (s16)(rs.o[2 * k + 1] & 0x3FF);
            }
            b->nba[0] = rs.r[0x0B]; b->nba[1] = rs.r[0x0C];
            if (b->mode == 7) { b->hx[0] = (s16)(rs.mh & 0x1FFF); b->vy[0] = (s16)(rs.mv & 0x1FFF); }
            int d = !n;
            for (u32 k = 1; !d && k < sizeof *b / 4; k++) d = ((u32 *)b)[k] != ((u32 *)(b - 1))[k];
            if (finely) {
                for (int k = 0; k < 6; k++) {
                    from[n][k] = b->mode == 7 && k < 2 ? rs.m7at[k] : rs.at[k];
                    if (!d) d = from[n][k].lo != from[n - 1][k].lo || from[n][k].hi != from[n - 1][k].hi;
                    if (rs.split[k]) keep = 0;
                }
            }
            if (d) {
                if (n) b[-1].y1 = (s16)y;
                if (n < S2_BANDS - 1) n++;
                else if (finely) return 0;
            }
        }
        y = next;
    }
    in->nband = n;
    for (int b = 0; keep && b < n; b++)
        for (int k = 0; k < 6; k++) {
            take[ntake].from = from[b][k];
            take[ntake].to = k & 1 ? &in->band[b].vy[k >> 1] : &in->band[b].hx[k >> 1];
            take[ntake++].mask = in->band[b].mode == 7 && k < 2 ? 0x1FFF : 0x3FF;
        }
    return 1;
}
void s2p_bands(struct s2p_in *in, const u8 *regs, const s16 *ofs, const struct s2_event *ev, int nev)
{
    static int was_on = -1, was_nev;
    if (keep && in->hdmaen == was_on && nev == was_nev) {
        int i = 0;
        while (i < nlook && *look[i].p == look[i].v) i++;
        if (i == nlook) {
            for (i = 0; i < ntake; i++) *take[i].to = (s16)((*take[i].from.hi << 8 | *take[i].from.lo) & take[i].mask);
            in->fix[0].y = 0;
            in->nfix = 1;
            for (i = 0; i < nfixed; i++) fix_write(in, fixed[i].y, *fixed[i].p);
            return;
        }
    }
    was_on = in->hdmaen;
    was_nev = nev;
    if (!bands_anew(in, regs, ofs, ev, nev, 1)) bands_anew(in, regs, ofs, ev, nev, 0);
}

#ifdef S2D_LAYER
/* The DSP has nothing of the layer any more */
static void sec_lost(void)
{
    sec = -1;
    for (int i = 0; i < S2D_NTILES; i++) {
        place_of[place_tile[i]] = 0;
        place_tile[i] = 0;
    }
}

/* The head's texture lies where the DSP has the layer, so a picture has one or the other, and
 * after a change everything goes there again.  Before take_vram(), which sends the layer's
 * tiles that change: none may come while there is a head. */
static void head_or_layer(void)
{
    int is = 0;
    for (int b = 0; b < cur->nband; b++)
        is |= cur->band[b].mode == 7 && cur->band[b].tm & 1;
    if (is == headed)
        return;
    if (is) {
        isle_ok = 0;
        isle_stale = 7;
    } else
        s2_dsp_layer();
    sec_lost();
    star_stale = 1;
    headed = is;
}
#endif

/* ---- a picture --------------------------------------------------------------- */

u8 *s2p_picture(const struct s2p_in *in)
{
    static s32 rx;
    s32 f[S2F_WORDS] = {0};
    cur = in;
    vr = in->vram;
    picture++;
    s2p_shift = 0;
    s2p_left_out |= s2p_stat.unsupported;
    for (u32 i = 0; i < sizeof s2p_stat / 4; i++) ((u32 *)&s2p_stat)[i] = 0;
    if (picture == 1) clean_all();
    /* VRAM and colours for the cells that stay are taken with the old window; the new one's cells follow */
#ifdef S2D_LAYER
    head_or_layer();
#endif
    take_vram(!in->vtiles || picture == 1);
    choose_layer();
    take_cells();
    place_window();
    take_shades();
    sprite_shades();
    take_colours();
    dsp_shades();
    rows_changed();
    columns_moved();
    clean_moved();
    if (repaint) paint_all();
#ifdef S2D_LAYER
    if (!headed) {
        second();
        stars();
    }
#endif
    text();
    head(f);
    if (all_new) { was_x = wx; was_y = wy; }
    rx = wx % S2D_RING;
    f[S2F_B0] = rx / 12;
    f[S2F_OFF] = rx % 12;
    f[S2F_RY] = wy & 255;
    f[S2F_ALL] = all_new || repaint || all_again || wx - was_x > 120 || was_x - wx > 120 || wy - was_y > 100 || was_y - wy > 100;
    was_x = wx;
    was_y = wy;
    all_new = repaint = all_again = 0;
    f[S2F_BEHIND0] = behind[0];
    f[S2F_BEHIND1] = behind[1];
    s2_dsp_put(S2D_FRAME);
    for (int i = 0; i < S2F_WORDS; i++) s2_dsp_put((u32)f[i] & 0xFFFFFF);
    s2_dsp_words(in->oam, 271);
    s2_dsp_last(in->oam + 542);         /* the DSP starts with it */
    u8 *w = page + wy * S2_PITCH + wx * 2;
    s2p_origin = w - 2 * (rx % 12);
    return w;
}

void s2p_init(u8 *c, u8 *p)
{
    clean = c;
    page = p;
    static const u8 cycled[] = {42, 43, 44, 45, 62, 63, 81, 82, 83, 84, 85, 86, 87, 88, 94, 101, 103, 104, 111};
    for (u32 i = 0; i < sizeof cycled; i++) {
        live[cycled[i]] = 1;
        livemask[cycled[i] >> 4] |= (u16)(1 << (cycled[i] & 15));
    }
    for (int i = 0; i < 256; i++) {
        spread[i] = 0;
        for (int b = 0; b < 8; b++)
            if (i >> b & 1) {
                spread[i] |= 1u << 4 * b;
                for (int k = 0; k < 4; k++) {
                    planes[0][k][i] |= 1u << (4 * b + k);
                    planes[1][k][i] |= 1u << (4 * (7 - b) + k);
                }
            }
        pal555[i] = 0xFFFF;
    }
    old_bright = 0xFF;
}
/* The DSP has just been booted: the next picture tells it everything again */
void s2p_restart(void)
{
    picture = 0;
    isle_ok = 0;
    isle_stale = 7;
    text_for.any = 0;
    text_stale = 2;
#ifdef S2D_LAYER
    sec_lost();
    headed = 0;                         /* (the boot leaves the layer's code in its place) */
#endif
#ifdef S2D_STARS
    star_stale = 1;
#endif
}
