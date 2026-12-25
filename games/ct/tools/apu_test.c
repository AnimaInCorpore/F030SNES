/* Host check of the APU glue's clock (src/smkx_apu.c) with CT's own driver: the driver goes up as Audio_UploadDriver
 * ($C70038) sends it, then play commands are sent and waited for as Audio_SendPlaySongCmd ($C70A5A) does (1,024 polls
 * of port 0, then the four ports again), POLLS_PER_FRAME polls a frame. The same commands also go to an SPC700 that
 * gets its full 1/60 s every frame, spread over the polls, as on the SNES: the reference. Checked: every command is
 * echoed, the wait is no longer than the reference's (one frame a command allowed for where a frame begins), and the
 * SPC700 never got more time than the frames passed (1/60 s each) and 4 cycles an access.
 *     build/apu_test build/ctx/ct.sfc */
#include <stdio.h>
#include <stdlib.h>
#include "../src/smkx_apu.c"

#define POLLS_PER_FRAME 75                  /* what the attract demo's frozen stretch did (analysis/dsp-2x-investigation.md) */

void rt_cprint(const char *t) { fputs(t, stdout); }
void rt_cprint_hex(uint32_t v) { printf("%08X", (unsigned)v); }

static uint8_t *rom;
static uint8_t rb(uint32_t a) { return rom[a & 0x3FFFFF]; }
static uint64_t frames, accesses;
static int full;                            /* the reference: the SPC700 at full speed, without the glue's clock */

static void wr(unsigned port, unsigned v)
{
    accesses++;
    if (full) spc_cpu_write(&spc, (int)port, (uint8_t)v);
    else smkx_apu_write(port, v);
}
static unsigned rd(unsigned port)
{
    accesses++;
    if (full) {
        if (accesses % POLLS_PER_FRAME == 0) frames++;
        spc_run(&spc, spc.cycles + FRAME_CYCLES / POLLS_PER_FRAME);
        return spc_cpu_read(&spc, (int)port);
    }
    if (accesses % POLLS_PER_FRAME == 0) { frames++; smkx_apu_frame(); }
    return smkx_apu_read(port);
}
static int wait0(uint8_t v)
{
    for (long i = 0; i < 4000000; i++)
        if (rd(0) == v) return 1;
    return 0;
}

#define SONGS 8
static uint64_t waited[2][SONGS];

static int play(int reference)
{
    full = reference;
    frames = accesses = 0;
    smkx_apu_init();
    uint8_t cnt = 0xCC;
    for (int blk = 0; blk < 6; blk++) {
        uint32_t ptr = 0xC70000 | rb(0xC70010 + 2 * blk) | rb(0xC70011 + 2 * blk) << 8;
        uint16_t dst = (uint16_t)(rb(0xC7001C + 2 * blk) | rb(0xC7001D + 2 * blk) << 8);
        uint16_t len = (uint16_t)(rb(ptr) | rb(ptr + 1) << 8);
        wr(2, dst & 0xFF); wr(3, dst >> 8); wr(1, 1); wr(0, cnt);
        if (!wait0(cnt)) { printf("block %d: no echo\n", blk); return 1; }
        for (unsigned i = 0; i < len; i++) {
            wr(1, rb(ptr + 2 + i)); wr(0, i & 0xFF);
            if (!wait0((uint8_t)i)) { printf("block %d byte %u: no echo\n", blk, i); return 1; }
        }
        cnt = (uint8_t)(len + 3);
        if (!cnt) cnt++;
    }
    wr(2, 0x00); wr(3, 0x02); wr(1, 0); wr(0, cnt);
    if (!wait0(cnt)) { puts("no echo of the execute command"); return 1; }

    static const uint8_t songs[SONGS] = {0x30, 0x01, 0x0A, 0x22, 0x15, 0x30, 0x05, 0x11};
    int bad = 0;
    for (unsigned k = 0; k < SONGS; k++) {
        uint8_t cmd = (uint8_t)(0x10 + k);
        uint64_t f0 = frames;
        int ok = 0;
        for (int again = 0; again < 200 && !ok; again++) {
            wr(3, 0x05); wr(2, 0xFF); wr(1, songs[k]); wr(0, cmd);
            for (int i = 0; i < 1024 && !ok; i++) ok = rd(0) == cmd;
        }
        waited[reference][k] = frames - f0;
        if (!ok) { printf("command $%02X song $%02X: no echo\n", cmd, songs[k]); bad++; }
        if (spc.stopped) { printf("driver stopped at $%04X\n", spc.bad_pc); return 1; }
        if (!reference && spc.cycles > frames * FRAME_CYCLES + accesses * PER_ACCESS + 64) {
            printf("SPC700 ahead of the clock: %u cycles after %llu frames\n", (unsigned)spc.cycles, (unsigned long long)frames);
            bad++;
        }
    }
    return bad;
}

int main(int argc, char **argv)
{
    FILE *f = fopen(argc > 1 ? argv[1] : "build/ctx/ct.sfc", "rb");
    if (!f) { perror("rom"); return 1; }
    rom = malloc(0x400000);
    if (fread(rom, 1, 0x400000, f) != 0x400000) { fprintf(stderr, "short ROM\n"); return 1; }
    fclose(f);
    int bad = play(1) + play(0);
    uint64_t sum[2] = {0, 0};
    for (int k = 0; k < SONGS; k++) {
        sum[0] += waited[0][k];
        sum[1] += waited[1][k];
        if (waited[0][k] > waited[1][k] + 1) {
            printf("command %d: %llu frames, %llu at full speed\n", k, (unsigned long long)waited[0][k], (unsigned long long)waited[1][k]);
            bad++;
        }
    }
    printf("%d play commands: %llu frames waited, %llu with the SPC700 at full speed\n", SONGS, (unsigned long long)sum[0],
           (unsigned long long)sum[1]);
    puts(bad ? "FAILED" : "ok");
    return bad != 0;
}
