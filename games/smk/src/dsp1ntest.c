/* DSP1NTEST: the DSP-1 commands in 68030 code (falcon/smkx_dsp1n.s) against
 * the C ones (dsp1_native.c, themselves checked against the firmware by
 * tools/smkx/dsp1_native.py): results and the whole data RAM, on cameras as
 * the game sets them and on random RAM. Counts what the 68030 code leaves to
 * C, which is allowed. Freestanding; falcon/dsp1ntest.s is the glue. */
#include "dsp1_native.h"

extern void t_print(const char *s);
extern void t_hex(uint32_t v);
extern int t_asm(unsigned cmd);
extern uint16_t upd_ram[256], dsp1n_in[8], dsp1n_out[8];
extern const uint16_t upd_rom[1024];

#ifndef ROUNDS
#define ROUNDS 60000
#endif

static uint32_t rng = 0x2545F491;

static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static uint16_t near(uint16_t v)        /* v and a random distance of random size */
{
    return (uint16_t)(v + ((int16_t)rnd() >> (rnd() & 15)));
}

static void line(const char *s, uint32_t v)
{
    t_print(s);
    t_hex(v);
    t_print("\n");
}

int dsp1ntest_main(void)
{
    static uint16_t cam[256], cram[256], cout[8];
    uint32_t bad = 0, left[2] = {0, 0}, n[2] = {0, 0};
    for (uint32_t i = 0; i < ROUNDS; i++) {
        uint32_t kind = (i >> 6) & 3;
        if (!(i & 63)) {                /* a new camera, or random RAM */
            for (int j = 0; j < 256; j++)
                cam[j] = kind == 3 ? (uint16_t)rnd() : 0;
            if (kind != 3) {
                uint16_t p[8] = {(uint16_t)(rnd() & 0x3FFF), (uint16_t)(rnd() & 0x3FFF), 0,
                                 (uint16_t)(rnd() % 0x400 + 0x40), (uint16_t)(rnd() % 0x200 + 0x20),
                                 (uint16_t)rnd(), (uint16_t)(rnd() % 0x2800 + 0x1000)};
                if (kind == 2) {
                    p[2] = near(0);
                    p[3] = near(0x100);
                    p[4] = near(0x100);
                    p[6] = (uint16_t)rnd();
                }
                dsp1n_exec(2, p, cout, cam, upd_rom);
            }
        }
        unsigned cmd = (i & 7) == 7 ? 4 : 6;
        if (cmd == 4) {
            dsp1n_in[0] = rnd() & 15 ? (uint16_t)rnd() : (uint16_t)(rnd() << 14);
            dsp1n_in[1] = (uint16_t)rnd();
        } else if (rnd() & 7) {
            dsp1n_in[0] = near(cam[0xBB]);
            dsp1n_in[1] = near(cam[0xAB]);
            dsp1n_in[2] = near(cam[0x9B]);
        } else {
            for (int j = 0; j < 3; j++)
                dsp1n_in[j] = (uint16_t)rnd();
        }
        for (int j = 0; j < 256; j++)
            upd_ram[j] = cram[j] = cam[j];
        int k = cmd == 4;
        n[k]++;
        int no = t_asm(cmd);
        int words = dsp1n_exec(cmd, dsp1n_in, cout, cram, upd_rom);
        if (no) {                       /* C runs on what is left of it */
            left[k]++;
            dsp1n_exec(cmd, dsp1n_in, dsp1n_out, upd_ram, upd_rom);
        }
        int wrong = 0;
        for (int j = 0; j < words; j++)
            wrong |= cout[j] != dsp1n_out[j];
        for (int j = 0; j < 256; j++)
            wrong |= cram[j] != upd_ram[j];
        if (wrong && bad++ < 8) {
            line("DSP1NTEST differs, command ", cmd);
            for (int j = 0; j < 3; j++)
                line("  in ", dsp1n_in[j]);
            for (int j = 0; j < words; j++)
                line("  C:68030 ", (uint32_t)cout[j] << 16 | dsp1n_out[j]);
            for (int j = 0; j < 256; j++)
                if (cram[j] != upd_ram[j]) {
                    line("  RAM ", (uint32_t)j);
                    line("    ", (uint32_t)cram[j] << 16 | upd_ram[j]);
                }
        }
    }
    line("DSP1NTEST project runs ", n[0]);
    line("DSP1NTEST project left to C ", left[0]);
    line("DSP1NTEST triangle runs ", n[1]);
    line("DSP1NTEST triangle left to C ", left[1]);
    line("DSP1NTEST wrong ", bad);
    return bad != 0;
}
