/* RACEMOCK: one kart on Mario Circuit 1 in true colour, its track drawn by
 * 68030 code that the DSP writes for every picture (analysis/
 * race-true-colour.md, "The mock-up"). Not the game: no translated code, no
 * opponents, items, laps or sound; the driving is a simple model of its own.
 *
 * The DSP (falcon/dsp/racetc.asm) works one picture ahead: while it samples
 * the track and its code comes in by DMA, the 68030 draws the picture before:
 * the sky's window, the DSP's code, the kart, the map's kart. The camera is
 * the game's: a row's scale and distance from a snapshot, turned around the
 * kart.
 *
 * Keys: cursor up accelerates, down brakes and reverses, left and right
 * steer, Backspace returns to the start, Esc leaves.
 *
 * RM_CHECK builds the test: the snapshots' cameras and some at and beyond the
 * course's edges, every picture into a file (tools/racemock_data.c check),
 * then pictures in a row without waiting for the display, timed.
 *
 * Freestanding; falcon/racemock.s is the glue. */
#include "m7_plan.h"
#include "racemock.h"
#include "smkx_prof.h"

extern uint16_t *rm_run(const uint16_t *code, uint16_t *to, const uint32_t *regs);
extern void rm_flush(void);
extern void rm_record(uint16_t *buf, uint32_t bytes);
extern uint8_t *rm_recorded(void);
extern void rm_video(uint16_t *page);
extern void rm_base(uint16_t *page);
extern volatile uint8_t rm_keys[128], rm_leave, rm_again;     /* held; Esc, Backspace were pressed */
extern void rm_print(const char *s);
extern void rm_file(const char *name, const void *data, uint32_t bytes);
extern const RmData rm_data;
extern const uint8_t rm_ext[], rm_ext_end[];

#define D (&rm_data)
#define HP_STATUS (*(volatile uint8_t *)0xFFFFA202)
#define HP_DATA (*(volatile uint32_t *)0xFFFFA204)
#define HZ200 (*(volatile uint32_t *)0x4BA)
#define BLANKS (*(volatile uint32_t *)0x466)

enum { KEY_UP = 0x48, KEY_LEFT = 0x4B, KEY_RIGHT = 0x4D, KEY_DOWN = 0x50 };

#define PAGES 3
#define FLUSH 33                         /* as in racetc.asm */
#define CODE_UNITS (RM_ROWS * 256 * 3 + 256)
#define PAGE_UNITS (RM_LINE * RM_LINES)

static uint16_t code[2][CODE_UNITS];
static uint16_t page_memory[PAGES * PAGE_UNITS + 128];

void *memcpy(void *to, const void *from, unsigned long n)
{
    uint8_t *t = to;
    const uint8_t *f = from;
    while (n--) *t++ = *f++;
    return to;
}

void *memset(void *to, int v, unsigned long n)
{
    uint8_t *t = to;
    while (n--) *t++ = (uint8_t)v;
    return to;
}

/* ---- The DSP ---------------------------------------------------------------- */

static void put(uint32_t w)
{
    while (!(HP_STATUS & 2)) {}
    HP_DATA = w;
}

/* A word from the DSP, or -1 after two seconds */
static int32_t get(void)
{
    uint32_t t = HZ200;
    while (!(HP_STATUS & 1))
        if (HZ200 - t > 400) return -1;
    return (int32_t)(HP_DATA & 0xFFFFFF);
}

static uint32_t word24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }

static int dsp_start(void)
{
    put(4);                                         /* PING */
    if (get() != 0x524D4B) return 1;
    for (const uint8_t *e = rm_ext; e + 9 <= rm_ext_end;) {
        uint32_t n = word24(e + 6);
        put(6);                                     /* LOAD */
        for (int k = 0; k < 9; k += 3) put(word24(e + k));
        for (e += 9; n--; e += 3) put(word24(e));
    }
    put(13);                                        /* TABLES */
    put(5);                                         /* VRAM7 */
    put(0);
    put(16384);
    for (int i = 0; i < 16384; i++) put(D->vram[i]);
    put(6);                                         /* LOAD: UNIT, Y:0 */
    put(2);
    put(0);
    put(256);
    for (int i = 0; i < 256; i++) put(D->unit[i]);
    put(4);
    return get() != 0x524D4B;
}

/* ---- Driving ---------------------------------------------------------------- */

/* Times in 1/200 s, places in 1/65536 texel, headings in 1/65536 turns, 0 is
 * north and $4000 east. Top speed and turning are about the game's. */
#define TOP 48000
#define TOP_DIRT 22000
#define TOP_GRASS 14000
#define TURN 92

typedef struct { int32_t x, y; uint16_t heading; int lean; } Pose;

static Pose kart;
static int32_t speed;
static int turn;

static int32_t sine(uint32_t heading) { return D->sine[(heading & 0xFFFF) >> 4]; }
static int32_t cosine(uint32_t heading) { return D->sine[((heading & 0xFFFF) >> 4) + 1024]; }

static unsigned surface(int32_t x, int32_t y)
{
    uint32_t tx = (uint32_t)x >> 19, ty = (uint32_t)y >> 19;
    return tx < 128 && ty < 128 ? D->surface[ty * 128 + tx] : 0x80;
}

static void restart(void)
{
    kart = (Pose){(int32_t)D->start_x << 16, (int32_t)D->start_y << 16, 0, 0};
    speed = turn = 0;
}

static int32_t towards(int32_t v, int32_t to, int32_t by)
{
    if (v < to) return v + by < to ? v + by : to;
    return v - by > to ? v - by : to;
}

static void drive(uint32_t ticks, int gas, int brake, int steer)
{
    while (ticks--) {
        unsigned s = surface(kart.x, kart.y);
        int32_t top = s == 0x26 ? TOP_GRASS : s >= 0x50 ? TOP_DIRT : TOP;
        if (speed > top) speed = towards(speed, top, 260);
        else if (gas) speed = towards(speed, top, 130);
        else if (brake) speed = towards(speed, speed > 0 ? 0 : -9000, 330);
        else speed = towards(speed, 0, 90);
        turn = towards(turn, steer * TURN, 3);
        int32_t slow = speed < 0 ? -speed : speed;
        int32_t by = slow >= 12000 ? turn : turn * (slow >> 5) / (12000 >> 5);
        kart.heading = (uint16_t)(kart.heading + (speed < 0 ? -by : by));
        int32_t dx = ((speed >> 2) * sine(kart.heading)) >> 12, dy = -(((speed >> 2) * cosine(kart.heading)) >> 12);
        /* Tyres and other walls: along them, but slower */
        if (surface(kart.x + dx, kart.y) < 0x80) kart.x += dx;
        else speed -= speed >> 5;
        if (surface(kart.x, kart.y + dy) < 0x80) kart.y += dy;
        else speed -= speed >> 5;
    }
    kart.lean = turn > TURN / 2 ? 1 : turn < -TURN / 2 ? -1 : 0;
}

/* ---- The camera -------------------------------------------------------------- */

static RmRow rows[RM_ROWS];

static void look_from(const Pose *p)
{
    int32_t s = sine(p->heading), c = cosine(p->heading), x = p->x >> 8, y = p->y >> 8;
    for (int r = 0; r < RM_ROWS; r++) {
        int32_t scale = D->scale[r], dist = D->dist[r];
        int32_t du = (scale * c + 8192) >> 14, dv = (scale * s + 8192) >> 14;
        rows[r].a = du;
        rows[r].c = dv;
        rows[r].vx = x + ((dist * s) >> 14) * 4 - 128 * du;
        rows[r].vy = y - ((dist * c) >> 14) * 4 - 128 * dv;
    }
}

/* The rows' segments for the DSP: as m7_plan, which only the rows at an edge
 * of the course need. */
static uint32_t words[RM_ROWS * 19 + 1], nwords;

static void plan(void)
{
    uint32_t *w = words;
    for (int r = 0; r < RM_ROWS; r++) {
        PpuM7Line l = {rows[r].vx, rows[r].vy, rows[r].a, rows[r].c, 0xC0};
        int32_t u1 = l.vx + 255 * l.a, v1 = l.vy + 255 * l.c;
        if (!((l.vx | l.vy | u1 | v1) & ~0x3FFFF)) {
            *w++ = 1;
            *w++ = M7_INSIDE;
            *w++ = 256;
            *w++ = (uint32_t)l.vx;
            *w++ = (uint32_t)l.vy;
            *w++ = (uint32_t)l.a;
            *w++ = (uint32_t)l.c;
            continue;
        }
        M7Seg seg[M7_MAX_SEGS];
        int n = m7_plan(&l, seg);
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
    *w++ = 0xFFFFFF;                                /* the end */
    nwords = (uint32_t)(w - words);
}

/* ---- Pictures ----------------------------------------------------------------- */

/* Sprites as spans: words to skip, words to draw, the words; 0, 0 ends */
#define SPANS(w, h) ((w) * (h) + 2 * ((w) / 2 + 1) * (h) + 2)
static int16_t kart_spans[3][SPANS(RM_KART, RM_KART)];
static int16_t mini_spans[RM_DIRS][RM_MINI * RM_MINI * 2];

static void make_spans(int16_t *to, const uint16_t *image, int size, int flip)
{
    int at = 0, end = 0;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size;) {
            const uint16_t *line = image + y * size;
#define PIXEL(i) line[flip ? size - 1 - (i) : (i)]
            if (PIXEL(x) == RM_KEY) { x++; continue; }
            int n = 0;
            at = y * RM_LINE + x;
            while (x + n < size && PIXEL(x + n) != RM_KEY) { to[2 + n] = (int16_t)PIXEL(x + n); n++; }
            to[0] = (int16_t)(at - end);
            to[1] = (int16_t)n;
            to += 2 + n;
            end = at + n;
            x += n;
        }
    to[0] = to[1] = 0;
}

static void draw_spans(uint16_t *to, const int16_t *s)
{
    while (s[1]) {
        to += *s++;
        int n = *s++;
        do *to++ = (uint16_t)*s++; while (--n);
    }
}

static void copy(uint16_t *to, const uint16_t *from, int count)    /* count: 16 at a time */
{
    uint32_t *t = (uint32_t *)to;
    const uint32_t *f = (const uint32_t *)from;
    for (count >>= 4; count--;) {
        *t++ = *f++; *t++ = *f++; *t++ = *f++; *t++ = *f++;
        *t++ = *f++; *t++ = *f++; *t++ = *f++; *t++ = *f++;
    }
}

typedef struct {
    uint16_t *base;
    int sky;                             /* what of it is on the page */
    int mini_x, mini_y;
    uint32_t text;
} Page;

static Page page[PAGES];

static uint16_t *at(const Page *p, int row, int x) { return p->base + (RM_FIRST + row) * RM_LINE + x; }

static void draw_sky(Page *p, uint16_t heading)
{
    int x = ((heading >> 6) + 3) & 1023;
    if (x == p->sky) return;
    p->sky = x;
    for (int r = 0; r < RM_SKY; r++) copy(at(p, r, 0), &D->sky[r][x], 256);
}

static void draw_mini(Page *p, const Pose *k)
{
    int dir = ((k->heading + 2048) & 0xFFFF) >> 12, r = 0;
    int32_t u = k->x >> 8, v = k->y >> 8;
    if (p->mini_x >= 0)
        for (int y = p->mini_y; y < p->mini_y + RM_MINI && y < RM_MAP; y++)
            copy(at(p, RM_MAPTOP + y, p->mini_x & ~15), &D->map[y][p->mini_x & ~15], RM_MINI + 16);
    while (r < RM_MAP - 1 && D->map_vy[r] < v) r++;
    int x = (u - D->map_vx[r]) / D->map_a[r] + D->mini_at[dir][0], y = r + D->mini_at[dir][1];
    if (x < 0) x = 0;
    if (x > 256 - RM_MINI - 16) x = 256 - RM_MINI - 16;
    if (y < 0) y = 0;
    p->mini_x = x;
    p->mini_y = y;
    draw_spans(at(p, RM_MAPTOP + y, x), mini_spans[dir]);
}

/* A line of text under the picture, 5 x 7 */
static const char font_of[] = "0123456789./PICTURESLO ";
static const uint8_t font[][7] = {
    {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14}, {14, 17, 1, 2, 4, 8, 31}, {31, 2, 4, 2, 1, 17, 14},
    {2, 6, 10, 18, 31, 2, 2}, {31, 16, 30, 1, 1, 17, 14}, {6, 8, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8},
    {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 2, 12}, {0, 0, 0, 0, 0, 12, 12}, {1, 1, 2, 4, 8, 16, 16},
    {30, 17, 17, 30, 16, 16, 16}, {14, 4, 4, 4, 4, 4, 14}, {14, 17, 16, 16, 16, 17, 14}, {31, 4, 4, 4, 4, 4, 4},
    {17, 17, 17, 17, 17, 17, 14}, {30, 17, 17, 30, 20, 18, 17}, {31, 16, 16, 30, 16, 16, 31},
    {15, 16, 16, 14, 1, 1, 30}, {16, 16, 16, 16, 16, 16, 31}, {14, 17, 17, 17, 17, 17, 14}, {0, 0, 0, 0, 0, 0, 0}};
static char text[] = "00.0 PICTURES/S   LOST 000";
static uint32_t text_version = 1, lost;

static void draw_text(Page *p)
{
    if (p->text == text_version) return;
    p->text = text_version;
    uint16_t *to = p->base + (RM_FIRST + PPU_H + 1) * RM_LINE + 8;
    for (const char *c = text; *c; c++, to += 6) {
        int g = 0;
        while (font_of[g] && font_of[g] != *c) g++;
        for (int y = 0; y < 7; y++)
            for (int x = 0; x < 6; x++) to[y * RM_LINE + x] = font[g][y] << x & 16 ? 0xFFDF : 0;
    }
}

static void digits(char *to, uint32_t v, int n)
{
    while (n--) { to[n] = (char)('0' + v % 10); v /= 10; }
}

#ifndef RM_CHECK
static void show_rate(void)
{
    static uint32_t since, pictures;
    uint32_t now = HZ200;
    pictures++;
    if (now - since < 200) return;
    uint32_t tenths = pictures * 2000 / (now - since);
    digits(text, tenths / 10, 2);
    digits(text + 3, tenths, 1);
    digits(text + 23, lost, 3);
    since = now;
    pictures = 0;
    text_version++;
}
#endif

/* Has the DSP write the code for what plan() made of rows[] */
static uint16_t *ordered;

static void order(void)
{
    static int half;
    const uint32_t *w = words;
    uint32_t n = nwords;
    ordered = code[half ^= 1];
    rm_record(ordered, sizeof code[0]);
    put(14);
    put(n);
    while (n--) put(*w++);
}

/* The code of the last order once it is complete, NULL if a unit was lost on
 * the way: the rts would not be where it has to be. *dead: no answer. */
static const uint16_t *take(int *dead)
{
    int32_t units = get();
    uint8_t *end = rm_recorded();
    *dead = units < 0;
    if (units < 0) return 0;
    int32_t more = (int32_t)((uint16_t *)end - ordered) - units;
    rm_flush();
    if (more < 1 || more > 2 * FLUSH || ordered[units - 1] != 0x4E75 || ordered[units] != 0x4E71) { lost++; return 0; }
    return ordered;
}

/* The track; a picture that was lost leaves the page's last one */
static void draw_track(Page *p, const uint16_t *c)
{
    if (c && rm_run(c, at(p, RM_TOP, 0), D->reg) != at(p, RM_TOP + RM_ROWS, 0)) lost++;
}

static void draw_rest(Page *p, const Pose *k)
{
    draw_sky(p, k->heading);
    draw_spans(at(p, RM_KARTY, RM_KARTX), kart_spans[k->lean + 1]);
    draw_mini(p, k);
    draw_text(p);
}

static void open_pages(void)
{
    uint16_t *base = (uint16_t *)(((uint32_t)page_memory + 255) & ~255u);
    make_spans(kart_spans[0], D->kart[1][0], RM_KART, 1);
    make_spans(kart_spans[1], D->kart[0][0], RM_KART, 0);
    make_spans(kart_spans[2], D->kart[1][0], RM_KART, 0);
    for (int i = 0; i < RM_DIRS; i++) make_spans(mini_spans[i], D->mini[i][0], RM_MINI, 0);
    for (int i = 0; i < PAGES; i++, base += PAGE_UNITS) {
        page[i] = (Page){base, -1, -1, 0, 0};
        for (int r = 0; r < RM_MAP; r++) copy(at(&page[i], RM_MAPTOP + r, 0), D->map[r], 256);
    }
}

#ifndef RM_CHECK

int racemock_main(void)
{
    if (D->magic != RM_MAGIC || D->size != sizeof(RmData) || dsp_start()) return 1;
    open_pages();
    rm_video(page[0].base);
    restart();
    Pose drawn, coming = kart;                      /* what the DSP has ready and works on */
    uint32_t ticks = HZ200, blank = BLANKS;
    int next = 1, dead;
    look_from(&kart);
    plan();
    order();
    while (!rm_leave) {
        const uint16_t *c = take(&dead);
        if (dead) return 1;
        order();                                    /* at once: the DSP sets the pace */
        drawn = coming;
        coming = kart;
        Page *p = &page[next];
        draw_track(p, c);
        draw_rest(p, &drawn);
        show_rate();
        uint32_t now = HZ200, passed = now - ticks;
        ticks = now;
        if (rm_again) { rm_again = 0; restart(); }
        drive(passed > 40 ? 40 : passed, rm_keys[KEY_UP], rm_keys[KEY_DOWN], !!rm_keys[KEY_RIGHT] - !!rm_keys[KEY_LEFT]);
        look_from(&kart);
        plan();
        while (BLANKS == blank) {}                  /* the page before the last is off the screen */
        blank = BLANKS;
        rm_base(p->base);
        next = next == PAGES - 1 ? 0 : next + 1;
    }
    take(&dead);
    return 0;
}

#else

static void hex(char *to, uint32_t v, int n)
{
    while (n--) { to[n] = "0123456789ABCDEF"[v & 15]; v >>= 4; }
}

static void report(const char *what, uint32_t v)
{
    char s[] = "00000000\n";
    hex(s, v, 8);
    rm_print("RACEMOCK ");
    rm_print(what);
    rm_print(" ");
    rm_print(s);
}

/* Cameras at the course's edges and corners and in its middle, all around */
static void test_pose(int i)
{
    static const int16_t place[][2] = {{20, 20}, {1000, 30}, {512, 8}, {10, 700}, {1015, 512}, {990, 1000}, {500, 1010}, {512, 512}};
    kart.x = (int32_t)place[i & 7][0] << 16 | 0x5A00;
    kart.y = (int32_t)place[i & 7][1] << 16 | 0xC300;
    kart.heading = (uint16_t)(i * 5000 + 77);
    kart.lean = i % 3 - 1;
}

#define TEST_POSES 24
#define TIMED 200
#define US(t, n) ((t) / (n) * 26u + (t) / 24u / (n))      /* 1/38400 s */

int racemock_main(void)
{
    static RmShot shot;
    char name[] = "SHOT00.BIN";
    int dead;
    report("start", D->size);
    if (D->magic != RM_MAGIC || D->size != sizeof(RmData) || dsp_start()) { rm_print("RACEMOCK no DSP\n"); return 1; }
    open_pages();
    rm_video(page[0].base);
    restart();
    for (int i = 0; i < RM_POSES + TEST_POSES; i++) {
        Page *p = &page[i % PAGES];
        if (i < RM_POSES) {
            for (int r = 0; r < RM_ROWS; r++) rows[r] = D->pose[i][r];
        } else {
            test_pose(i - RM_POSES);
            look_from(&kart);
        }
        for (int r = 0; r < RM_ROWS; r++) shot.row[r] = rows[r];
        plan();
        order();
        const uint16_t *c = take(&dead);
        if (dead) { report("no answer, picture", (uint32_t)i); return 1; }
        draw_track(p, c);
        copy(shot.page[0], p->base, PAGE_UNITS);
        digits(name + 4, (uint32_t)i, 2);
        rm_file(name, &shot, sizeof shot);
        draw_rest(p, &kart);
        rm_base(p->base);
    }
    report("lost", lost);
    /* The DSP alone, and its units, for each of the cameras */
    uint32_t t_dsp = 0, units = 0;
    for (int i = 0; i < RM_POSES; i++) {
        for (int r = 0; r < RM_ROWS; r++) rows[r] = D->pose[i][r];
        plan();
        uint32_t t0 = prof_now();
        order();
        while (!(HP_STATUS & 1)) {}
        t_dsp += prof_now() - t0;
        units += (uint32_t)HP_DATA & 0xFFFFFF;
        rm_recorded();
    }
    report("units, the snapshots' cameras", units / RM_POSES);
    report("us sending the order and DSP, nothing else running", US(t_dsp, RM_POSES));
    /* As the game loop, from the start and turning, without the display's wait */
    restart();
    uint32_t t_wait = 0, t_order = 0, t_track = 0, t_rest = 0, t_plan = 0;
    Pose drawn, coming = kart;
    look_from(&kart);
    plan();
    uint32_t start = prof_now();
    order();
    for (int i = 0; i < TIMED; i++) {
        Page *p = &page[i % PAGES];
        uint32_t t0 = prof_now();
        const uint16_t *c = take(&dead);
        uint32_t t1 = prof_now();
        if (dead) { report("no answer, timed picture", (uint32_t)i); return 1; }
        order();
        uint32_t t2 = prof_now();
        drawn = coming;
        coming = kart;
        draw_track(p, c);
        uint32_t t3 = prof_now();
        draw_rest(p, &drawn);
        rm_base(p->base);
        uint32_t t4 = prof_now();
        drive(8, 1, 0, i % 100 < 50 ? -(i % 50 > 30) : i % 50 > 20);
        look_from(&kart);
        plan();
        t_wait += t1 - t0;
        t_order += t2 - t1;
        t_track += t3 - t2;
        t_rest += t4 - t3;
        t_plan += prof_now() - t4;
    }
    uint32_t all = prof_now() - start;
    take(&dead);
    report("lost after timing", lost);
    report("us a picture, all", US(all, TIMED));
    report("us waiting for the DSP", US(t_wait, TIMED));
    report("us order", US(t_order, TIMED));
    report("us track", US(t_track, TIMED));
    report("us sky, kart, map", US(t_rest, TIMED));
    report("us driving, camera, segments", US(t_plan, TIMED));
    rm_print("RACEMOCK done\n");
    return 0;
}

#endif
