/* s2_glue.c: the machine's state (falcon/smkx_rt.s) as stage 2's pictures want
 * it (src/s2_pic.h): register shadows, the raster interrupts' writes, the HDMA
 * tables. */
#include "s2_pic.h"
#include "s2_dsp.h"

struct write { u16 line, reg; u8 val, pad; };
extern u8 rt_io[], rt_vram[], rt_cgram[], rt_oam[], smkx_wram[], smkx_rom[];
extern u16 rt_nirqlog;
extern struct write rt_irqlog[];
extern u32 rt_vt_dirty[64];             /* the 32-byte tiles of VRAM that changed */
extern u8 rt_cg_new;                     /* CGRAM changed */
extern u8 s2_fresh;                     /* nothing is known of VRAM */
extern u8 s2_regs[64];                  /* $2100-$213F as the V-blank left them (falcon/s2_rt.s) */
extern const u8 s2_hdma[128];           /* $4300-$437F as the picture has them, channels 1 to 7 */
extern s16 s2_ofs[8], s2_m7[8];         /* the scroll and mode 7 latches, likewise */
extern const u16 s2_codes[5];           /* the DSP's lists (falcon/s2_walk.s) */

static u8 maps[2 * (S2_BITMAP + 64 * 1024)] __attribute__((aligned(16)));       /* the clean bitmap and the page */
const s32 s2_clean_off = -(S2_BITMAP + 64 * 1024);      /* from the one to the other */
static struct s2p_in in;

const u8 *s2_bus(u32 bank, u32 a)
{
    if ((bank & 0xFE) == 0x7E)
        return smkx_wram + ((bank & 1) << 16 | a);
    if (a < 0x2000)
        return smkx_wram + a;
    return smkx_rom + ((bank & 0x1F) << 15 | (a & 0x7FFF));
}

/* One HDMA channel: put(row, bytes) for every line it writes */
static const u8 unit_size[8] = {1, 2, 2, 4, 4, 4, 2, 4};
static void hdma(const u8 *r, void (*put)(int, const u8 *))
{
    const u8 *t = s2_bus(r[4], (u32)(r[2] | r[3] << 8));
    int n = unit_size[r[0] & 7], ind = r[0] & 0x40;
    for (int y = 0; y < 224;) {
        int c = *t++, k = c & 0x7F, rep = c & 0x80;
        const u8 *d = t;
        if (!c)
            return;
        if (c == 0x80) { k = 128; rep = 0; }
        if (ind) { d = s2_bus(r[7], (u32)(t[0] | t[1] << 8)); t += 2; }
        else t += rep ? n * k : n;
        put(y, d);
        for (int i = 1; rep && i < k && y + i < 224; i++)
            put(y + i, d + i * n);
        y += k;
    }
}

/* BG3's scroll, a word a row: where the words are */
static void take_stars(const u8 *r)
{
    const u8 *t = s2_bus(r[4], (u32)(r[2] | r[3] << 8));
    in.nstar = 0;
    in.star0 = in.band[0].hx[2];
    for (int y = 0; y < 224 && *t;) {
        int c = *t++, k = c & 0x7F, rep = c & 0x80;
        const u8 *d = t;
        if (c == 0x80) { k = 128; rep = 0; }
        if (r[0] & 0x40) { d = s2_bus(r[7], (u32)(t[0] | t[1] << 8)); t += 2; }
        else t += rep ? 2 * k : 2;
        if (!y) in.star0 = (s16)((d[0] | d[1] << 8) & 0x3FF);
        if (in.nstar < 24) {                    /* (without repeat: the first row's; no stars there) */
            in.star[in.nstar].y = (u8)y;
            in.star[in.nstar].n = (u8)(!rep ? 1 : y + k > 224 ? 224 - y : k);
            in.star[in.nstar++].x = d;
        }
        y += k;
    }
}
static int fix_bytes;
static void put_fix(int y, const u8 *d)
{
    struct s2_fix *f = &in.fix[in.nfix - 1];
    u8 c[3] = {f->rgb[0], f->rgb[1], f->rgb[2]};
    for (int i = 0; i < fix_bytes; i++)
        for (int k = 0; k < 3; k++)
            if (d[i] >> (5 + k) & 1) c[k] = d[i] & 31;
    if (c[0] == f->rgb[0] && c[1] == f->rgb[1] && c[2] == f->rgb[2])
        return;
    if (f->y != y) { f++; in.nfix++; f->y = (s16)y; }
    f->rgb[0] = c[0]; f->rgb[1] = c[1]; f->rgb[2] = c[2];
}

#define EVENTS 64
static struct s2_event ev[EVENTS];      /* the interrupts' writes */

/* Gives the picture to the DSP; returns the address of its top left pixel */
u8 *s2_frame(void)
{
    static int begun;
    u8 on = rt_io[0x220C];
    int nev;
    if (!begun) {
        begun = 1;
        s2p_init(maps + 32768, maps + 32768 + S2_BITMAP + 65536);
        in.vram = rt_vram;
        in.cgram = rt_cgram;
        in.oam = rt_oam;
        in.hdma = s2_hdma;
    }
    if (s2_fresh) {
        s2p_restart();
        s2_dsp_put(S2D_CODE);
        for (int i = 0; i < 5; i++) s2_dsp_put(s2_codes[i]);
    }
    in.nstar = 0;
    in.bright = s2_regs[0] & 0x80 ? 0 : s2_regs[0] & 15;
    in.cgwsel = s2_regs[0x30];
    in.cgadsub = s2_regs[0x31];
    for (int i = 0; i < 8; i++) in.m7[i] = (u16)s2_m7[i];
    for (int k = 0; k < 3; k++) in.fix[0].rgb[k] = rt_io[0x1F0 + k];
    for (nev = 0; nev < rt_nirqlog && nev < EVENTS; nev++) {
        /* (the first scan line it holds for; picture row 0 is scan line 1) */
        ev[nev].line = (u8)(rt_irqlog[nev].line > 224 ? 224 : rt_irqlog[nev].line - 1);
        ev[nev].reg = (u8)rt_irqlog[nev].reg;
        ev[nev].val = rt_irqlog[nev].val;
    }
    /* On the walker $2105, $212C, $210D and $210E.  Windows ($2126-$2129) are left out: the only ones
     * cut the shaft's light. */
    in.hdmaen = 0;
    for (int ch = 0; ch < 8; ch++) {
        const u8 *r = s2_hdma + 16 * ch;
        if (on >> ch & 1 && r[1] != 0x11 && r[1] != 0x32 && (r[1] < 0x23 || r[1] > 0x2B)) in.hdmaen |= (u8)(1 << ch);
    }
    s2p_bands(&in, s2_regs, s2_ofs, ev, nev);
    for (int ch = 0; ch < 8; ch++) {
        const u8 *r = s2_hdma + 16 * ch;
        if (!(on >> ch & 1))
            continue;
        if (r[1] == 0x11)
            take_stars(r);
        else if (r[1] == 0x32) {
            in.nfix = 1;
            for (int k = 0; k < 3; k++) in.fix[0].rgb[k] = rt_io[0x1F0 + k];
            fix_bytes = (r[0] & 7) == 2 ? 2 : 1;
            hdma(r, put_fix);
        }
    }
    in.vtiles = s2_fresh ? 0 : rt_vt_dirty;
    in.cgnew = rt_cg_new | s2_fresh;
    rt_cg_new = 0;
    s2_fresh = 0;
    u8 *at = s2p_picture(&in);
    for (int i = 0; i < 64; i++) rt_vt_dirty[i] = 0;
    return at;
}
