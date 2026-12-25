/* Drives the logging snes9x core (build/s9xlog, see analysis/stage2.md) to a
 * scene and dumps what the SNES's picture unit was given, frame by frame.
 *
 *   build/s9x_play CORE ROM [options]
 *     -load FILE          start from a savestate instead of power-on
 *     -frames N           run N frames (counted from 1 after the start)
 *     -input F:PAD,...    joypad 1 from frame F on (PAD as $4219 << 8 | $4218)
 *     -hold ADDR=VAL,...  keep WRAM bytes ($7E0000-relative, hex) at a value
 *     -poke F:ADDR=VAL,.. write a WRAM byte once, before frame F
 *     -save F:FILE        write a savestate after frame F (repeatable)
 *     -pic K:PREFIX       every K-th frame's picture as PREFIXnnnnnn.ppm
 *     -dump A:B:K:PREFIX  frames A..B, every K-th, as PREFIXnnnnnn.axs
 *     -wram F:FILE        work RAM after frame F (repeatable)
 *     -watch ADDR,...     print these WRAM bytes whenever one changes
 *     -video K            every K-th frame, and whenever they change: mode 7's matrix,
 *                         centre and scroll at its first line, and the lines on
 *                         which the colour window is open with colour maths on
 *     -colours 1          at the end: each CGRAM colour that changed, how often, and
 *                         in how many frames that changed at most 16
 *     -prof A:B:FILE      executed instructions of frames A..B: per ROM offset four
 *                         u32 counts by M*2+X, then the indirect jumps taken and
 *                         the returns (from, to, n: 65536 x 3 u32)
 *     -scan A:B:V:N:X0:Y0:X1:Y1  with -load: for each WRAM address A..B, restore the
 *                         state, add V to the byte, run N frames and report the
 *                         addresses that change the picture inside the rectangle;
 *                         with :1 at the end the byte is held at V instead
 *
 *     -ticks F:N:K:PREFIX the state PREFIX.s2 at the main loop ($008CF2) before the
 *                         first game tick from frame F on, then memory after every
 *                         K-th of the next N ticks (NMIs that ran the game) as
 *                         PREFIXnnnn.mem and the picture of its frame as
 *                         PREFIXnnnn.ppm; held bytes are set before each tick, as
 *                         falcon/s2_rt.s does.  Stops after the last one.
 *
 * .s2: "S2ST", A X Y S D (u16 le), DB, P, joypad 1 (u16), 0 (u16), WRAM 131072,
 * VRAM 65536, CGRAM 512, OAM 544, $2100-$21FF, $4200-$43FF, the BG1-4 scroll
 * latches H V (8 x u16), Mode 7 A B C D X Y H V (8 x u16), $2116 and the step
 * (2 x u16).  .mem: WRAM, VRAM, CGRAM, OAM.
 * .axs: "AXS1", then VRAM 65536, CGRAM 512 (little-endian BGR555), OAM 544,
 * registers $2100-$21FF, registers $4200-$43FF, WRAM 131072, the number of
 * register writes in the frame (u32 le) and the writes (line u16, reg u16,
 * value u8, kind u8: 0 CPU, 1 DMA, 2 HDMA), then the picture 256 x 224 x RGB,
 * the Mode 7 latches A B C D X Y H V (i16) as the frame left them, OAM priority
 * rotation, the first sprite, 0 (i16). */
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "snes9x.h"
#include "ppu.h"
#include "65c816.h"
#include "libretro.h"

struct LogEntry { uint16 line, reg; uint8 value, kind; };

static uint32_t pic[256 * 224];
static long frame_no;
static std::vector<std::pair<long, unsigned long>> pads;

static bool env(unsigned cmd, void *data)
{
    static enum retro_pixel_format fmt;
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: fmt = *(const enum retro_pixel_format *)data; return fmt == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = "."; return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)data = true; return true;
    default: return false;
    }
}

static void video(const void *data, unsigned w, unsigned h, size_t pitch)
{
    if (!data) return;
    unsigned sx = w >= 512 ? 2 : 1, sy = h >= 448 ? 2 : 1;
    for (unsigned y = 0; y < 224; y++)
        for (unsigned x = 0; x < 256; x++) {
            uint32_t c = 0;
            if (y * sy < h && x * sx < w) {
                uint16_t v = ((const uint16_t *)((const uint8_t *)data + y * sy * pitch))[x * sx];
                c = (uint32_t)((v >> 11) * 255 / 31) << 16 | (uint32_t)(((v >> 6) & 31) * 255 / 31) << 8 |
                    (uint32_t)((v & 31) * 255 / 31);
            }
            pic[y * 256 + x] = c;
        }
}
static void audio(int16_t, int16_t) {}
static size_t audio_batch(const int16_t *, size_t n) { return n; }
static void input_poll(void) {}
static int16_t input_state(unsigned port, unsigned dev, unsigned idx, unsigned id)
{
    static const int bit[12] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4};
    if (port || dev != 1 || idx || id > 11) return 0;
    unsigned long pad = 0;
    for (auto &p : pads) if (frame_no >= p.first) pad = p.second;
    return (pad >> bit[id]) & 1;
}

static std::vector<uint8_t> load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
    fclose(f);
    return d;
}
static void store(const std::string &path, const void *d, size_t n)
{
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) { perror(path.c_str()); exit(2); }
    fwrite(d, 1, n, f);
    fclose(f);
}

template <class T> static T sym(HMODULE h, const char *n)
{
    void *p = (void *)GetProcAddress(h, n);
    if (!p) { fprintf(stderr, "core has no %s\n", n); exit(2); }
    return (T)p;
}

struct Poke { long frame; unsigned addr; uint8_t val; };   /* frame 0: held */

static void parse_pokes(const char *s, bool timed, std::vector<Poke> &out)
{
    while (*s) {
        char *e;
        Poke p = {0, 0, 0};
        if (timed) { p.frame = strtol(s, &e, 10); s = e + 1; }
        p.addr = (unsigned)strtoul(s, &e, 16) & 0x1FFFF; s = e + 1;
        p.val = (uint8_t)strtoul(s, &e, 16); s = *e == ',' ? e + 1 : e;
        out.push_back(p);
        if (*s == 0) break;
    }
}

/* -video: replays the frame's register writes (V-blank first, then by line). */
static void video(const LogEntry *l, int n, const uint8_t *fill, long every)
{
    static uint8_t r[256];
    static int16_t m[8];
    static std::string last;
    static uint8_t old, m7;
    static bool begun;
    if (!begun) { memcpy(r, fill + 0x2100, 256); begun = true; }
    int i = 0, open = 0, first = -1, end = -1, wide = 0, m7line = -1, sum = 0;
    int16_t at[8] = {0};
    auto put = [&](int g, uint8_t v) {
        r[g] = v;
        if (g == 0x0D || g == 0x0E) { m[g - 7] = (int16_t)(v << 8 | m7); m7 = v; }
        else if (g >= 0x1B && g <= 0x20) { m[g - 0x1B] = (int16_t)(v << 8 | m7); m7 = v; }
        else if (g == 0x32) sum = v & 31 ? sum | v >> 5 : sum;
        (void)old;
    };
    for (; i < n && l[i].line >= 225; i++) put(l[i].reg & 255, l[i].value);
    for (int y = 0; y < 224; y++) {
        for (; i < n && l[i].line <= y; i++) put(l[i].reg & 255, l[i].value);
        if ((r[5] & 7) == 7 && r[0x2C] & 1 && m7line < 0) { m7line = y; memcpy(at, m, sizeof at); }
        if (!(r[0x31] & 0x3F) || (r[0x30] & 0x30) != 0x10) continue;
        int s = r[0x25] >> 4, w = 0;
        for (int x = 0; x < 256; x++) {
            bool a = (x >= r[0x26] && x <= r[0x27]) != (s & 1), b = (x >= r[0x28] && x <= r[0x29]) != (s >> 2 & 1);
            w += s & 2 && s & 8 ? a || b : s & 2 ? a : s & 8 ? b : false;
        }
        if (w) { open++; if (first < 0) first = y; end = y; if (w > wide) wide = w; }
    }
    char t[200];
    snprintf(t, sizeof t, "m7 line %d matrix %d %d %d %d centre %d,%d scroll %d,%d | window lines %d (%d-%d) widest %d", m7line, at[0], at[1], at[2], at[3], at[4], at[5], at[6], at[7], open, first, end, wide);
    if (last != t && frame_no % every == 0) { printf("%6ld %s\n", frame_no, t); last = t; }
}

/* -ticks: called by the core at $008CF2 (the main loop), $008DCE (a tick
 * starts) and $008E18 (it ends). */
static struct {
    long from, n, every, done, first, last;  /* frames of the first and the last tick */
    bool started, in;
    std::string prefix;
    uint8_t *w, *vram;
    SPPU *ppu;
    uint8 *fill;
    uint8 (*cpureg)(uint16);
    SRegisters *regs;
    std::vector<Poke> *pokes;
} tk;
static void tick_mem(std::vector<uint8_t> &o)
{
    o.insert(o.end(), tk.w, tk.w + 131072);
    o.insert(o.end(), tk.vram, tk.vram + 65536);
    o.insert(o.end(), (uint8_t *)tk.ppu->CGDATA, (uint8_t *)tk.ppu->CGDATA + 512);
    o.insert(o.end(), tk.ppu->OAMData, tk.ppu->OAMData + 544);
}
static void tick_hook(uint32 pc)
{
    if (frame_no < tk.from || tk.done >= tk.n) return;
    if (pc == 0x8CF2 && !tk.started && !tk.w[0x38]) {
        std::vector<uint8_t> o;
        auto p16 = [&](unsigned v) { o.push_back((uint8_t)v); o.push_back((uint8_t)(v >> 8)); };
        SRegisters &r = *tk.regs;
        o.insert(o.end(), {'S', '2', 'S', 'T'});
        p16(r.A.W); p16(r.X.W); p16(r.Y.W); p16(r.S.W); p16(r.D.W);
        o.push_back(r.DB); o.push_back(r.P.B.l);
        p16(tk.fill[0x4218] | tk.fill[0x4219] << 8); p16(0);
        tick_mem(o);
        o.insert(o.end(), tk.fill + 0x2100, tk.fill + 0x2200);
        o.insert(o.end(), tk.fill + 0x4200, tk.fill + 0x4300);
        for (int a = 0x4300; a < 0x4400; a++) o.push_back(a < 0x4380 ? tk.cpureg((uint16)a) : 0);      /* the channels are not in FillRAM */
        for (int i = 0; i < 4; i++) { p16(tk.ppu->BG[i].HOffset); p16(tk.ppu->BG[i].VOffset); }
        p16(tk.ppu->MatrixA); p16(tk.ppu->MatrixB); p16(tk.ppu->MatrixC); p16(tk.ppu->MatrixD);
        p16(tk.ppu->CentreX); p16(tk.ppu->CentreY); p16(tk.ppu->M7HOFS); p16(tk.ppu->M7VOFS);
        p16(tk.ppu->VMA.Address); p16(tk.ppu->VMA.Increment);
        store(tk.prefix + ".s2", o.data(), o.size());
        tk.started = true;
    } else if (pc == 0x8DCE && tk.started) {
        for (auto &p : *tk.pokes) if (p.frame == 0) tk.w[p.addr] = p.val;
        tk.in = true;
    } else if (pc == 0x8E18 && tk.in) {
        tk.in = false;
        if (!tk.done) tk.first = frame_no;
        tk.last = frame_no;
        if (++tk.done % tk.every == 0) {
            std::vector<uint8_t> o;
            char num[16];
            tick_mem(o);
            snprintf(num, sizeof num, "%04ld", tk.done);
            store(tk.prefix + num + ".mem", o.data(), o.size());
        }
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: s9x_play CORE ROM [options], see the source\n"); return 2; }
    HMODULE h = LoadLibraryA(argv[1]);
    if (!h) { fprintf(stderr, "%s: not loaded (%lu)\n", argv[1], GetLastError()); return 2; }
    auto run = sym<void (*)(void)>(h, "retro_run");
    auto ser = sym<bool (*)(void *, size_t)>(h, "retro_serialize");
    auto sersize = sym<size_t (*)(void)>(h, "retro_serialize_size");
    auto unser = sym<bool (*)(const void *, size_t)>(h, "retro_unserialize");
    auto mem = sym<void *(*)(unsigned)>(h, "retro_get_memory_data");
    auto fill = sym<uint8 *(*)(void)>(h, "axl_fillram");
    SPPU *ppu = sym<SPPU *(*)(void)>(h, "axl_ppu")();
    LogEntry *wlog = sym<LogEntry *>(h, "axl_log");
    int *nlog = sym<int *>(h, "axl_nlog");
    int *prof = sym<int *>(h, "axl_prof");
    uint32 *hist = sym<uint32 *>(h, "axl_hist"), *edge = sym<uint32 *>(h, "axl_edge");
    sym<void (*)(retro_environment_t)>(h, "retro_set_environment")(env);
    sym<void (*)(void)>(h, "retro_init")();
    sym<void (*)(retro_video_refresh_t)>(h, "retro_set_video_refresh")(video);
    sym<void (*)(retro_audio_sample_t)>(h, "retro_set_audio_sample")(audio);
    sym<void (*)(retro_audio_sample_batch_t)>(h, "retro_set_audio_sample_batch")(audio_batch);
    sym<void (*)(retro_input_poll_t)>(h, "retro_set_input_poll")(input_poll);
    sym<void (*)(retro_input_state_t)>(h, "retro_set_input_state")(input_state);
    std::vector<uint8_t> rom = load(argv[2]);
    retro_game_info gi = {argv[2], rom.data(), rom.size(), nullptr};
    if (!sym<bool (*)(const retro_game_info *)>(h, "retro_load_game")(&gi)) { fprintf(stderr, "ROM not loaded\n"); return 2; }
    uint8_t *w = (uint8_t *)mem(RETRO_MEMORY_SYSTEM_RAM), *vram = (uint8_t *)mem(RETRO_MEMORY_VIDEO_RAM);
    memset(w, 0, 131072);

    long frames = 600, pick = 0, da = 0, db = -1, dk = 1;
    std::string picp, dumpp;
    std::vector<Poke> pokes;
    std::vector<unsigned> watch;
    long vid = 0;
    bool cols = false;
    static uint16 cg[256];
    static long cn[256], cf[256];
    std::vector<long> scan;
    long pa = 0, pb = -1;
    std::string profp;
    std::vector<std::pair<long, std::string>> saves, wrams;
    for (int i = 3; i + 1 < argc; i += 2) {
        std::string o = argv[i];
        char *v = argv[i + 1], *e;
        if (o == "-load") { auto s = load(v); if (!unser(s.data(), s.size())) { fprintf(stderr, "%s: not a state\n", v); return 2; } }
        else if (o == "-frames") frames = atol(v);
        else if (o == "-input") for (char *s = v; *s;) { long f = strtol(s, &e, 10); unsigned long p = strtoul(e + 1, &e, 16); pads.push_back({f, p}); s = *e == ',' ? e + 1 : e; }
        else if (o == "-hold") parse_pokes(v, false, pokes);
        else if (o == "-poke") parse_pokes(v, true, pokes);
        else if (o == "-save") { long f = strtol(v, &e, 10); saves.push_back({f, e + 1}); }
        else if (o == "-wram") { long f = strtol(v, &e, 10); wrams.push_back({f, e + 1}); }
        else if (o == "-pic") { pick = strtol(v, &e, 10); picp = e + 1; }
        else if (o == "-dump") { da = strtol(v, &e, 10); db = strtol(e + 1, &e, 10); dk = strtol(e + 1, &e, 10); dumpp = e + 1; }
        else if (o == "-prof") { pa = strtol(v, &e, 10); pb = strtol(e + 1, &e, 10); profp = e + 1; }
        else if (o == "-ticks") { tk.from = strtol(v, &e, 10); tk.n = strtol(e + 1, &e, 10); tk.every = strtol(e + 1, &e, 10); tk.prefix = e + 1; }
        else if (o == "-scan") for (char *s = v; *s;) { scan.push_back(strtol(s, &e, scan.size() < 2 ? 16 : 10)); s = *e == ':' ? e + 1 : e; }
        else if (o == "-video") vid = atol(v);
        else if (o == "-colours") cols = atol(v) != 0;
        else if (o == "-watch") for (char *s = v; *s;) { watch.push_back((unsigned)strtoul(s, &e, 16) & 0x1FFFF); s = *e == ',' ? e + 1 : e; }
        else { fprintf(stderr, "unknown option %s\n", o.c_str()); return 2; }
    }
    if (!scan.empty()) {
        std::vector<uint8_t> st(sersize());
        ser(st.data(), st.size());
        auto rect = [&]() { std::vector<uint32_t> r; for (long y = scan[5]; y < scan[7]; y++) for (long x = scan[4]; x < scan[6]; x++) r.push_back(pic[y * 256 + x]); return r; };
        std::vector<uint32_t> base;
        for (long a = scan[0] - 1; a <= scan[1]; a++) {
            unser(st.data(), st.size());
            bool hold = scan.size() > 8 && scan[8];
            if (a >= scan[0]) w[a] = (uint8_t)(hold ? scan[2] : w[a] + scan[2]);
            for (frame_no = 1; frame_no <= scan[3]; frame_no++) { if (hold && a >= scan[0]) w[a] = (uint8_t)scan[2]; run(); }
            if (a < scan[0]) { base = rect(); continue; }
            auto r = rect();
            long d = 0;
            for (size_t i = 0; i < r.size(); i++) d += r[i] != base[i];
            if (d) { printf("%05lX %ld\n", a, d); fflush(stdout); }
            if (d > 30000 && !picp.empty()) {
                char num[32];
                snprintf(num, sizeof num, "%05lX_%02lX", a, scan[2]);
                std::string o = "P6\n256 224\n255\n";
                for (uint32_t c : pic) { o += (char)(c >> 16); o += (char)(c >> 8); o += (char)c; }
                store(picp + num + ".ppm", o.data(), o.size());
            }
        }
        return 0;
    }
    if (tk.n) {
        tk.w = w; tk.vram = vram; tk.ppu = ppu; tk.fill = fill(); tk.pokes = &pokes;
        tk.regs = sym<SRegisters *(*)(void)>(h, "axl_regs")();
        tk.cpureg = sym<uint8 (*)(uint16)>(h, "axl_cpureg");
        uint8 *at = sym<uint8 *>(h, "axl_hookpc");
        at[0x8CF2] = at[0x8DCE] = at[0x8E18] = 1;
        *sym<void (**)(uint32)>(h, "axl_hook") = tick_hook;
    }
    std::vector<int> last(watch.size(), -1);
    for (frame_no = 1; frame_no <= frames; frame_no++) {
        for (auto &p : pokes) if ((p.frame == 0 && !tk.started) || p.frame == frame_no) w[p.addr] = p.val;
        if (tk.n && tk.done >= tk.n) {
            printf("%ld ticks in %ld frames\n", tk.done, tk.last - tk.first + 1);
            break;
        }
        *nlog = 0;
        *prof = frame_no >= pa && frame_no <= pb;
        long was = tk.done;
        run();
        if (tk.n && tk.done != was && tk.done % tk.every == 0) {        /* the picture that tick's frame shows */
            char t[16];
            snprintf(t, sizeof t, "%04ld.ppm", tk.done);
            std::string o = "P6\n256 224\n255\n";
            for (uint32_t c : pic) { o += (char)(c >> 16); o += (char)(c >> 8); o += (char)c; }
            store(tk.prefix + t, o.data(), o.size());
        }
        if (frame_no == pb) {
            std::vector<uint8_t> o((uint8_t *)hist, (uint8_t *)hist + 0x100000 * 16);
            o.insert(o.end(), (uint8_t *)edge, (uint8_t *)edge + 65536 * 12);
            store(profp, o.data(), o.size());
        }
        bool ch = false;
        for (size_t i = 0; i < watch.size(); i++) if (w[watch[i]] != last[i]) { last[i] = w[watch[i]]; ch = true; }
        if (ch) {
            printf("%6ld", frame_no);
            for (size_t i = 0; i < watch.size(); i++) printf("  %05X=%02X", watch[i], last[i]);
            printf("\n");
        }
        if (cols) {
            int n = 0;
            for (int i = 0; i < 256; i++) n += ppu->CGDATA[i] != cg[i];
            for (int i = 0; i < 256; i++) if (ppu->CGDATA[i] != cg[i]) { cg[i] = ppu->CGDATA[i]; if (frame_no > 1) { cn[i]++; cf[i] += n <= 16; } }
        }
        if (vid) video(wlog, (int)*nlog, fill(), vid);
        char num[32];
        snprintf(num, sizeof num, "%06ld", frame_no);
        if (pick && frame_no % pick == 0) {
            std::string s = "P6\n256 224\n255\n";
            for (uint32_t c : pic) { s += (char)(c >> 16); s += (char)(c >> 8); s += (char)c; }
            store(picp + num + ".ppm", s.data(), s.size());
        }
        if (frame_no >= da && frame_no <= db && (frame_no - da) % dk == 0) {
            std::vector<uint8_t> o;
            auto put = [&](const void *p, size_t n) { o.insert(o.end(), (const uint8_t *)p, (const uint8_t *)p + n); };
            put("AXS1", 4);
            put(vram, 65536);
            put(ppu->CGDATA, 512);
            put(ppu->OAMData, 544);
            put(fill() + 0x2100, 256);
            put(fill() + 0x4200, 512);
            put(w, 131072);
            uint32_t n = (uint32_t)*nlog;
            put(&n, 4);
            for (uint32_t i = 0; i < n; i++) { put(&wlog[i].line, 2); put(&wlog[i].reg, 2); put(&wlog[i].value, 1); put(&wlog[i].kind, 1); }
            for (uint32_t c : pic) { uint8_t t[3] = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c}; put(t, 3); }
            int16 la[11] = {ppu->MatrixA, ppu->MatrixB, ppu->MatrixC, ppu->MatrixD, ppu->CentreX, ppu->CentreY, ppu->M7HOFS, ppu->M7VOFS,
                            (int16)ppu->OAMPriorityRotation, (int16)ppu->FirstSprite, 0};
            put(la, 22);
            store(dumpp + num + ".axs", o.data(), o.size());
        }
        for (auto &s : saves) if (s.first == frame_no) { std::vector<uint8_t> b(sersize()); ser(b.data(), b.size()); store(s.second, b.data(), b.size()); }
        for (auto &s : wrams) if (s.first == frame_no) store(s.second, w, 131072);
    }
    if (cols) for (int i = 0; i < 256; i++) if (cn[i]) printf("colour %d changed %ld few %ld\n", i, cn[i], cf[i]);
    return 0;
}
