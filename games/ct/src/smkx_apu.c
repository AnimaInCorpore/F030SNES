/* The APU for the translated program: the SPC700 (src/spc700.c) running
 * the game's own sound driver. Its clock advances with the 65816's work,
 * not with the Falcon's clock (interpreting a busy driver runs several
 * times slower than real time, and a clock-driven catch-up then fell
 * further behind with every port poll): each port access gives it about
 * what one 65816 polling iteration takes on the SNES (4 SPC700 cycles),
 * each frame 1/60 s (17,067 cycles). Without that frame time
 * (SMKX_APU_FRAME=0) it is owed instead, and paid while the 65816 waits for
 * an answer (OWED below). No audio output yet: the S-DSP registers are only
 * stored.
 * Freestanding (m68k-atari-mintelf-gcc -ffreestanding). */
#include "spc700.h"

extern void rt_cprint(const char *text);
extern void rt_cprint_hex(uint32_t value);

/* The last port writes: port << 24 | value << 16 | SPC700 PC. */
#define LOG 32
static uint32_t wlog[LOG];
static unsigned wlog_at;

static Spc spc;
static volatile uint8_t busy;

#define PER_ACCESS 4u
/* SMKX_APU_FRAME=0 (Makefile CTX_APU_FRAME): no SPC700 time per frame; the
 * driver then only runs when the 65816 polls its ports (sound deferred,
 * handshakes and the intro's beat wait still work). */
#ifndef SMKX_APU_FRAME
#define SMKX_APU_FRAME 1
#endif
#define FRAME_CYCLES (1024000u / 60u)
#define PER_FRAME (SMKX_APU_FRAME ? FRAME_CYCLES : 0u)

/* OWED: the frame time the SPC700 did not get. A driver that is busy when the
 * 65816 sends the next command needs some 10,000 cycles before it answers;
 * at 4 cycles a poll the wait for the echo (Audio_SendPlaySongCmd, $C70A71:
 * CMP $2140 : BEQ : DEX : BNE, 1,024 polls and again) took dozens of frames a
 * command, and no picture was drawn meanwhile. Port 0 read OWED_POLLS times
 * in one frame with the same value and no write between is such a wait: each
 * further poll pays up to OWED_SLICE cycles of the debt. The SPC700 so never
 * runs ahead of the SNES's clock, a frame without a wait costs what it did,
 * and port 3 (the intro's beat) keeps its pace. At most OWED_MAX is kept. */
#define OWED_POLLS 16u
#define OWED_SLICE 512u
#define OWED_MAX   1024000u
static uint32_t owed;
static uint8_t poll_val, polls;

void smkx_apu_init(void)
{
    spc_reset(&spc);
}

static void advance(uint32_t cycles)
{
    if (busy)
        return;             /* a VBL inside a run: the outer run continues */
    busy = 1;
    spc_run(&spc, spc.cycles + cycles);
    busy = 0;
}

unsigned smkx_apu_read(unsigned port)
{
    uint32_t t = PER_ACCESS, debt = owed;
    if (polls >= OWED_POLLS && port == 0 && debt > PER_ACCESS)
        t = debt < OWED_SLICE ? debt : OWED_SLICE;
    owed = debt > t ? debt - t : 0;
    advance(t);
    unsigned v = spc_cpu_read(&spc, (int)port);
    if (port != 0 || v != poll_val)
        polls = 0;
    else if (polls < OWED_POLLS)
        polls++;
    if (port == 0)
        poll_val = (uint8_t)v;
    return v;
}

void smkx_apu_write(unsigned port, unsigned v)
{
    wlog[wlog_at++ % LOG] = (uint32_t)port << 24 | (uint32_t)(v & 0xFF) << 16 | spc.pc;
    polls = 0;
    advance(PER_ACCESS);
    spc_cpu_write(&spc, (int)port, (uint8_t)v);
}

/* The ports 1-3 as bytes (spc_cpu_write/read only store and load them):
 * the 65816's WRAM port trick at $217F (falcon/smkx_rt.s) passes port 3
 * inline, a side effect and not a poll, so without SPC700 time. */
uint8_t *const smkx_apu_in = spc.in;
uint8_t *const smkx_apu_out = spc.out;

/* Once per frame, so the music advances even while the 65816 leaves the
 * ports alone. */
void smkx_apu_frame(void)
{
    polls = 0;                              /* polls count within a frame */
    if (PER_FRAME)
        advance(PER_FRAME);
    else if (owed < OWED_MAX)
        owed += FRAME_CYCLES;
}

uint32_t smkx_apu_steps(void) { return spc.steps | (spc.stopped ? 0x80000000u : 0); }
uint32_t smkx_apu_pc(void) { return (uint32_t)spc.pc << 16 | spc.bad_pc; }

/* At the stop: the last writes, the ports both ways and the SPC700 state. */
void smkx_apu_dump(void)
{
    rt_cprint("SMKX apu writes (port<<24|value<<16|spc pc), oldest first:");
    for (unsigned i = 0; i < LOG; i++) {
        rt_cprint(" ");
        rt_cprint_hex(wlog[(wlog_at + i) % LOG]);
    }
    rt_cprint("\nSMKX apu in/out ");
    rt_cprint_hex((uint32_t)spc.in[0] << 24 | spc.in[1] << 16 | spc.in[2] << 8 | spc.in[3]);
    rt_cprint(" ");
    rt_cprint_hex((uint32_t)spc.out[0] << 24 | spc.out[1] << 16 | spc.out[2] << 8 | spc.out[3]);
    rt_cprint(" pc/a/x/y/sp/psw ");
    rt_cprint_hex((uint32_t)spc.pc << 16 | spc.a << 8 | spc.x);
    rt_cprint_hex((uint32_t)spc.y << 24 | spc.sp << 16 | spc.psw << 8 | spc.mode);
    rt_cprint(" control/targets ");
    rt_cprint_hex((uint32_t)spc.control << 24 | spc.target[0] << 16 | spc.target[1] << 8 | spc.target[2]);
    rt_cprint("\n");
}
