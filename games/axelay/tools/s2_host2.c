/* Stage 2's pictures on the PC, against snes9x: the 68030's part
 * (src/s2_pic.c), the DSP program (its C model tools/s2_dspmodel.c, or with
 * -asm IMAGE falcon/dsp/s2obj.asm in Hatari's DSP core, tools/s2_dspsim.c)
 * and the list walked as falcon/s2_walk.s does.
 *
 *   build/s2_host2 [-out PREFIX] [-limit] FRAME.axs...     consecutive pictures of one run
 *   -asm IMAGE (built with -DS2_ASM): also runs the program itself, compares its list with the model's
 *   word for word and gives its time; -prof FILE: its clocks by address
 *   -limit: with the SNES's sprites-a-line limit, which the port does not have
 *
 * Prints the pixels that differ from the dump's picture and what was done. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "s2_pic.h"
#include "s2_dsp.h"
#include "s2_dspmodel.h"
#ifdef S2_ASM
#include "s2_dspsim.h"
#endif

enum { LE = 0x400, LO = 0x800, CE = 0x1000, CO = 0x1800, END = 0x1804 };       /* any displacements do here */
static u8 *clean, *page, *page2;                /* page2: what the program's own lists make */
static u32 cmd[1 << 20];
static int ncmd;
void s2_dsp_put(u32 w) { cmd[ncmd++] = w & 0xFFFFFF; s2p_stat.words++; }
void s2_dsp_words(const void *p, u32 n)
{
    const u8 *b = p;
    for (; n--; b += 2) cmd[ncmd++] = (u32)b[0] << 8 | b[1];
    s2p_stat.words += n;
}
void s2_dsp_last(const void *p) { s2_dsp_words(p, 1); }

const u8 *s2_bus(u32 bank, u32 a) { (void)bank; (void)a; return 0; }     /* (the dumps' log has the HDMA's writes) */

/* the list, on the page; the words read, or -1 */
static int walk(const u16 *l, u8 *a1, const u8 *base)
{
    const u16 *l0 = l;
    for (;;) {
        s32 op = (s16)*l++, skip = (s16)*l++;
        if (op == END) return skip == (s16)(l - l0) ? (int)(l - l0) : -1;
        a1 += skip;
        if (op == LE) continue;
        int n = op > CE ? (CO - op) / 2 + 1 : op == CE ? 0 : op > LE ? LO - op + 1 : LE - op;
        if (op > LE && op <= LO) n = LO - op + 1;
        else if (op > CE) n = (CO - op) / 2 + 1;
        else if (op > LO) n = (CE - op) / 2;
        if (n <= 0 || n > S2D_ROW) return -1;
        if (op <= LO) for (; n--; a1 += 2) { a1[0] = (u8)(*l >> 8); a1[1] = (u8)*l++; }
        else for (; n--; a1 += 2) { const u8 *c = clean + (a1 - base); a1[0] = c[0]; a1[1] = c[1]; }
    }
}

static int cmdlen(const u32 *c)
{
    switch (c[0]) {
    case S2D_TILES: return 3 + (int)c[2];
    case S2D_PENS: return 2 + 2 * (int)c[1];
    case S2D_CELL: return 20;
    case S2D_BLANK: return 3;
    case S2D_TEXEL: return 67;
    case S2D_TEXT: return 2 + 10 * (int)c[1];
    case S2D_CODE: return 6;
    case S2D_FORGET: return 2;
    case S2D_SHADE: return 3 + (int)c[2];
#ifdef S2D_WITH_LAYER
    case S2D_NTILE: return 18;
    case S2D_NCELLS: return 4 + (int)c[3];
    case S2D_LAYER: return 2 + 6 * (int)c[1];
    case S2D_COLUMNS: return 34;
    case S2D_STARS: return 2 + (int)c[1];
    case S2D_STARX: return 3 + (int)c[2];
    case S2D_SLIDE: return 4;
#endif
    default: return 1 + S2F_WORDS + 272;
    }
}
#ifdef S2D_WITH_LAYER
static const char *image;
void s2_dsp_layer(void)
{
    static u32 code[4096];
    static int n;
    if (image && !n) {                  /* 512 words of internal P, then blocks: space, address, count, words */
        FILE *f = fopen(image, "rb");
        static u8 b[65536];
        size_t len = fread(b, 1, sizeof b, f);
        fclose(f);
#define W(i) ((u32)b[3 * (i)] << 16 | (u32)b[3 * (i) + 1] << 8 | b[3 * (i) + 2])
        for (size_t i = 512; 3 * i < len && W(i) != 3; i += 3 + W(i + 2))
            if (W(i) == 0 && W(i + 1) == S2D_LCODEP) for (n = 0; n < (int)W(i + 2); n++) code[n] = W(i + 3 + (size_t)n);
        if (!n) { fprintf(stderr, "no code for the layer in %s\n", image); exit(1); }
    }
    s2_dsp_put(S2D_NCELLS); s2_dsp_put(S2D_LCODE); s2_dsp_put(1); s2_dsp_put((u32)n);
    for (int i = 0; i < n; i++) s2_dsp_put(code[i]);
}
#endif

static u8 *bm(void) { return calloc(1, S2_BITMAP + 65536); }

int main(int argc, char **argv)
{
    const char *out = 0;
    int a = 1;
    if (argc > 2 && !strcmp(argv[1], "-out")) { out = argv[2]; a = 3; }
    if (argc > a + 1 && !strcmp(argv[a], "-limit")) { s2m_limit = 1; a++; }
    int asmdsp = 0;
#ifdef S2_ASM
    const char *prof = 0;
    if (argc > a + 2 && !strcmp(argv[a], "-asm")) {
        asmdsp = 1;
#ifdef S2D_WITH_LAYER
        image = argv[a + 1];
#endif
        if (s2d_boot(argv[a + 1])) return 1;
        a += 2;
    }
    if (argc > a + 2 && !strcmp(argv[a], "-prof")) { prof = argv[a + 1]; a += 2; }
#endif
#ifdef S2_ASM
    if (argc > a + 2 && !strcmp(argv[a], "-comp")) { sscanf(argv[a + 1], "%x,%x,%x", (unsigned *)&s2d_comp, (unsigned *)&s2d_get, (unsigned *)&s2d_yy); a += 2; }
#endif
    static u8 last[65536];
    static u32 dirty[64];
    clean = bm() + 32768; page = bm() + 32768; page2 = bm() + 32768;
    s2p_init(clean, page);
    s2_dsp_put(S2D_CODE);
    s2_dsp_put(LE); s2_dsp_put(LO); s2_dsp_put(CE); s2_dsp_put(CO); s2_dsp_put(END);
    for (int n = 0; a < argc; a++, n++) {
        static u8 d[65536 + 512 + 544 + 256 + 512 + 131072 + 4 + 65536 * 6 + 172032 + 64 + 4];
        FILE *f = fopen(argv[a], "rb");
        if (!f) { perror(argv[a]); return 1; }
        size_t len = fread(d, 1, sizeof d, f);
        fclose(f);
        const u8 *v = d + 4, *cg = v + 65536, *oam = cg + 512, *r21 = oam + 544, *r42 = r21 + 256, *wram = r42 + 512, *q = wram + 131072;
        u32 nlog = q[0] | q[1] << 8 | q[2] << 16 | (u32)q[3] << 24;
        const u8 *log = q + 4, *pic = log + 6 * nlog, *la = pic + 172032;
        if (memcmp(d, "AXS1", 4) || (size_t)(la + 22 - d) > len) { fprintf(stderr, "%s: not a dump with latches\n", argv[a]); return 1; }
        static struct s2p_in in;
        in.cgnew = 1;
        in.nstar = 0;                           /* (the bands and the lists that go with them stay) */
        in.vram = v; in.cgram = cg; in.oam = oam;
        for (int i = 0; i < 8; i++) in.m7[i] = (u16)(la[2 * i] | la[2 * i + 1] << 8);
        /* The state at the top of the picture: the shadow, then the writes since the V-blank began */
        u8 regs[256] __attribute__((aligned(4)));
        s16 ofs[8] = {0};
        static struct s2_event ev[65536];
        int nev = 0, stars = 0;
        for (u32 i = 0; i < nlog; i++) stars += log[6 * i + 2] == 0x11;
        memcpy(regs, r21, 256);
        u8 old = 0;
        for (int pass = 0; pass < 2; pass++) {
            u32 i = 0;
            for (; i < nlog; i++) {
                const u8 *w = log + 6 * i;
                int line = w[0] | w[1] << 8, g = w[2], val = w[4];
                if (pass && line < 225) break;
                regs[g] = (u8)val;
                if (g >= 0x0D && g <= 0x14) {
                    int k = g - 0x0D;
                    ofs[k] = (s16)(k & 1 ? val << 8 | old : val << 8 | (old & ~7) | ((u16)ofs[k] >> 8 & 7));
                    old = (u8)val;
                }
                if (g == 0x32) for (int k = 0; k < 3; k++) if (val >> (5 + k) & 1) in.fix[0].rgb[k] = val & 31;
            }
            int first = -9, prev = -9;          /* an interrupt's writes, which snes9x spreads over up to three lines */
            static u8 sx[448];                  /* BG3's scroll by row, as the HDMA table has it */
            u8 half = 0;
            for (u32 k = i; pass && stars > 100 && k < nlog && log[6 * k] < 225; k++) {
                const u8 *w = log + 6 * k;
                if (w[2] != 0x11 || w[0] >= 224) continue;
                if (!in.nstar) memset(sx, 0, sizeof sx);
                in.nstar = 1; in.star[0].y = 0; in.star[0].n = 224; in.star[0].x = sx;
                for (int y = w[0]; half && y < 224; y++) { sx[2 * y] = sx[2 * y + 1]; sx[2 * y + 1] = w[4]; }
                if (!half) for (int y = w[0]; y < 224; y++) sx[2 * y + 1] = w[4];
                half ^= 1;
            }
            if (in.nstar) in.star0 = (s16)((sx[0] | sx[1] << 8) & 0x3FF);
            if (pass) for (; i < nlog; i++) {
                const u8 *w = log + 6 * i;
                int line = w[0] | w[1] << 8;
                if (line >= 225) break;
                /* (left out as src/s2_glue.c does: the windows, BG3's scroll by row; and what s2p_bands does not read) */
                if (w[2] == 0x11 ? stars > 100 : !(w[2] == 5 || (w[2] >= 7 && w[2] <= 0x14) || w[2] == 0x2C || w[2] == 0x32)) continue;
                /* a write on line l is seen from picture row l on (row = line - 1, after the line's pixels) */
                if (w[2] != 0x32 && w[2] != 0x11) {
                    if (line - prev > 1) first = line;
                    prev = line;
                    line = first;
                }
                ev[nev].line = (u8)line; ev[nev].reg = w[2]; ev[nev++].val = w[4];
            }
        }
        in.bright = regs[0] & 0x80 ? 0 : regs[0] & 15; in.cgwsel = regs[0x30]; in.cgadsub = regs[0x31];
        s2p_bands(&in, regs, ofs, ev, nev);
        memset(dirty, 0, sizeof dirty);
        for (int p = 0; p < 2048; p++) if (n == 0 || memcmp(last + p * 32, v + p * 32, 32)) dirty[p >> 5] |= 0x80000000u >> (p & 31);
        memcpy(last, v, 65536);
        in.vtiles = dirty;
        if (n) ncmd = 0;
        s2m_first = s2m_limit && r21[3] & 0x80 ? r21[2] >> 1 : 0;
        const u8 *w = s2p_picture(&in);
        if (s2p_shift) for (int pg = 0; pg < 2; pg++) {        /* as falcon/s2_walk.s's s2_shift */
            u8 *from = s2p_shift_from + (pg ? page2 - page : 0);
            if (pg && !page2) break;
            for (int k = 0; k < 224; k++) { int y = s2p_shift > 0 ? 223 - k : k; memcpy(from + s2p_shift + y * S2_PITCH, from + y * S2_PITCH, S2D_ROW * 2); }
            if (!pg) printf("shift %d\n", s2p_shift);
        }
        static u16 list[1 << 17];
        int nl = s2m_run(cmd, ncmd, list), used = nl < 0 ? -2 : walk(list, s2p_origin, page);
        if (getenv("S2_CMDS")) {                /* what the picture's commands were */
            printf("CMD %d:", n);
            for (int i = 0, k; i < ncmd; i += k) {
                u32 c = cmd[i];
                k = cmdlen(cmd + i);
                if (c == S2D_TILES) printf(" tiles %u+%u", cmd[i + 1], cmd[i + 2]);
                else if (c == S2D_PENS) { printf(" pens"); for (int j = 0; j < (int)cmd[i + 1] && j < 12; j++) printf(" %u", cmd[i + 2 + 2 * j]); if (cmd[i + 1] > 12) printf(" (%u)", cmd[i + 1]); }
                else if (c == S2D_CELL || c == S2D_BLANK) printf(" %s %u,%u", c == S2D_CELL ? "cell" : "blank", cmd[i + 1], cmd[i + 2]);
                else if (c == S2D_TEXEL) printf(" texel");
                else if (c == S2D_TEXT) printf(" text %u", cmd[i + 1]);
                else if (c == S2D_FRAME) printf(" frame b0 %u off %u ry %u all %u behind %u %u head %u %u", cmd[i + 1], cmd[i + 2], cmd[i + 3], cmd[i + 4], cmd[i + 5], cmd[i + 6], cmd[i + 7], cmd[i + 8]);
            }
            printf("\n");
        }
#ifdef S2_ASM
        if (asmdsp) {
            static u16 la2[1 << 17];
            int m = s2d_run(cmd, ncmd, la2, 1 << 17), i = 0;
            while (i < m && i < nl && la2[i] == list[i]) i++;
            /* a row whose record found no room is sent again as a whole: other words, the same picture */
            int same = m == nl && i == nl, w2 = walk(la2, page2 + (s2p_origin - page), page2), diff = 0;
            for (int y = 0; y < 224; y++) diff += memcmp(s2p_origin + y * S2_PITCH, page2 + (s2p_origin - page) + y * S2_PITCH, 512) != 0;
            printf("DSP %d: %d words, model %d%s, %.2f + %.2f ms\n", n, m, nl, same ? ", same" : w2 == m - S2D_PAD && !diff ? ", same picture" : "", s2d_stat.cmd / 32000, s2d_stat.total / 32000);
            if (s2d_badrow >= 0) {
                printf("  row %d is composed differently from pixel %d on:", s2d_badrow, s2d_badx);
                for (int k = s2d_badx; k < s2d_badx + 14 && k < S2D_ROW; k++) printf(" %02x/%02x", s2d_line[k], s2m_rows[s2d_badrow][k]);
                printf(" (OFF %d, head %d-%d, behind %d %d)\n", cmd[ncmd - 272 - S2F_WORDS + S2F_OFF], cmd[ncmd - 272 - S2F_WORDS + S2F_M7Y0], cmd[ncmd - 272 - S2F_WORDS + S2F_M7Y1], cmd[ncmd - 272 - S2F_WORDS + S2F_BEHIND0], cmd[ncmd - 272 - S2F_WORDS + S2F_BEHIND1]);
                const u32 *o = cmd + ncmd - 272;
                for (int k = 0; k < 128; k++) {         /* its sprites there */
                    int h = (int)o[256 + (k >> 3)], bits = (k & 4 ? h : h >> 8) >> 2 * (k & 3) & 3, s = bits & 2 ? 16 : 8;
                    int x = (int)(o[2 * k] >> 8) - (bits & 1 ? 256 : 0) + (int)cmd[ncmd - 272 - S2F_WORDS + S2F_OFF], yy = (int)o[2 * k] & 255;
                    if (((s2d_badrow - yy) & 255) < s && x <= s2d_badx && x + s > s2d_badx) printf("    sprite %d: x %d (%d) y %d size %d name/attr %04x\n", k, x - (int)cmd[ncmd - 272 - S2F_WORDS + S2F_OFF], x, yy, s, o[2 * k + 1]);
                }
            }
            if (diff || w2 != m - S2D_PAD) {
                printf("  %d words walked, %d rows differ\n", w2, diff);
                printf("  first difference at %d:", i);
                for (int k = i > 6 ? i - 6 : 0; k < i + 10; k++) printf(" %04x/%04x", k < m ? la2[k] : 0, k < nl ? list[k] : 0);
                {                               /* where in the picture: the walk so far */
                    int k = 0, at = 0;
                    while (k < i) {
                        int op = (s16)list[k], n;
                        at += (s16)list[k + 1] / 2; k += 2;
                        if (op == LE || op == END) continue;
                        n = op < LE ? LE - op : op <= LO ? LO - op + 1 : op < CE ? (CE - op) / 2 : (CO - op) / 2 + 1;
                        if (k + (op <= LO ? n : 0) > i) break;
                        if (op <= LO) k += n;
                        at += n;
                    }
                    printf("\n  that is near row %d pixel %d; colour 0 is %06x", at >> 9, at & 511, s2d_peek(0, 0));
                }
                printf("\n");
                if (prof) s2d_prof("", prof);
                return 1;
            }
        }
#endif
        if (used + S2D_PAD != nl) { printf("%s: bad list (%d words, %d walked)\n", argv[a], nl, used); return 1; }
        long bad = 0;
        int y0 = 999, y1 = -1;
        for (int y = 0; y < 224; y++)
            for (int x = 0; x < 256; x++) {
                const u8 *p = w + y * S2_PITCH + x * 2, *s = pic + (y * 256 + x) * 3;
                int c = p[0] << 8 | p[1];
                int e = abs((c >> 11) - (s[0] * 31 + 127) / 255) > 1 || abs((c >> 6 & 31) - (s[1] * 31 + 127) / 255) > 1 || abs((c & 31) - (s[2] * 31 + 127) / 255) > 1;
                if (e) { bad++; if (y < y0) y0 = y; if (y > y1) y1 = y; }
            }
        const char *name = strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a];
        printf("%s: %ld differ", name, bad);
        if (bad) printf(" (rows %d-%d)", y0, y1);
        printf(" | cmd %d cells %u live %u units %u texels %u text %u m7scan %u%s", ncmd, s2p_stat.cells, s2p_stat.live, s2p_stat.units, s2p_stat.texels, s2p_stat.text, s2p_stat.m7scan,
               s2p_stat.unsupported ? " UNSUPPORTED" : "");
        printf(" | objrows %u headrows %u headpx %u(%u out, most %u) covered %u groups %u differ %u | list %d runs %u lit %u clean %u\n", s2m_stat.objrows, s2m_stat.headrows, s2m_stat.headpx, s2m_stat.bad, s2m_stat.badmost, s2m_stat.covered,
               s2m_stat.groups, s2m_stat.differ, nl, s2m_stat.runs, s2m_stat.lit, s2m_stat.clean);
        if (out) {
            char path[512];
            snprintf(path, sizeof path, "%s%03d.ppm", out, n);
            f = fopen(path, "wb");
            fprintf(f, "P6\n512 224\n255\n");
            for (int y = 0; y < 224; y++) {
                for (int x = 0; x < 256; x++) {
                    const u8 *p = w + y * S2_PITCH + x * 2;
                    int c = p[0] << 8 | p[1];
                    fputc((c >> 11) * 255 / 31, f); fputc((c >> 6 & 31) * 255 / 31, f); fputc((c & 31) * 255 / 31, f);
                }
                fwrite(pic + y * 768, 1, 768, f);
            }
            fclose(f);
        }
    }
#ifdef S2_ASM
    if (prof) s2d_prof("", prof);
#endif
    (void)asmdsp;
    return 0;
}
