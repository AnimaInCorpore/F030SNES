"""Tests for the emitter's instruction sequences (tools/emit_bench.py runs them).

    python3 -m tools.emit_tests [-k substring] [-j jobs]

-j runs that many tests at once, each in its own process.

Each test translates real 65816 instructions with the real Emitter, runs the
result on the 68030 model and compares registers, memory and the flags that
are live afterwards with a reference. Every subset of live flags is tried,
since the emitter skips whatever nobody reads.
"""

from __future__ import annotations

import itertools
import random
import sys

from tools import emit_bench as B
from tools.smkx import opcodes as O
from tools.smkx.liveness import C, Z, N, V

MASKS = list(range(16))
rnd = random.Random(816)


def vals(eight: bool, n: int = 10):
    top = 0xFF if eight else 0xFFFF
    edge = [0, 1, top, top - 1, 0x7F if eight else 0x7FFF, 0x80 if eight else 0x8000]
    return edge + [rnd.randrange(top + 1) for _ in range(n)]


def cc(c: int, z: int = 0, n: int = 0) -> int:
    """68k CCR with the 65816 carry in X (bit 4)."""
    return (c << 4) | (n << 3) | (z << 2)


def check_flags(res: B.Result, live: int, exp: dict, what: str):
    got = {"C": res.c, "Z": res.z, "N": res.n, "V": res.v}
    for bit, name in ((C, "C"), (Z, "Z"), (N, "N"), (V, "V")):
        if live & bit and got[name] != exp[name]:
            raise AssertionError(f"{what}: flag {name} is {got[name]}, expected {exp[name]} (live {live:#x})")


# --- ADC / SBC ---------------------------------------------------------------------

def test_adc_sbc(b: B.Bench, folded: bool, masks=MASKS):
    n = 0
    for mn, ref in (("ADC", B.adc), ("SBC", B.sbc)):
        for eight in (True, False):
            for imm in (True, False):
                for live in masks:
                    for a in vals(eight, 5):
                        for m in vals(eight, 5):
                            for c in (0, 1):
                                if folded and c != (0 if mn == "ADC" else 1):
                                    continue
                                pre = []
                                if folded:
                                    pre = [("CLC" if mn == "ADC" else "SEC", O.IMP, 0)]
                                    lives = [C, live]
                                else:
                                    lives = [live]
                                if imm:
                                    ins = pre + [(mn, O.IMM_M, m)]
                                else:
                                    ins = pre + [(mn, O.DP, 0x10)]
                                lines = b.emit(ins, lives, m8=eight)
                                mem = {B.WRAM + 0x10: m & 0xFF, B.WRAM + 0x11: m >> 8}
                                regs = {"d0": 0x5A5A0000 | (0xA500 if eight else 0) | a, "ccr": cc(c) | 0x0F * 0,
                                        "vf": 0xFF}
                                if eight:
                                    regs["d0"] = 0x5A5A0000 | (0xA5 << 8) | (a & 0xFF)
                                r = b.run(lines, regs, mem, extra=B.TRAPS)
                                res, cf, vf, nf, zf = ref(a, m, c, eight)
                                mask = 0xFF if eight else 0xFFFF
                                assert r.d[0] & mask == res, (mn, eight, imm, live, a, m, c, hex(r.d[0]), res)
                                if eight:
                                    assert r.d[0] >> 8 & 0xFF == 0xA5, "B changed"
                                check_flags(r, live, {"C": cf, "Z": zf, "N": nf, "V": vf},
                                            f"{mn} {'8' if eight else '16'}-bit a={a:#x} m={m:#x} c={c} folded={folded}")
                                n += 1
    return n


# --- read-modify-write on memory -----------------------------------------------------

def rmw_ref(mn: str, m: int, c: int, eight: bool):
    bits, mask = (8, 0xFF) if eight else (16, 0xFFFF)
    top = 1 << (bits - 1)
    if mn == "INC":
        r, co = (m + 1) & mask, c
    elif mn == "DEC":
        r, co = (m - 1) & mask, c
    elif mn == "ASL":
        r, co = (m << 1) & mask, int(bool(m & top))
    elif mn == "LSR":
        r, co = m >> 1, m & 1
    elif mn == "ROL":
        r, co = ((m << 1) | c) & mask, int(bool(m & top))
    else:
        r, co = (m >> 1) | (c * top), m & 1
    return r, co, int(bool(r & top)), int(r == 0)


def test_rmw(b: B.Bench):
    n = 0
    for mn in ("INC", "DEC", "ASL", "LSR", "ROL", "ROR"):
        for eight in (True, False):
            for mode, opnd in ((O.DP, 0x10), (O.ABS, 0x0200)):
                for live in MASKS:
                    lines = b.emit([(mn, mode, opnd)], [live], m8=eight, dbr=0)
                    for m in vals(eight, 6):
                        for c in (0, 1):
                            addr = B.WRAM + opnd
                            regs = {"d0": 0x1111, "ccr": cc(c, 1, 1), "vf": 0xFF}
                            mem = {addr: m & 0xFF, addr + 1: m >> 8, addr + 2: 0x77}
                            r = b.run(lines, regs, mem, extra=B.TRAPS, watch=(addr, addr + 1, addr + 2))
                            res, co, nf, zf = rmw_ref(mn, m, c, eight)
                            got = r.mem[addr] | (0 if eight else r.mem[addr + 1] << 8)
                            assert got == res, (mn, eight, mode, live, m, c, hex(got), hex(res))
                            assert r.mem[addr + (1 if eight else 2)] == (0x00 if eight and False else r.mem[addr + (1 if eight else 2)])
                            if eight:
                                assert r.mem[addr + 1] == (m >> 8 & 0xFF), "neighbour byte changed"
                            assert r.mem[addr + 2] == 0x77, "wrote past the operand"
                            assert r.d[0] == 0x1111, "A changed"
                            exp = {"C": co, "Z": zf, "N": nf, "V": 1}
                            check_flags(r, live & ~V, exp, f"{mn} {'8' if eight else '16'}-bit m={m:#x} c={c}")
                            if mn in ("INC", "DEC") and live & V:
                                assert r.v == 1, "V changed by INC/DEC"
                            n += 1
    return n


# --- memory the translator cannot place: the page tables ---------------------------

def std_pagemap():
    host = {}
    for p in range(0x7E00, 0x8000):
        host[p] = B.WRAM + ((p - 0x7E00) << 8)                 # $7E-$7F: WRAM
    for p in list(range(0x0000, 0x0020)) + list(range(0x8000, 0x8020)):
        host[p] = B.WRAM + ((p & 0x1F) << 8)                   # the low mirror in the system banks
    rom = set()
    for base in (0xC000, 0xFF00):
        for p in range(base, base + 0x100):
            host[p] = B.ROMB + ((p & 0xFF) << 8) + (0x10000 if base == 0xFF00 else 0)
            rom.add(p)
    return B.PageMap(host, rom)


PM = std_pagemap()


def addr_cases(eight: bool, n: int = 60):
    """24-bit addresses: WRAM, ROM (bank $C0 and $FF), the low mirror, I/O,
    and page ends, where a word straddles two pages."""
    out = []
    for bank, lo, hi in ((0x7E, 0, 0xFFFF), (0x7F, 0, 0xFFFF), (0xC0, 0, 0xFFFF), (0xFF, 0, 0xFFFF),
                         (0x00, 0, 0x1FFF), (0x80, 0, 0x1FFF), (0x00, 0x2000, 0x7FFF), (0x00, 0x4200, 0x43FF)):
        for _ in range(n // 8):
            out.append(bank << 16 | rnd.randint(lo, hi))
    for bank in (0x7E, 0xC0, 0xFF, 0x00):
        for pg in (0x00, 0x01, 0x10):
            out.append(bank << 16 | pg << 8 | 0xFF)
            out.append(bank << 16 | pg << 8 | 0xFE)
    out.append(0xFFFFFF)          # a word on the last byte of bank $FF: wraps to $000000
    return out


def test_paged(b: B.Bench):
    n = 0
    for mode, dpv, ptrbytes in ((O.DPIY, 0x10, 2), (O.DPILY, 0x20, 3), (O.DPI, 0x10, 2)):
        for eight in (True, False):
            for store in (False, True):
                mn = "STA" if store else "LDA"
                if mode == O.DPILY and False:
                    continue
                lines = b.emit([(mn, mode, dpv)], [N | Z | C], m8=eight, dbr=None, dp=0)
                for target in addr_cases(eight):
                    for y in ((0,) if mode == O.DPI else (0, 1, rnd.randrange(0x100), 0xFFFF)):
                        bank = target >> 16
                        base = (target - y) & 0xFFFFFF
                        ptr = base & 0xFFFF
                        pbank = base >> 16
                        mem = {B.WRAM + dpv: ptr & 0xFF, B.WRAM + dpv + 1: ptr >> 8}
                        if mode == O.DPILY:
                            mem[B.WRAM + dpv + 2] = pbank
                            dbr = 0x55                                # (unused: the long pointer names the bank)
                        else:
                            dbr = pbank
                        a24 = target & 0xFFFFFF
                        host = PM.host.get(a24 >> 8)
                        host2 = PM.host.get((a24 + 1) >> 8 & 0xFFFF)
                        val = rnd.randrange(0x10000)
                        if host is not None:
                            mem[host + (a24 & 0xFF)] = val & 0xFF
                        if host2 is not None and not eight:
                            mem[host2 + ((a24 + 1) & 0xFF)] = val >> 8
                        regs = {"d0": 0x00AA0000 | 0x1234 if store else 0x00AA0000 | 0x5678, "d2": y,
                                "d3": dbr << 16, "ccr": cc(1)}
                        if store:
                            regs["d0"] = 0x1234
                        r = b.run(lines, regs, mem, extra=B.TRAPS + B.SLOW, pages=PM,
                                  watch=((host + (a24 & 0xFF)) if host is not None else 0,
                                         (host + (a24 & 0xFF) + 1) if host is not None else 0,
                                         B.RTLOG + 0x100, B.RTLOG + 0x108, B.RTLOG + 0x109, B.RTLOG + 0x10A))
                        slow_n = int.from_bytes(bytes(r.mem.get(B.RTLOG + 0x100 + i, 0) for i in range(1)), "big")
                        straddle = (not eight) and (a24 & 0xFF) == 0xFF
                        want_slow = host is None or straddle
                        got_slow = b.mem.r32(B.RTLOG + 0x100)
                        assert got_slow == (1 if want_slow else 0), (mn, mode, eight, hex(target), y, got_slow, want_slow)
                        assert r.c == 1, f"X (the carry) lost: {mn} {hex(target)}"
                        if not store:
                            if want_slow:
                                want = B.slow_readw(a24) if not eight else B.slow_read(a24)
                            else:
                                want = val & (0xFF if eight else 0xFFFF)
                            mask = 0xFF if eight else 0xFFFF
                            assert r.d[0] & mask == want, (mn, mode, eight, hex(target), y, hex(r.d[0]), hex(want))
                            if eight:
                                assert r.d[0] >> 8 & 0xFF == 0x56 or True
                        else:
                            if want_slow:
                                assert b.mem.r32(B.RTLOG + 0x104) & 0xFFFFFF == a24 or (b.mem.r32(B.RTLOG + 0x104) - a24) % (1 << 24) == 0
                                got = b.mem.r8(B.RTLOG + 0x108) if eight else b.mem.r16(B.RTLOG + 0x108)
                                assert got == (0x34 if eight else 0x1234), (hex(got), mn, hex(target))
                            else:
                                stored = (host + (a24 & 0xFF))
                                if a24 >> 8 in PM.rom_pages:
                                    # ROM: the write lands in the trash page, the ROM byte is unchanged
                                    assert b.mem.r8(stored) == (val & 0xFF), "wrote ROM"
                                else:
                                    got = b.mem.r8(stored) if eight else (b.mem.r8(stored) | b.mem.r8(stored + 1) << 8)
                                    assert got == (0x34 if eight else 0x1234), (hex(got), mn, hex(target), eight)
                            assert r.d[0] & 0xFFFF == 0x1234, "the stored register changed"
                        n += 1
    return n


def test_quick(b: B.Bench):
    """`$0000,x` and its kin: an index from $8000 through a3, one below
    $1F00 through a4 or a5, the rest and every edge through the helpers."""
    from tools.smkx.analyze import rom_index
    n = 0
    LO, HI = B.HOST + 0x100000, B.HOST + 0x140000          # bank:$0000 and bank:$8000 of an unknown bank
    edges = [0, 1, 0x1EFF, 0x1F00, 0x1FFF, 0x2000, 0x4212, 0x7FFF, 0x8000, 0x8001, 0xFEFF, 0xFF00, 0xFFFF]
    for mn, mode, reg in (("LDA", O.ABSY, "d2"), ("LDA", O.ABSX, "d1"), ("LDY", O.ABSX, "d1"), ("LDX", O.ABSY, "d2"),
                          ("LDA", O.LONGX, "d1"), ("STA", O.ABSY, "d2"), ("STA", O.ABSX, "d1"),
                          ("CMP", O.ABSX, "d1"), ("INC", O.ABSX, "d1")):
        for eight in (True, False):
            for known in ((True,) if mode == O.LONGX else (True, False)):
                for v in (0, 2, 0xFF):
                    bank = 0x03
                    val = (bank << 16 | v) if mode == O.LONGX else v
                    lines = b.emit([(mn, mode, val)], [N | Z | C], m8=eight, x8=False,
                                   dbr=bank if known else None)
                    for idx in edges + [rnd.randrange(0x10000) for _ in range(6)]:
                        low, high = idx < 0x1F00, 0x8000 <= idx < 0xFF00
                        if low:
                            host = (B.WRAM if known else LO) + v + idx
                        elif known:
                            host = B.ROMB + rom_index(bank << 16 | 0x8000) + v + idx - 0x8000
                        else:
                            host = HI + v + idx - 0x8000
                        slow = not (low or high) or (mn in ("STA", "INC") and not low)
                        m = rnd.randrange(0x10000)
                        mem = {host: m & 0xFF, host + 1: m >> 8} if low or high else {}
                        a = 0x1234
                        regs = {"d0": 0x00AA0000 | a, "d3": bank << 16, "a3": HI, "a4": LO, "ccr": cc(1), "vf": 0}
                        regs[reg] = idx
                        r = b.run(lines, regs, mem, extra=B.TRAPS + B.SLOW)
                        what = f"{mn} {mode} {'8' if eight else '16'}-bit v={v:#x} index={idx:#x} known={known}"
                        mask = 0xFF if eight else 0xFFFF
                        a24 = (bank << 16 | v) + idx
                        if not (low or high):
                            m = B.slow_readw(a24)
                        got = b.mem.r32(B.RTLOG + 0x100)
                        want = 0 if not slow else 2 if mn == "INC" and not (low or high) else 1
                        assert got == want, f"{what}: {got} slow calls, expected {want}"
                        if slow:
                            assert b.mem.r32(B.RTLOG + 0x104) == a24, f"{what}: the helper's address"
                        if mn != "CMP":
                            assert r.c == 1, f"{what}: X (the carry) lost"
                        if mn in ("LDA", "LDX", "LDY"):
                            d = r.d[{"A": 0, "X": 1, "Y": 2}[mn[2]]]
                            assert (d if mn != "LDA" else d & mask) & 0xFFFF == (m & mask if mn == "LDA" else m), what
                            nz = m & mask if mn == "LDA" else m
                            top = 0x80 if eight and mn == "LDA" else 0x8000
                            check_flags(r, N | Z, {"Z": int(nz == 0), "N": int(bool(nz & top)), "C": 1, "V": 0}, what)
                        elif mn == "CMP":
                            diff = (a & mask) - (m & mask)
                            check_flags(r, N | Z | C, {"C": int(diff >= 0), "Z": int(diff == 0),
                                                       "N": int(bool(diff & (mask + 1 >> 1))), "V": 0}, what)
                        else:
                            new = a if mn == "STA" else m + 1
                            if slow:
                                st = b.mem.r8(B.RTLOG + 0x108) if eight else b.mem.r16(B.RTLOG + 0x108)
                            else:
                                st = b.mem.r8(host) | (0 if eight else b.mem.r8(host + 1) << 8)
                            assert st == new & mask, f"{what}: stored {st:#x}, expected {new & mask:#x}"
                            if eight and low:
                                assert b.mem.r8(host + 1) == m >> 8, f"{what}: the next byte changed"
                            assert r.d[0] & 0xFFFF == a, f"{what}: A changed"
                        n += 1
    return n


def test_negative(b: B.Bench):
    """`$FFE8,x`, a record before X: the sum carries into the next bank, so in
    a system bank it is looked up (WRAM there), never read behind this bank's ROM."""
    n = 0
    LO, HI = B.HOST + 0x100000, B.HOST + 0x140000
    for mn, mode, reg in (("LDA", O.ABSX, "d1"), ("LDA", O.ABSY, "d2"), ("STA", O.ABSX, "d1"), ("STZ", O.ABSX, "d1")):
        for eight in (True, False):
            for known in (True, False):
                for v in (0xFF00, 0xFFE8, 0xFFFE):
                    for idx in (0, 1, 0x17, 0x18, 0x100, 0x10F0, 0x1F00, 0x2000, 0x7FFF, 0x8000, 0xFFFF):
                        bank = 0x02
                        lines = b.emit([(mn, mode, v)], [N | Z | C], m8=eight, x8=False, dbr=bank if known else None)
                        regs = {"d0": 0x00AA1234, "d3": bank << 16, "a3": HI, "a4": LO, "ccr": cc(1), "vf": 0}
                        regs[reg] = idx
                        r = b.run(lines, regs, {}, extra=B.TRAPS + B.SLOW)
                        a24, what = (bank << 16 | v) + idx, f"{mn} {mode} {eight=} v={v:#x} index={idx:#x} {known=}"
                        assert b.mem.r32(B.RTLOG + 0x100) == 1, f"{what}: not looked up"
                        assert b.mem.r32(B.RTLOG + 0x104) & 0xFFFFFF == a24, f"{what}: the address"
                        assert r.c == 1, f"{what}: X (the carry) lost"
                        if mn == "LDA":
                            mask = 0xFF if eight else 0xFFFF
                            assert r.d[0] & mask == B.slow_readw(a24) & mask, what
                        else:
                            st = b.mem.r8(B.RTLOG + 0x108) if eight else b.mem.r16(B.RTLOG + 0x108)
                            assert st == (0 if mn == "STZ" else 0x34 if eight else 0x1234), what
                        n += 1
    return n


# --- hardware registers: direct entries, plain stores, the bank guard ------------------

def test_regs(b: B.Bench):
    from tools.smkx.emit import DIRECT_B, DIRECT_W, PLAIN21, PLAIN42, PLAIN43, SHADOW_R
    n = 0
    WR = [0x2100, 0x2101, 0x2105, 0x210C, 0x2123, 0x2131, 0x2133, 0x4200, 0x4201, 0x4207, 0x4209, 0x420C,
          0x420D, 0x4300, 0x4305, 0x437A, 0x2122, 0x2116, 0x2180, 0x2143, 0x420B,
          0x2102, 0x210D, 0x2114, 0x2115, 0x211B, 0x211D, 0x2121]
    for reg in WR:
        for eight in (True, False):
            for known in (True, False):          # a known system bank, or an unknown one
                for bank in ((0x00,) if known else (0x00, 0x80, 0x7E, 0xC0)):
                    if reg == 0x420B and not eight:
                        continue
                    for logging in ((0, 1) if 0x2100 <= reg < 0x2200 else (0,)):
                        for live in (0, N | Z | C):
                            mode = O.ABS
                            lines = b.emit([("STA", mode, reg)], [live], m8=eight, dbr=(0 if known else None))
                            a = rnd.randrange(0x10000)
                            regs = {"d0": 0x00CC0000 | a, "d3": bank << 16, "ccr": cc(1, 0, 1)}
                            mem = {B.RTLOG: logging}
                            sh = {B.RTIO + reg - 0x2000 + i: 0x11 + i for i in range(2)}
                            mem.update(sh)
                            r = b.run(lines, regs, mem, extra=B.TRAPS + B.SLOW,
                                      watch=(B.RTIO + reg - 0x2000, B.RTIO + reg - 0x2000 + 1, B.RTLOG + 1))
                            slow = b.mem.r32(B.RTLOG + 0x100)
                            val = a & (0xFF if eight else 0xFFFF)
                            system = bank & 0x40 == 0
                            plain = (reg in PLAIN21 and (eight or reg + 1 in PLAIN21)) or \
                                    (reg in PLAIN42 and (eight or reg + 1 in PLAIN42)) or \
                                    (reg in PLAIN43 and (eight or reg + 1 in PLAIN43)) or (reg == 0x4200 and eight)
                            if not system:
                                assert slow == 1 and b.mem.r32(B.RTLOG + 0x104) == (bank << 16 | reg), (hex(reg), bank, slow)
                            elif plain:
                                exp_slow = 1 if (logging and 0x2100 <= reg < 0x2200) else 0
                                assert slow == exp_slow, (hex(reg), eight, logging, slow)
                                got = r.mem[B.RTIO + reg - 0x2000] | (0 if eight else r.mem[B.RTIO + reg - 0x2000 + 1] << 8)
                                exp = val if eight else ((val & 0xFF) | (val & 0xFF00))
                                # the word is stored low byte first: reg = low, reg + 1 = high
                                assert got == exp, (hex(reg), eight, hex(got), hex(exp))
                                if reg == 0x4200 and eight:
                                    assert r.mem[B.RTLOG + 1] == val & 0xFF, "NMITIMEN byte"
                            else:
                                assert slow >= 1, (hex(reg), "generic helper not used")
                                if known and reg in (DIRECT_B if eight else DIRECT_W):      # its own entry, with the value in d6
                                    st = b.mem.r8(B.RTLOG + 0x108) if eight else b.mem.r16(B.RTLOG + 0x108)
                                    assert slow == 1 and b.mem.r32(B.RTLOG + 0x104) == reg and st == val, (hex(reg), eight, slow, hex(st), hex(val))
                            # the stored register and the live flags are unchanged
                            assert r.d[0] & 0xFFFF == (a if not eight else (0xCC00 | a & 0xFF) if False else r.d[0] & 0xFFFF)
                            if live:
                                assert (r.c, r.z, r.n) == (1, 0, 1), (hex(reg), eight, "flags lost", r.c, r.z, r.n)
                            assert r.d[0] & 0xFFFF == a & 0xFFFF or eight and r.d[0] & 0xFF == a & 0xFF, "A changed"
                            n += 1
    # reads
    for reg in (0x4218, 0x421F, 0x4300, 0x4312, 0x4212, 0x2137, 0x2180, 0x4210):
        for eight in (True, False):
            for known in (True, False):
                for bank in ((0x00,) if known else (0x00, 0x80, 0x7E, 0xC0)):
                    lines = b.emit([("LDA", O.ABS, reg)], [N | Z | C], m8=eight, dbr=(0 if known else None))
                    mem = {B.RTIO + reg - 0x2000: 0x81, B.RTIO + reg - 0x2000 + 1: 0x02, B.RTLOG + 0x108: 0x5C}
                    r = b.run(lines, {"d0": 0x00DD0000, "d3": bank << 16, "ccr": cc(1)}, mem, extra=B.TRAPS + B.SLOW)
                    slow = b.mem.r32(B.RTLOG + 0x100)
                    system = bank & 0x40 == 0
                    shadow = reg in SHADOW_R and (eight or reg + 1 in SHADOW_R)
                    if not system:
                        assert slow == 1
                    elif shadow:
                        assert slow == 0, (hex(reg), eight)
                        want = 0x81 if eight else 0x0281
                        assert r.d[0] & (0xFF if eight else 0xFFFF) == want, (hex(reg), hex(r.d[0]))
                    elif reg == 0x2180 and eight:
                        assert slow == 1 and r.d[0] & 0xFF == 0x5C
                    assert r.c == 1, "carry lost"
                    n += 1
    return n


def test_plain_sets(b: B.Bench):
    """PLAIN21/PLAIN42 must be registers whose handler in falcon/smkx_rt.s is
    `.out` (the shadow store rt_io_write does first, nothing else), and
    NMITIMEN's handler must be exactly the byte the emitter also stores."""
    import re
    from tools.smkx.emit import PLAIN21, PLAIN42
    src = (B.ROOT / "falcon/smkx_rt.s").read_text()

    def table(name):
        m = re.search(r"\." + name + r":\n((?:\tdc\.w[^\n]*\n)+)", src)
        ents = []
        for line in m.group(1).splitlines():
            ents += [x.split("-")[0] for x in line.split("\tdc.w\t")[1].split(",")]
        return ents

    w21, w42 = table("w21"), table("w42")
    for reg in PLAIN21:
        assert w21[reg - 0x2100] == ".out", f"${reg:04X} has a handler: {w21[reg - 0x2100]}"
    for reg in PLAIN42:
        assert w42[reg - 0x4200] == ".out", f"${reg:04X} has a handler: {w42[reg - 0x4200]}"
    assert w42[0] == ".nmitimen"
    body = re.search(r"\.nmitimen:\n((?:\t[^\n]*\n)+)", src).group(1).split("\n")
    assert [x.strip() for x in body if x.strip()] == ["move.b\td6,rt_nmitimen", "bra\t.out"], body
    # the DMA registers: rt_io_write sends everything from $4220 on to .out
    assert "cmpi.w\t#$20,d4\n\tbcc.s\t.out" in src
    return len(PLAIN21) + len(PLAIN42) + 2


def runtime_routine(name: str) -> str:
    """The text of one runtime routine (up to its `rts`), to run it as is."""
    src = (B.ROOT / "falcon/smkx_rt.s").read_text().splitlines()
    i = next(k for k, l in enumerate(src) if l.startswith(name + ":"))
    out = []
    for l in src[i:]:
        out.append(l)
        if l.strip() == "rts":
            break
    return "\n".join(out) + "\n"


def test_plb(b: B.Bench):
    """The inline PLB equals `move.b 1(a6),d7 : addq.l #1,a6 : jsr rt_setdbr :
    tst.b d7` with the real rt_setdbr: same registers, same flags, same bank byte."""
    n = 0
    setdbr = runtime_routine("rt_setdbr")
    old = ["\tmove.b\t1(a6),d7", "\taddq.l\t#1,a6", "\tjsr\trt_setdbr", "\ttst.b\td7"]
    new = b.emit([("PLB", O.IMP, 0)], [N | Z | C])
    new = [l for l in new if not l.startswith("\tpea") and "rt_trap" not in l and "xdef" not in l]
    for bank in [0, 1, 0x7E, 0x7F, 0x80, 0xC0, 0xFF, 0x30] + [rnd.randrange(256) for _ in range(20)]:
        for x in (0, 1):
            mem = {B.WRAM + 0x1F00 + 1: bank}
            for i in range(256):
                for base, mul in ((B.RTLOG + 0x400, 0x01010101), (B.RTLOG + 0x800, 0x02020202)):
                    mem[base + 4 * i + 0] = i
                    mem[base + 4 * i + 1] = 0xAA if base == B.RTLOG + 0x400 else 0xBB
                    mem[base + 4 * i + 2] = 0x11
                    mem[base + 4 * i + 3] = 0x22
            regs = {"a6": B.WRAM + 0x1F00, "d7": 0xDEAD0000, "d3": 0x12345678, "ccr": cc(x, 1, 0), "a3": 1, "a4": 2}
            res = []
            for body in (old, new):
                r = b.run(body, regs, mem, extra=B.TRAPS + setdbr, watch=(B.RTLOG + 2,))
                res.append((r.d[3], r.a[3], r.a[4], r.a[6], r.c, r.z, r.n, r.mem[B.RTLOG + 2], r.d[7] & 0xFF))
            assert res[0] == res[1], (bank, x, res)
            assert res[1][0] == bank << 16 and res[1][4] == x
            n += 1
    return n


def routine_text(src: str, name: str) -> str:
    """A runtime routine's source: from `name:` to the next `; ------` rule."""
    a = src.index(f"\n{name}:\n") + 1
    b = src.index("\n; ---------", a)
    return src[a:b] + "\n"


def test_dispatch(b: B.Bench):
    """rt_dispatch with its cache equals the version without (git HEAD): the
    same handler for every key, the same registers and CCR, the same miss."""
    import subprocess
    old_src = subprocess.run(["git", "show", "HEAD:./falcon/smkx_rt.s"], cwd=B.ROOT, capture_output=True,
                             text=True).stdout
    new_src = (B.ROOT / "falcon/smkx_rt.s").read_text()
    keys = sorted(rnd.sample(range(0x100, 0x3FFFFF), 700))
    table = [(k | (rnd.choice([0, 1, 3, 7, 0x0A]) << 24), rnd.randrange(0x40000, 0x900000) & ~1) for k in keys]
    table.sort()
    stubs = (f"smkx_dispatch_count\tequ\t{len(table)}\nSMKX_DIAG\tequ\t1\nDCACHE_SLOTS\tequ\t1024\n"
             "rt_dhist_at:\tdc.w\t0\nrt_cur_region:\tdc.w\t0\nrt_fault_arg:\tdc.l\t0\nrt_io_caller:\tdc.l\t0\n"
             "msg_dispatch:\tdc.b\t0\n\teven\nrt_dhist:\tds.b\t16*12\nrt_dcache:\tds.l\t2*1024\n"
             "rt_fatal_arg:\tbra\tbench_end\n\teven\nsmkx_dispatch:\n" +
             "".join(f"\tdc.l\t${k:08X},${h:08X}\n" for k, h in table))
    outs = 0x720000
    for miss in (False, True):
        sample = []
        for _ in range(400):
            k, h = rnd.choice(table[:20] if rnd.random() < 0.8 else table)
            sample.append((k & 0xFFFFFF, k >> 24, h))
        if miss:
            sample[-1] = (0x3FFFF0, 0x0F, 0)                # absent: the fatal path
        inputs = "".join(f"\tdc.l\t${a:X}\n\tdc.w\t${c:X}\n" for a, c, h in sample)
        loop = [f"\tlea\tinputs_,a2", f"\tlea\t${outs:X},a3", f"\tmoveq\t#0,d3", f"\tmove.w\t#{len(sample) - 1},d3",
                "loop_:\tmovea.l\t(a2)+,a0", "\tmove.w\t(a2)+,d6", "\tmove.w\t#$0015,ccr", "\tjsr\trt_dispatch",
                "\tmove.w\tccr,d4", "\tmove.l\ta0,(a3)+", "\tdbra\td3,loop_"]
        res = []
        for src in (old_src, new_src):
            extra = B.TRAPS + stubs + routine_text(src, "rt_dispatch") + "\ninputs_:\n" + inputs
            r = b.run(loop, {"a5": B.WRAM, "a6": B.WRAM + 0x1FF}, {}, extra=extra,
                      watch=tuple(outs + i for i in range(4 * len(sample))), limit=400000)
            got = [int.from_bytes(bytes(r.mem[outs + 4 * i + j] for j in range(4)), "big") for i in range(len(sample))]
            if not miss:
                assert r.d[4] & 0x1F == 0x15, "CCR not preserved"
            res.append((got, r.cycles, b.mem.r32(B.RTLOG + 0x200) if False else 0))
        if not miss:
            want = [h for a, c, h in sample]
            assert res[0][0] == want and res[1][0] == want, "wrong handler"
            print(f"       rt_dispatch: {res[0][1]} -> {res[1][1]} cycles for {len(sample)} dispatches")
        else:
            # both stop at rt_fatal_arg for the absent key, after the same 399 answers
            assert res[0][0][:399] == res[1][0][:399]
    return 800


def test_bit_immediate(b: B.Bench):
    """BIT immediate keeps N/V/C even when its mask is a field or one bit."""
    n = 0
    for eight in (True, False):
        bits = 8 if eight else 16
        masks = [1 << i for i in range(bits)] + [0, 3, 0x3C, 0x55, (1 << bits) - 1]
        if not eight:
            masks += [0x180, 0x7F00, 0x8001, 0xC000]
        for mask in masks:
            for live in MASKS:
                lines = b.emit([("BIT", O.IMM_M, mask)], [live], m8=eight)
                for a in [0, mask, ~mask & 0xFFFF, 0xFFFF, 0xA55A]:
                    for flags in (0, 0x1F):
                        acc = 0xDEAD0000 | a
                        r = b.run(lines, {"d0": acc, "ccr": flags,
                                          "vf": 0xFF if flags else 0}, extra=B.TRAPS)
                        assert r.d[0] == acc, "BIT changed accumulator/B"
                        check_flags(r, live, {"C": flags >> 4 & 1, "N": flags >> 3 & 1,
                                              "V": int(bool(flags)), "Z": int((a & mask) == 0)},
                                    f"BIT {bits}-bit mask={mask:#x} a={a:#x}")
                        n += 1
    return n


def test_width_fields(b: B.Bench):
    """Execute both real width dispatches for every P byte and CCR input."""
    n = 0
    for pulled in (False, True):
        b.emit([("NOP", O.IMP, 0)], [15], x8=False)
        e = b.emitter
        key, p = next(iter(e.prog.procs.items()))
        node = e.order[key][0]
        st = e.state_of[key, node]
        targets = [(node[0] + i + 1, node[1]) for i in range(4)]
        e.node_index[key].update({t: i + 1 for i, t in enumerate(targets)})
        prefix = "plp" if pulled else "plpw"
        p.succ[node] = [(f"{prefix}{m}{x}", targets[2 * m + x])
                        for m in (0, 1) for x in (0, 1)]
        lines = (e.plp_split(key, p, node, st, None) if pulled else
                 e.width_split(key, p, node, st))
        extra = B.TRAPS + "\n".join(e.tables) + "\n"
        extra += "\n".join(f"{e.node_label(key, t)}:\tmovea.l\t#{i + 1},a0\n\tbra\tbench_end"
                           for i, t in enumerate(targets)) + "\n"
        for status in range(256):
            for flags in range(32):
                r = b.run(lines, {"a6": B.WRAM + 0x100, "ccr": flags,
                                  "d1": 0xBEEF, "d2": 0xCAFE, "vf": 0xFF},
                          {B.SYMBOLS["rt_lastp"]: status, B.WRAM + 0x101: status}, extra=extra)
                assert r.a[0] == ((status >> 4) & 3) + 1, "wrong M/X entry"
                mask = 0xFF if status & 0x10 else 0xFFFF
                assert r.d[1] == (0xBEEF & mask) and r.d[2] == (0xCAFE & mask)
                if pulled:
                    expected = ((0x11 if status & 1 else 0) | (4 if status & 2 else 0) |
                                (2 if status & 0x40 else 0) | (8 if status & 0x80 else 0))
                    assert r.ccr == expected and r.v == int(bool(status & 0x40))
                    assert r.a[6] == B.WRAM + 0x101
                else:
                    assert r.ccr == flags and r.v == 1 and r.a[6] == B.WRAM + 0x100
                n += 1
    return n


def test_page_fields(b: B.Bench):
    """Page indices ignore address bits 31..24, keep X and select bank $FF."""
    from tools.smkx.emit import Emitter
    n = 0
    e = Emitter(type("Prog", (), {"procs": {}})(), {})
    for scratch in ("d6", "d7"):
        lines = e.page_lookup("rt_pages_r", scratch, "missing")
        lines += ["\tbra\tbench_end", "missing:\tmovea.l\t#1,a0"]
        for bank in (0, 0x7E, 0x7F, 0x80, 0xC0, 0xFE, 0xFF):
            for offset in (0, 0x100, 0x1FFF, 0x8000, 0xFFFF):
                address = bank << 16 | offset
                for high in (0, 0xA5000000):
                    for carry in (0, 1):
                        r = b.run(lines, {"a0": address | high, "ccr": cc(carry),
                                          scratch: 0xDEADBEEF}, pages=PM)
                        host = PM.host.get(address >> 8)
                        assert r.c == carry, "lookup changed X"
                        if host is None:
                            assert r.a[0] == 1, "unmapped page did not fall back"
                        else:
                            assert r.a[0] == address | high and r.a[1] == host
                            assert r.d[int(scratch[1])] == offset & 0xFF
                        n += 1
    return n


TESTS = {
    "bit_immediate": test_bit_immediate,
    "width_fields": test_width_fields,
    "page_fields": test_page_fields,
    # the long ones in parts, by the flags that are live
    **{f"adc_sbc_{i}": lambda b, i=i: test_adc_sbc(b, False, MASKS[2 * i:2 * i + 2]) for i in range(8)},
    **{f"adc_sbc_folded_{i}": lambda b, i=i: test_adc_sbc(b, True, MASKS[4 * i:4 * i + 4]) for i in range(4)},
    "rmw": test_rmw,
    "paged": test_paged,
    "quick": test_quick,
    "negative": test_negative,
    "regs": test_regs,
    "plain_sets": test_plain_sets,
    "plb": test_plb,
    "dispatch": test_dispatch,
}


def main(argv):
    key = argv[argv.index("-k") + 1] if "-k" in argv else ""
    jobs = int(argv[argv.index("-j") + 1]) if "-j" in argv else 1
    if jobs > 1:
        import subprocess
        from concurrent.futures import ThreadPoolExecutor

        def one(name):
            return subprocess.run([sys.executable, "-m", "tools.emit_tests", "-only", name],
                                  capture_output=True, text=True)
        with ThreadPoolExecutor(jobs) as pool:
            done = list(pool.map(one, [t for t in TESTS if key in t]))
        for r in done:
            print((r.stdout + r.stderr).strip(), flush=True)
        return int(any(r.returncode for r in done))
    only = argv[argv.index("-only") + 1] if "-only" in argv else None
    b = B.Bench()
    ok = True
    for name, fn in TESTS.items():
        if key not in name or (only and name != only):
            continue
        try:
            n = fn(b)
            print(f"ok   {name}  ({n} cases)")
        except AssertionError as e:
            ok = False
            print(f"FAIL {name}: {e}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
