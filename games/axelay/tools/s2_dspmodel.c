/* s2_dspmodel.c: stage 2's DSP program (falcon/dsp/s2obj.asm) as plain C: the
 * same commands in (src/s2_dsp.h), the same list out, word for word.  The
 * reference the assembly is checked against (tools/s2_host2.c). */
#include <stdlib.h>
#include <string.h>
#include "s2_types.h"
#define S2D_WITH_LAYER
#include "s2_dsp.h"
#include "s2_dspmodel.h"

static u8 tile[512][8][8];              /* sprite tiles, a pen a pixel */
static u32 rgb[256];
static u8 changed[256];
static u32 shtab[S2D_SHADEL + 2 * S2D_SHADES + 1];      /* SHADE */
static int shon;
static u8 mask[256][S2D_RING];          /* the locked background is opaque */
static u8 fresh[256][48];               /* cells drawn anew, by row and column of the ring */
static u8 tex[S2D_TEXH][S2D_TEXW];
static struct { int x, y, base; u8 px[8][8]; } txt[S2D_TEXTS];
static int ntxt;
static s32 code[5];
static u8 kept[256][S2D_RING];          /* the last picture, by line of the bitmap */
static u8 known[256][32];               /* and which blocks of it are */
static u8 ntile[S2D_NTILES][8][8];      /* the second layer */
static u32 ncell[S2D_NROWS * S2D_NCOLS];
static struct { int y0, y1, x, col, row; u32 line; } nband[4];
static u32 ncolumn[33];
static int nnband;
static u32 star[S2D_NSTARS];
static u8 starx[256];
static int nstar;
struct s2m_stat s2m_stat;
int s2m_limit, s2m_first;
u8 s2m_rows[224][S2D_ROW];

/* The SNES's own limit, for the comparison with snes9x only: 32 sprites a row
 * from OAM entry s2m_first on, 34 of their tiles, the first ones left out.  The
 * game turns the order (s2m_first) from picture to picture when a line has too
 * many ($02ACDC), so that they flicker.  The DSP program draws them all. */
static void limit(const u32 *oam, int y, u8 *gone)
{
    int list[128], vis[128], n = 0, tiles = 34;
    memset(gone, 0, 128);
    if (!s2m_limit) return;
    memset(gone, 1, 128);
    for (int j = 0; j < 128 && n < 32; j++) {
        int i = (j + s2m_first) & 127;
        int xy = (int)oam[2 * i], h = (int)oam[256 + (i >> 3)], bits = (i & 4 ? h : h >> 8) >> 2 * (i & 3) & 3, s = bits & 2 ? 16 : 8;
        int x = (xy >> 8) - (bits & 1 ? 256 : 0);
        if (x == -256) x = 0;           /* (counts as a sprite and for its tiles) */
        if (((y - (xy & 255)) & 255) >= s || x <= -s) continue;
        list[n] = i;
        vis[n] = x < 0 ? (s + x + 7) >> 3 : x + s > 256 ? (256 - x + 7) >> 3 : s >> 3;
        tiles -= vis[n++];
    }
    for (int k = 0; k < n; k++) {
        tiles += vis[k];
        gone[list[k]] = tiles <= 0;
    }
}

static s32 sx(u32 v) { return (s32)((v & 0xFFFFFF) ^ 0x800000) - 0x800000; }

/* And its rule that only the order decides between sprites, whatever their
 * priorities (-1: no sprite there) */
static void owners(const u32 *oam, int y, const u8 *gone, int *own)
{
    for (int x = 0; x < 256; x++) own[x] = -1;
    if (!s2m_limit) return;
    for (int j = 127; j >= 0; j--) {
        int i = (j + s2m_first) & 127, xy = (int)oam[2 * i], na = (int)oam[2 * i + 1], h = (int)oam[256 + (i >> 3)];
        int bits = (i & 4 ? h : h >> 8) >> 2 * (i & 3) & 3, s = bits & 2 ? 16 : 8, x = (xy >> 8) - (bits & 1 ? 256 : 0), r = (y - (xy & 255)) & 255;
        if (r >= s || x <= -s || gone[i]) continue;
        if (na & 0x80) r = s - 1 - r;
        for (int k = 0; k < s; k++) {
            int px = na & 0x40 ? x + s - 1 - k : x + k;
            if (px >= 0 && px < 256 && tile[(na & 1) << 8 | (((na >> 8) + (r >> 3) * 16 + (k >> 3)) & 255)][r & 7][k & 7]) own[px] = i;
        }
    }
}

static u16 *out;
static int nout;
static void emit(u32 v) { out[nout++] = (u16)v; }

#define OVER 16                         /* what sprites reach beyond the row's blocks */

/* a row's sprites of priorities p0 to p1, back to front */
static void sprites(const u32 *oam, int y, int p0, int p1, u8 *line, const u8 *gone, const int *own)
{
    for (int prio = p0; prio <= p1; prio++)
        for (int j = 127; j >= 0; j--) {
            int i = (j + s2m_first) & 127;
            int xy = (int)oam[2 * i], na = (int)oam[2 * i + 1], h = (int)oam[256 + (i >> 3)];
            int bits = (i & 4 ? h : h >> 8) >> 2 * (i & 3) & 3, s = bits & 2 ? 16 : 8;
            int x = (xy >> 8) - (bits & 1 ? 256 : 0), oy = xy & 255, name = (na >> 8) | (na & 1) << 8, at = na & 255;
            int r = (y - oy) & 255;
            if ((at >> 4 & 3) != prio || r >= s || x <= -s || gone[i])
                continue;
            if (at & 0x80) r = s - 1 - r;
            s2m_stat.objrows++;
            for (int k = 0; k < s; k++) {
                int t = (name & 0x100) | ((name + (r >> 3) * 16 + (k >> 3)) & 255);
                u8 p = tile[t][r & 7][k & 7];
                int px = at & 0x40 ? x + s - 1 - k : x + k;
                if (p && (!s2m_limit || px < 0 || px > 255 || own[px] == i)) line[px] = (u8)(128 + (at >> 1 & 7) * 16 + p);
            }
        }
}
static void head(const u32 *f, int y, u8 *line)
{
    int n = y - (int)f[S2F_M7Y0];
    if (y < (int)f[S2F_M7Y0] || y >= (int)f[S2F_M7Y1])
        return;
    s32 ul = sx(f[S2F_M7UL]) + n * sx(f[S2F_M7US]), vl = sx(f[S2F_M7VL]) + n * sx(f[S2F_M7VS]);
    s32 uh = ul + sx(f[S2F_M7UW]), vh = vl + sx(f[S2F_M7VW]);
    s32 lo = ul > vl ? ul : vl, hi = uh < vh ? uh : vh;
    lo = lo < 0 ? 0 : (lo + 63) >> 6;           /* first and last pixel; the border takes what is off by one */
    hi = hi >= 256 * 64 ? 255 : hi < 0 ? -1 : hi >> 6;
    s32 u = sx(f[S2F_M7A]) * lo + (sx(f[S2F_M7B]) * (y + 1) & ~63) + sx(f[S2F_M7CU]);
    s32 v = sx(f[S2F_M7C]) * lo + (sx(f[S2F_M7D]) * (y + 1) & ~63) + sx(f[S2F_M7CV]);
    if (lo <= hi) s2m_stat.headrows++;
    for (s32 x = lo; x <= hi; x++, u += sx(f[S2F_M7A]), v += sx(f[S2F_M7C])) {
        s32 tu = (u >> 8) + 1, tv = (v >> 8) + 1;
        s2m_stat.headpx++;
        if (tu < 0 || tv < 0 || tu >= S2D_TEXW || tv >= S2D_TEXH) {
            int d = tu < 0 ? -tu : tv < 0 ? -tv : tu >= S2D_TEXW ? tu - S2D_TEXW + 1 : tv - S2D_TEXH + 1;
            s2m_stat.bad++;
            if (d > (int)s2m_stat.badmost) s2m_stat.badmost = (u32)d;
            continue;
        }
        if (tex[tv][tu]) line[x] = tex[tv][tu];
    }
}

static void layer(int y, int front, u8 *line)
{
    for (int b = 0; b < nnband; b++)
        if (y >= nband[b].y0 && y < nband[b].y1)
            for (int i = 0; i < 33; i++) {
                int all = nband[b].line != S2D_COLS, l = (int)(all ? nband[b].line : ncolumn[i]);
                if (l == S2D_COLS) continue;
                l += y - nband[b].y0;
                if (!all) l &= 255;
                u32 w = ncell[(nband[b].row + (l >> 3)) * S2D_NCOLS + (nband[b].col + i) % S2D_NCOLS];
                if (!w || !(w & S2D_FRONT) != !front) continue;
                s2m_stat.cellrows++;
                for (int k = 0; k < 8; k++) {
                    u8 p = ntile[w & 255][w >> 9 & 1 ? 7 - (l & 7) : l & 7][w >> 8 & 1 ? 7 - k : k];
                    if (p) line[nband[b].x + 8 * i + k] = (u8)((w >> 16) + p);
                }
            }
}
static void frame(const u32 *f, const u32 *oam)
{
    int b0 = (int)f[S2F_B0], off = (int)f[S2F_OFF], ry = (int)f[S2F_RY], start = nout;
    int pos = 0;                        /* of the walker, pixels from the origin */
    memset(&s2m_stat, 0, sizeof s2m_stat);
    if (f[S2F_ALL]) memset(known, 0, sizeof known);
    for (int y = 224; y < 256; y++) memset(known[(ry + y) & 255], 0, sizeof *known);
    const u32 *sh = shtab + S2D_SHADEL;
    for (int y = 0; y < 224; y++) {
        for (; shon && sh[0] <= (u32)y; sh += 2)
            for (int i = 0; i < 64; i++) {
                const u32 *l = shtab + S2D_SHADEB + 3 * i, *g = shtab + sh[1] - 1;
                rgb[192 + i] = (g[l[0]] & 0xF80000 | g[l[1]] & 0x07E000 | g[l[2]] & 0x1F00) >> 8;
            }
        u8 buf[OVER + S2D_ROW + 32], *row = buf + OVER, *line = row + off, gone[128];
        int Y = (ry + y) & 255, own[256];
        memset(buf, 0, sizeof buf);
        limit(oam, y, gone);
        owners(oam, y, gone, own);
        for (int i = 0; i < nstar; i++)
            if ((int)(star[i] >> 16) == y) line[((star[i] >> 8) - starx[y]) & 255] = (u8)star[i];
        sprites(oam, y, 0, 0, line, gone, own);
        layer(y, 0, line);
        if (y < (int)f[S2F_BEHIND0] || y >= (int)f[S2F_BEHIND1])
            for (int p = 0; p < S2D_ROW; p++)
                if (mask[Y][(b0 * 12 + p) % S2D_RING]) row[p] = 0;
        head(f, y, line);
        sprites(oam, y, 1, 2, line, gone, own);
        layer(y, 1, line);
        sprites(oam, y, 3, 3, line, gone, own);
        for (int i = 0; i < ntxt; i++)
            if (y >= txt[i].y && y < txt[i].y + 8)
                for (int k = 0; k < 8; k++)
                    if (txt[i].px[y - txt[i].y][k]) line[txt[i].x + k] = (u8)(txt[i].base + txt[i].px[y - txt[i].y][k]);
        memcpy(s2m_rows[y], row, S2D_ROW);
        /* against the row the page has there */
        if (y * 512 - pos >= 8192) {            /* (a skip's 16 bits) */
            emit((u32)code[0]);
            emit(16384);
            pos += 8192;
        }
        u8 want[2][S2D_ROW + 1];                /* CLEAN, LIT */
        memset(want, 0, sizeof want);
        for (int b = 0; b < S2D_BLOCKS; b++) {
            int B = (b0 + b) & 31;
            u8 *r = row + b * 12, *o = kept[Y] + B * 12;
            int force = !known[Y][B] || fresh[Y][B * 12 >> 3] || fresh[Y][(B * 12 + 11) >> 3], differ = force, some = 0;
            for (int k = 0; k < 12; k++) { differ |= r[k] != o[k] || changed[r[k]]; some |= r[k]; }
            for (int k = 0; k < 12; k++) {
                want[1][b * 12 + k] = differ && r[k];
                want[0][b * 12 + k] = differ && !r[k] && (force || o[k]);
                s2m_stat.covered += r[k] != 0;
                o[k] = r[k];
            }
            /* what is lit in gaps of one or two pixels between clean ones comes after them: clear it, too */
            for (int k = 0, e = -9; k < 12; k++)
                if (want[0][b * 12 + k]) {
                    if (k - e <= 3) while (++e < k) want[0][b * 12 + e] = 1;
                    e = k;
                }
            s2m_stat.differ += (u32)differ;
            s2m_stat.groups += some != 0;
            known[Y][B] = 1;
        }
        for (int kind = 0; kind < 2; kind++)    /* the row's CLEAN runs, then its LIT ones */
            for (int p = 0; p < S2D_ROW; p++)
                if (want[kind][p]) {
                    int n = 0;
                    while (want[kind][p + n]) n++;
                    emit((u32)(kind == 1 ? n & 1 ? code[1] - (n - 1) : code[0] - n : n & 1 ? code[3] - 2 * (n - 1) : code[2] - 2 * n));
                    emit((u32)(2 * (y * 512 + p - pos)));
                    for (int k = 0; k < n && kind == 1; k++) emit(rgb[row[p + k]]);
                    *(kind == 1 ? &s2m_stat.lit : &s2m_stat.clean) += (u32)n;
                    s2m_stat.runs++;
                    p += n - 1;
                    pos = y * 512 + p + 1;
                }
        for (int b = S2D_BLOCKS; b < 32; b++) known[Y][(b0 + b) & 31] = 0;
    }
    nnband = 0;
    memset(fresh, 0, sizeof fresh);
    memset(changed, 0, sizeof changed);
    shon = 0;
    emit((u32)code[4]);
    emit((u32)(nout - start + 1));
    for (int i = 0; i < S2D_PAD; i++) emit(0);
}

int s2m_run(const u32 *w, int n, u16 *to)
{
    const u32 *e = w + n;
    out = to;
    nout = 0;
    while (w < e) {
        u32 c = *w++;
        if (c == S2D_TILES) {
            u32 at = w[0], k = w[1];
            for (w += 2; k--; at++, w++) {              /* row r's planes 0 and 1 are word r, 2 and 3 word 8 + r */
                int t = (int)at >> 4, r = (int)at & 7, hi = at >> 3 & 1;
                for (int x = 0; x < 8; x++) {
                    int b = (*w >> (15 - x) & 1) | (*w >> (7 - x) & 1) << 1;
                    tile[t][r][x] = (u8)(hi ? (tile[t][r][x] & 3) | b << 2 : (tile[t][r][x] & 12) | b);
                }
            }
        } else if (c == S2D_PENS) {
            u32 k = *w++;
            for (; k--; w += 2) { rgb[w[0]] = w[1]; changed[w[0]] = w[0] != 0; }
        } else if (c == S2D_CELL || c == S2D_BLANK) {
            int col = (int)w[0], row = (int)w[1], fl = c == S2D_CELL ? (int)w[2] : 0;
            const u32 *t = w + 3;
            for (int y = 0; y < 8; y++) {
                int sy = fl & 2 ? 7 - y : y;
                u32 m = c == S2D_CELL ? t[sy] | t[8 + sy] : 0;
                m = (m | m >> 8) & 255;
                for (int x = 0; x < 8; x++) mask[row * 8 + y][col * 8 + x] = m >> (fl & 1 ? x : 7 - x) & 1;
                fresh[row * 8 + y][col] = 1;
            }
            w += c == S2D_CELL ? 19 : 2;
        } else if (c == S2D_TEXEL) {
            memset(ncell, 0, sizeof ncell);     /* (they share their memory) */
            nstar = 0;
            for (int i = 0; i < 64; i++) tex[1 + w[1] * 8 + (i >> 3)][1 + w[0] * 8 + (i & 7)] = (u8)w[2 + i];
            w += 66;
        } else if (c == S2D_TEXT) {
            ntxt = (int)*w++;
            for (int i = 0; i < ntxt; i++, w += 10) {
                txt[i].x = (int)w[0] >> 8; txt[i].y = (int)w[0] & 255; txt[i].base = (int)w[1];
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < 8; x++) txt[i].px[y][x] = (u8)((w[2 + y] >> (15 - x) & 1) | (w[2 + y] >> (7 - x) & 1) << 1);
            }
        } else if (c == S2D_CODE) {
            for (int i = 0; i < 5; i++) code[i] = sx(w[i]);
            w += 5;
        } else if (c == S2D_NTILE) {
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++)
                    ntile[w[0]][y][x] = (u8)((w[1 + y] >> (15 - x) & 1) | (w[1 + y] >> (7 - x) & 1) << 1 | (w[9 + y] >> (15 - x) & 1) << 2 | (w[9 + y] >> (7 - x) & 1) << 3);
            w += 17;
        } else if (c == S2D_NCELLS) {
            for (u32 i = 0; i < w[2] && w[0] < S2D_LCODE; i++) ncell[w[0] + i * w[1]] = w[3 + i];   /* (or the program's code) */
            w += 3 + w[2];
        } else if (c == S2D_LAYER) {
            nnband = (int)*w++;
            for (int i = 0; i < nnband; i++, w += 6) {
                nband[i].y0 = (int)w[0]; nband[i].y1 = (int)w[1]; nband[i].x = sx(w[2]); nband[i].col = (int)w[3]; nband[i].row = (int)w[4]; nband[i].line = w[5];
            }
        } else if (c == S2D_COLUMNS) {
            memcpy(ncolumn, w, sizeof ncolumn);
            w += 33;
        } else if (c == S2D_STARS) {
            nstar = (int)*w++;
            memcpy(star, w, (size_t)nstar * sizeof *star);
            w += nstar;
        } else if (c == S2D_STARX) {
            for (u32 i = 0; i < w[1]; i++) starx[w[0] + i] = (u8)(w[2 + i] >> 8);
            w += 2 + w[1];
        } else if (c == S2D_SHADE) {
            memcpy(shtab + w[0], w + 2, w[1] * sizeof *w);
            shon = 1;
            w += 2 + w[1];
        } else if (c == S2D_FORGET)
            memset(known[*w++ & 255], 0, sizeof *known);
        else if (c == S2D_SLIDE) {
            int d = sx(w[2]), n = (int)w[1];
            for (int i = 0; i < n; i++) {
                u32 y = w[0] + (u32)(d > 0 ? n - 1 - i : i);
                memcpy(mask[y & 255], mask[(y - (u32)d) & 255], sizeof *mask);
                memset(known[y & 255], 0, sizeof *known);
            }
            w += 3;
        } else if (c == S2D_FRAME) {
            frame(w, w + S2F_WORDS);
            w += S2F_WORDS + 272;
        } else
            return -1;
    }
    return nout;
}
