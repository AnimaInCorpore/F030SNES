/* axl_music.c: Axelay's packed music, $0086D7-$0087FE, up to 128 bytes at a time.
 * The state is the game's own, in its direct page, so that the translated code can
 * take over at any time (falcon/s2_nat.s, rt_mid_munpack).
 *
 * d: the direct page; $06 the place in the packed data, $08 its end, $0A a copy's source or the
 * byte to repeat, $0C the place in the ring, $0E how many are left, $14 what is going on,
 * $1C where to stop.  src: the packed data, ring: 1,024 bytes.
 * Returns 0 at the end of the data, 1 when $1C is reached. */
#include "spc700.h"

#define W(a) ((uint32_t)d[a] | (uint32_t)d[(a) + 1] << 8)
#define SETW(a, v) (d[a] = (uint8_t)(v), d[(a) + 1] = (uint8_t)((v) >> 8))

int axl_music_unpack(uint8_t *d, const uint8_t *src, uint8_t *ring)
{
    uint32_t in = W(0x06), end = W(0x08), out = W(0x0C), stop = W(0x1C), from = W(0x0A);
    int left = (int8_t)d[0x0E], state = d[0x14], r = 0;
    for (;;) {
        if (state == 1) {               /* from the ring */
            while (--left >= 0) {
                ring[out++] = ring[from++];
                if (from >= 0x400) from = 0;
                if (out >= stop) { r = 1; goto over; }
            }
            from &= 0xFF00;
        } else if (state == 2) {        /* as they are */
            while (--left >= 0) {
                ring[out++] = src[in++];
                if (out >= stop) { r = 1; goto over; }
            }
            state = 0;
            goto next;                  /* ($0A stays) */
        } else if (state == 3) {        /* one byte, repeated */
            while (--left >= 0) {
                ring[out++] = (uint8_t)from;
                if (out >= stop) { r = 1; goto over; }
            }
            from &= 0xFF00;
        } else if (state == 4 || state == 5) {  /* a zero before each */
            for (;;) {
                if (state == 4) {
                    if (--left < 0) break;
                    ring[out++] = 0;
                    state = 5;
                    if (out >= stop) { r = 1; goto over; }
                }
                ring[out++] = src[in++];
                state = 4;
                if (out >= stop) { r = 1; goto over; }
            }
            from &= 0xFF00;
        }
        state = 0;
next:
        if (in >= end)
            break;
        uint32_t b = src[in++];
        if (b < 0x80) {
            from = ((b << 8 | src[in++]) - 0x3DF) & 0x3FF;
            left = (int)(b >> 2) + 2;
            state = 1;
        } else if (b < 0xA0) {
            left = (int)(b & 0x1F);
            state = 2;
        } else {
            left = (int)(b & 0x1F) + 2;
            if (b < 0xC0) state = 4;
            else {
                from = (from & 0xFF00) | (b < 0xE0 ? src[in++] : 0);
                state = 3;
            }
        }
    }
    d[0x10] = 0;
over:
    SETW(0x06, in);
    SETW(0x0A, from);
    SETW(0x0C, out);
    d[0x0E] = (uint8_t)left;
    d[0x14] = (uint8_t)state;
    return r;
}
