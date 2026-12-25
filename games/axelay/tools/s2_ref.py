"""Reference picture of a stage 2 frame from a snes9x dump (tools/s9x_play.cpp, .axs).

    python tools/s2_ref.py build/s2/d/*.axs            # pixels that differ from snes9x
    python tools/s2_ref.py -layers OUT.png FRAME.axs   # BG1, BG2, BG3, sprites, picture

Registers per scanline come from the dump's write log, so raster splits (HDMA
and IRQ) are as the SNES had them. Modes 1 and 2, sprites, fixed colour maths
and the colour window: what stage 2 uses. The model the Falcon renderer is
checked against (analysis/stage2.md)."""
import struct
import sys
from pathlib import Path

import numpy as np

SIZES = {0: (8, 16), 1: (8, 32), 2: (8, 64), 3: (16, 32), 4: (16, 64), 5: (32, 64)}


def load(path):
    b = Path(path).read_bytes()
    assert b[:4] == b"AXS1"
    p, r = 4, {}
    for n, s in (("vram", 65536), ("cg", 512), ("oam", 544), ("r21", 256), ("r42", 512), ("wram", 131072)):
        r[n] = np.frombuffer(b, np.uint8, s, p)
        p += s
    n, = struct.unpack_from("<I", b, p)
    p += 4
    r["log"] = [struct.unpack_from("<HHBB", b, p + 6 * i) for i in range(n)]
    p += 6 * n
    r["pic"] = np.frombuffer(b, np.uint8, 224 * 256 * 3, p).reshape(224, 256, 3)
    p += 224 * 256 * 3
    r["m7"] = [v & 0xFFFF for v in struct.unpack_from("<8h", b, p)] if len(b) >= p + 22 else [0] * 8
    r["first"] = struct.unpack_from("<h", b, p + 18)[0] if len(b) >= p + 22 and struct.unpack_from("<h", b, p + 16)[0] else 0
    r["pal"] = r["cg"].view("<u2").astype(np.int32)
    return r


class Regs:
    """The write-twice registers and the rest, replayed from the log."""

    def __init__(self):
        self.r = np.zeros(256, np.int32)
        self.ofs = [0] * 8
        self.old = 0
        self.fixed = [0, 0, 0]
        self.m7 = [0] * 8               # A B C D X Y, H and V scroll
        self.m7old = 0
        self.oamadd = 0

    def write(self, reg, v):
        k = reg & 255
        if 0x0D <= k <= 0x14:
            i = k - 0x0D
            # kept 16 bits wide: the second write takes bits 8-10 of the first
            self.ofs[i] = ((v << 8) | (self.old & ~7) | ((self.ofs[i] >> 8) & 7)) & 0xFFFF if not i & 1 else ((v << 8) | self.old) & 0xFFFF
            self.old = v
            if i < 2:
                self.m7[6 + i] = (v << 8) | self.m7old
                self.m7old = v
        elif 0x1B <= k <= 0x20:
            self.m7[k - 0x1B] = (v << 8) | self.m7old
            self.m7old = v
        elif k == 0x32:
            for c, bit in enumerate((0x20, 0x40, 0x80)):
                if v & bit:
                    self.fixed[c] = v & 31
        self.r[k] = v


def lines(prev, d):
    """Register state for picture rows 0..223: SNES line row + 1. prev is the
    state the frame began with (Regs), updated in place to its end."""
    st, out, log, i = prev, [], d["log"], 0
    # the dump runs from vblank to vblank: writes at lines >= 225 come first
    first = [w for w in log if w[0] >= 225]
    rest = [w for w in log if w[0] < 225]
    cut = next((k for k, w in enumerate(log) if w[0] < 225), len(log))
    for l, reg, v, k in log[:cut]:
        st.write(reg, v)
    log = log[cut:]
    for row in range(224):
        while i < len(log) and (log[i][0] < row + 1) and log[i][0] < 225:
            st.write(log[i][1], log[i][2])
            i += 1
        out.append((st.r.copy(), [o & 0x3FF for o in st.ofs], list(st.fixed), list(st.m7)))
    while i < len(log):
        st.write(log[i][1], log[i][2])
        i += 1
    del first, rest
    return out


def tiles(vram, bpp):
    """Every tile as 8 x 8 pixel indices."""
    v = vram.reshape(-1, 8 * bpp)
    out = np.zeros((v.shape[0], 8, 8), np.uint8)
    for p in range(bpp):
        by = v[:, (p // 2) * 16 + (p & 1):(p // 2) * 16 + 16:2]
        out |= (np.unpackbits(by[:, :, None], axis=2) << p).astype(np.uint8)
    return out


class Frame:
    def __init__(self, d, ln):
        self.d, self.ln = d, ln
        self.t4, self.t2 = tiles(d["vram"], 4), tiles(d["vram"], 2)
        self.vw = d["vram"].view("<u2").astype(np.int32)

    def entry(self, sc, tx, ty):
        """Tilemap words at tile coordinates (arrays), for $2107-style sc."""
        base = (sc & 0xFC) << 8
        w, h = sc & 1, (sc >> 1) & 1
        off = (ty & 31) * 32 + (tx & 31)
        off = off + np.where((tx & 32) * w > 0, 0x400, 0) + np.where((ty & 32) * h > 0, 0x400 * (1 + w), 0)
        return self.vw[(base + off) & 0x7FFF]

    def bg(self, n, mode, row, r, ofs, opt=None):
        """(colour index into CGRAM or 0, priority) of BG n (0-based) in a row."""
        bpp = 2 if (mode == 1 and n == 2) or mode == 0 else 4
        x = np.arange(256)
        hx, vy = ofs[2 * n], ofs[2 * n + 1]
        sx = x + hx
        sy = np.full(256, row + 1 + vy)
        if opt is not None:
            sx, sy = opt(n, x, hx, vy, row)
        big = (r[5] >> (4 + n)) & 1
        ts = 16 if big else 8
        e = self.entry(r[7 + n], sx // ts, sy // ts)
        px, py = sx % ts, sy % ts
        px = np.where(e & 0x4000, ts - 1 - px, px)
        py = np.where(e & 0x8000, ts - 1 - py, py)
        name = (e & 0x3FF) + (px >> 3) + 16 * (py >> 3)
        nba = (r[0x0B + (n >> 1)] >> (4 * (n & 1))) & 15
        t = self.t2 if bpp == 2 else self.t4
        idx = (nba * 0x1000 * 2) // (8 * bpp)
        c = t[(idx + (name & 0x3FF)) % t.shape[0], py & 7, px & 7].astype(np.int32)
        pal = (e >> 10) & 7
        return np.where(c > 0, c + pal * (4 if bpp == 2 else 16), 0), (e >> 13) & 1

    def mode7(self, row, r, m7):
        s16 = lambda v: v - 65536 if v & 0x8000 else v
        s13 = lambda v: ((v & 0x1FFF) ^ 0x1000) - 0x1000
        a, b, c, d = (s16(v) for v in m7[:4])
        cx, cy, hx, vy = (s13(v) for v in m7[4:])
        clip = lambda v: (v | ~0x3FF) if v & 0x2000 else (v & 0x3FF)
        y = row + 1
        if r[0x1A] & 2:
            y = 255 - y
        x = np.arange(256)
        if r[0x1A] & 1:
            x = 255 - x
        hh, vv = clip(hx - cx), clip(vy - cy)
        u = ((a * hh) & ~63) + ((b * y) & ~63) + ((b * vv) & ~63) + (cx << 8) + a * x
        v = ((c * hh) & ~63) + ((d * y) & ~63) + ((d * vv) & ~63) + (cy << 8) + c * x
        u, v = u >> 8, v >> 8
        over = ((u | v) & ~0x3FF) != 0
        uu, w = u & 0x3FF, v & 0x3FF
        vr = self.d["vram"]
        t = vr[2 * ((w >> 3) * 128 + (uu >> 3))].astype(np.int32)
        rep = int(r[0x1A]) >> 6
        if rep == 3:
            t = np.where(over, 0, t)
        p = vr[2 * (t * 64 + (w & 7) * 8 + (uu & 7)) + 1].astype(np.int32)
        return np.where(over & (rep == 2), 0, p), np.zeros(256, np.int32)

    def opt(self, r, ofs):
        """Mode 2's offset per tile: BG3's map rows give H and V offsets."""
        def f(n, x, hx, vy, row):
            col = (x + (hx & 7)) >> 3
            sx = x + hx
            sy = np.full(256, row + 1 + vy)
            hc = (col - 1) + (ofs[4] >> 3)
            eh = self.entry(r[9], hc, np.full(256, ofs[5] >> 3))
            ev = self.entry(r[9], hc, np.full(256, (ofs[5] >> 3) + 1))
            bit = 0x2000 << n
            use = col > 0
            sx = np.where(use & ((eh & bit) > 0), (x & ~7) * 0 + ((x + (hx & 7)) & ~7) + (eh & 0x3F8) + ((x + (hx & 7)) & 7), sx)
            sy = np.where(use & ((ev & bit) > 0), row + 1 + (ev & 0x3FF), sy)
            return sx, sy
        return f

    def sprites(self):
        """Per row: colour index (0: none), priority; first in OAM wins."""
        o = self.d["oam"].astype(np.int32)
        col = np.zeros((224, 256), np.int32)
        pri = np.full((224, 256), -1, np.int32)
        r = self.ln[100][0]
        small, big = SIZES[int(r[1]) >> 5]
        base, gap = (int(r[1]) & 7) << 13, (((int(r[1]) >> 3) & 3) + 1) << 12
        first = self.d["first"]
        order = [(first + i) & 127 for i in range(128)]
        count = np.zeros(224, np.int32)
        for i in order:
            x, y, t, a = o[4 * i:4 * i + 4]
            h = (o[512 + i // 4] >> (2 * (i & 3))) & 3
            x = x - 256 if h & 1 else x
            s = big if h >> 1 else small
            if x <= -s or x >= 256:
                continue
            for sy in range(s):
                yy = (y + sy) & 255
                if yy >= 224:
                    continue
                if count[yy] >= 32:
                    continue
                count[yy] += 1
                ty = s - 1 - sy if a & 0x80 else sy
                xs = np.arange(s)
                tx = s - 1 - xs if a & 0x40 else xs
                name = ((t & 0xF0) + ((ty >> 3) << 4) & 0xF0) | ((t + (tx >> 3)) & 15)
                adr = base + (name << 4) * 1 + ((a & 1) * gap)
                c = self.t4[(adr >> 4) & 0x7FF, ty & 7, tx & 7].astype(np.int32)
                px = x + xs
                ok = (px >= 0) & (px < 256) & (c > 0)
                px, c = px[ok], c[ok]
                free = col[yy, px] == 0
                col[yy, px[free]] = c[free] + 128 + 16 * ((a >> 1) & 7)
                pri[yy, px[free]] = (a >> 4) & 3
        return col, pri

    def compose(self):
        pal = self.d["pal"]
        obj, opri = self.sprites()
        idx = np.zeros((224, 256), np.int32)
        src = np.zeros((224, 256), np.int32)            # 0 backdrop, 1-3 BG, 4 sprites
        self.layer = {n: np.zeros((224, 256), np.int32) for n in range(3)}
        self.lpri = {n: np.zeros((224, 256), np.int32) for n in range(3)}
        rgb = np.zeros((224, 256, 3), np.int32)
        for row in range(224):
            r, ofs, fixed, m7 = self.ln[row]
            mode = int(r[5]) & 7
            opt = self.opt(r, ofs) if mode == 2 else None
            nb = 3 if mode == 1 else 1 if mode == 7 else 2
            L = {}
            for n in range(nb):
                if (r[0x2C] >> n) & 1:
                    L[n] = self.mode7(row, r, m7) if mode == 7 else self.bg(n, mode, row, r, ofs, opt)
                    self.layer[n][row], self.lpri[n][row] = L[n]
            # back to front
            if mode == 1:
                seq = [(2, 0), ("s", 0), (2, 1) if not r[5] & 8 else None, ("s", 1), (1, 0), (0, 0), ("s", 2), (1, 1), (0, 1), ("s", 3),
                       (2, 1) if r[5] & 8 else None]
            elif mode == 7:
                seq = [("s", 0), (0, 0), ("s", 1), ("s", 2), ("s", 3)]
            else:
                seq = [(1, 0), ("s", 0), (0, 0), ("s", 1), (1, 1), ("s", 2), (0, 1), ("s", 3)]
            c, s = np.zeros(256, np.int32), np.zeros(256, np.int32)
            for q in seq:
                if q is None:
                    continue
                if q[0] == "s":
                    if not r[0x2C] & 16:
                        continue
                    m = (obj[row] > 0) & (opri[row] == q[1])
                    c, s = np.where(m, obj[row], c), np.where(m, 4, s)
                elif q[0] in L:
                    m = (L[q[0]][0] > 0) & (L[q[0]][1] == q[1])
                    c, s = np.where(m, L[q[0]][0], c), np.where(m, q[0] + 1, s)
            idx[row], src[row] = c, s
            w = pal[c]
            px = np.stack([w & 31, (w >> 5) & 31, (w >> 10) & 31], 1)
            # colour maths with the fixed colour ($2130 bit 1 clear, or no sub screen)
            en = np.zeros(256, bool)
            for bit, layer in ((0, 1), (1, 2), (2, 3), (5, 0)):
                if (r[0x31] >> bit) & 1:
                    en |= s == layer
            if (r[0x31] >> 4) & 1:
                en |= (s == 4) & (c >= 192)
            win = self.window(r)
            prevent = {0: np.zeros(256, bool), 1: ~win, 2: win, 3: np.ones(256, bool)}[(int(r[0x30]) >> 4) & 3]
            en &= ~prevent
            f = np.array(fixed)
            q = px - f if r[0x31] & 0x80 else px + f
            if r[0x31] & 0x40:
                q = q >> 1
            px = np.where(en[:, None], np.clip(q, 0, 31), px)
            b = int(r[0]) & 15
            rgb[row] = 0 if r[0] & 0x80 else px * (b + 1) // 16 if b < 15 else px
            if b == 0:
                rgb[row] = 0
        self.idx, self.src, self.obj, self.opri = idx, src, obj, opri
        return rgb

    def window(self, r):
        """The colour window (WOBJSEL bits 4-7, WOBJLOG bits 2-3)."""
        x = np.arange(256)
        sel = int(r[0x25]) >> 4
        w1 = (x >= r[0x26]) & (x <= r[0x27])
        w2 = (x >= r[0x28]) & (x <= r[0x29])
        if sel & 1:
            w1 = ~w1
        if sel & 4:
            w2 = ~w2
        e1, e2 = bool(sel & 2), bool(sel & 8)
        if e1 and e2:
            return {0: w1 | w2, 1: w1 & w2, 2: w1 ^ w2, 3: ~(w1 ^ w2)}[(int(r[0x2B]) >> 2) & 3]
        return w1 if e1 else w2 if e2 else np.zeros(256, bool)


def frame(path):
    """The frame of a dump. The register state before its log is taken from
    the register shadow for what the frame does not write itself."""
    d = load(path)
    st = Regs()
    st.r[:] = d["r21"]
    st.m7 = list(d["m7"])                    # what the frame does not write (the centre) is right
    for k in range(2):                       # a first pass settles the write-twice registers
        ln = lines(st, d)
    return Frame(d, ln)


def main():
    args = sys.argv[1:]
    if args[0] == "-layers":
        from PIL import Image
        f = frame(args[2])
        rgb = f.compose()
        pal = f.d["pal"]
        tab = np.stack([pal & 31, (pal >> 5) & 31, (pal >> 10) & 31], 1) * 255 // 31
        ims = [np.where((l > 0)[..., None], tab[l], [90, 0, 90]) for l in (f.layer[0], f.layer[1], f.layer[2], f.obj)]
        ims.append(rgb * 255 // 31)
        ims.append(f.d["pic"].astype(np.int32))
        sep = np.full((224, 6, 3), 255)
        rows = [np.concatenate([x for im in ims[i:i + 3] for x in (im, sep)], 1) for i in (0, 3)]
        Image.fromarray(np.concatenate([rows[0], np.full((6, rows[0].shape[1], 3), 255), rows[1]], 0).astype(np.uint8)).save(args[1])
        return
    for p in args:
        f = frame(p)
        rgb = f.compose()
        want = (f.d["pic"].astype(np.int32) * 31 + 127) // 255
        bad = (np.abs(rgb - want) > 1).any(2)
        rows = np.nonzero(bad.any(1))[0]
        print(f"{Path(p).stem}: {bad.sum()} pixels differ" + (f", rows {rows[0]}-{rows[-1]}" if len(rows) else ""))


if __name__ == "__main__":
    main()
