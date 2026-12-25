"""Processor-flag liveness over the analysed program.

The emitter computes a 65816 flag only where a later instruction can read
it, and preserves a flag across an instruction only where it stays live.
Nodes are (procedure key, node) pairs; flags flow into callees at calls and
from every return back to each caller's continuation. Returns from
procedures entered from outside the program (the vectors) keep everything
live. A handler reached through a pointer dispatch returns to whichever site
dispatched it: the runtime looks the target up by the site's widths alone, so
every site with the same dispatch code is taken as a possible caller of every
target such a site has.

PHP reads the flags for the PLP that pulls them: a P byte is followed from
the PHP to the PLPs of the same procedure at the same stack depth, and to
PUSHED, which stands for every P byte pulled below a procedure's entry. A P
byte read as data (PLA, a stack-relative load) needs them all.

The registers are followed the same way (AL, AH, XR, YR): a 16-bit store
swaps the register's bytes and need not swap them back when nothing reads
the register again.
"""

from __future__ import annotations

from . import analyze
from . import opcodes as O

C, Z, N, V = 1, 2, 4, 8
ALL = C | Z | N | V
AL, AH, XR, YR = 16, 32, 64, 128
AR = AL | AH
REGS = AR | XR | YR
EVERY = ALL | REGS

NZ_DEFS = {
    "LDA", "LDX", "LDY", "PLA", "PLX", "PLY", "PLB", "TAX", "TAY", "TXA", "TYA",
    "TSX", "TXY", "TYX", "TSC", "TDC", "AND", "ORA", "EOR", "INC", "DEC", "INX",
    "INY", "DEX", "DEY", "XBA", "PLD",
}


def uses(mn: str) -> int:
    if mn in ("ADC", "SBC", "ROL", "ROR", "BCC", "BCS"):
        return C
    if mn in ("BEQ", "BNE"):
        return Z
    if mn in ("BMI", "BPL"):
        return N
    if mn in ("BVC", "BVS"):
        return V
    return 0


def defs(mn: str, mode: str, value: int) -> int:
    if mn in NZ_DEFS:
        return N | Z
    if mn in ("ADC", "SBC", "PLP", "RTI"):
        return ALL
    if mn in ("CMP", "CPX", "CPY", "ASL", "LSR", "ROL", "ROR"):
        return N | Z | C
    if mn == "BIT":
        return Z if mode == O.IMM_M else N | V | Z
    if mn in ("TRB", "TSB"):
        return Z
    if mn in ("CLC", "SEC"):
        return C
    if mn == "CLV":
        return V
    if mn in ("REP", "SEP"):
        out = 0
        if value & 0x01: out |= C
        if value & 0x02: out |= Z
        if value & 0x40: out |= V
        if value & 0x80: out |= N
        return out
    return 0


PUSHED = ("pushed P", None)
INDEX_X = {O.DPX, O.ABSX, O.LONGX, O.DPIX, O.ABSIX}
INDEX_Y = {O.DPY, O.ABSY, O.DPIY, O.DPILY, O.SRIY}
ACC_READ = {"STA", "AND", "ORA", "EOR", "ADC", "SBC", "CMP", "BIT", "TSB", "TRB", "PHA"}
ACC_STEP = {"INC", "DEC", "ASL", "LSR", "ROL", "ROR"}


def reg_uses(mn: str, mode: str, m8, x8) -> int:
    """Registers an instruction reads (A by halves; unknown widths: both)."""
    out = 0
    if mode in INDEX_X:
        out |= XR
    if mode in INDEX_Y:
        out |= YR
    acc = AL if m8 else AR
    if mn in ACC_READ or (mn in ACC_STEP and mode == O.IMP):
        out |= acc
    elif mn in ("TAX", "TAY"):
        out |= AL if x8 else AR
    elif mn in ("TCD", "TCS", "XBA"):
        out |= AR
    elif mn in ("TXA", "TXY", "TXS", "STX", "PHX", "CPX", "INX", "DEX"):
        out |= XR
    elif mn in ("TYA", "TYX", "STY", "PHY", "CPY", "INY", "DEY"):
        out |= YR
    elif mn in ("MVN", "MVP"):
        out |= REGS
    elif mn in ("BRK", "COP", "WDM", "WAI", "STP", "RTI"):
        out |= REGS
    return out


def reg_defs(mn: str, mode: str, m8, x8) -> int:
    """Registers an instruction gives a new value whatever they held. An
    8-bit load leaves A's high half; the index registers have none."""
    if mn in ("LDA", "PLA", "TXA", "TYA"):
        return 0 if m8 is None else AL if m8 else AR
    if mn in ("TDC", "TSC"):
        return AR
    if x8 is None:
        return 0
    if mn in ("LDX", "PLX", "TAX", "TYX", "TSX"):
        return XR
    if mn in ("LDY", "PLY", "TAY", "TXY"):
        return YR
    return 0


def reads_pushed_p(d, st) -> bool:
    """Whether an instruction takes a pushed P byte as data. S+1 is the last
    byte pushed; below the procedure's entry anything may lie."""
    if d.mode in (O.SR, O.SRIY):
        if d.mnem == "STA" and d.mode == O.SR:
            return False
        first, n = d.value, 1 if d.mode == O.SR and st.m8 else 2
    elif d.mnem in ("PLA", "PLX", "PLY", "PLB", "PLD"):
        eight = d.mnem == "PLB" or d.mnem != "PLD" and (st.m8 if d.mnem == "PLA" else st.x8)
        first, n = 1, 1 if eight else 2
    else:
        return False
    top = st.stack[::-1]
    for i in range(first - 1, first - 1 + n):
        if i < len(top) and top[i][0] == "p" or i >= len(top) and d.mode in (O.SR, O.SRIY):
            return True
    return False


def dispatch_code(p, node, st) -> int | None:
    """What rt_dispatch looks a target up by, beside its address (the
    emitter's dispatch_ctx); None when the site is no pointer dispatch."""
    desc = p.dynamic.get(node)
    if desc is None or desc.startswith(("table", "stackjump", "patched", "ramcode", "ramjml")):
        return None
    return (1 if st.m8 else 0) | (2 if st.x8 else 0) | (4 if st.d else 0) | \
        ((analyze.dbr_class(st.dbr) << 4) if analyze.DISPATCH_BANK else 0)


class Live(dict):
    """live_out with the registers (a plain dict of flag masks has none)."""
    regs = True
    pushed = None       # (procedure, stack depth after the PHP) -> flags its PLPs hand on
    graph = None        # (succ, use, kill, always_live), to ask why something is live


def compute(prog, hooks=frozenset()) -> dict:
    """live_out[(pkey, node)] -> mask of flags and registers. hooks: the
    addresses with a probe or mark, which may read every register. (A native
    routine reads what the code it stands for reads.)"""
    procs = prog.procs
    succ: dict = {}
    preds: dict = {}
    use: dict = {}
    kill: dict = {}

    def add(a, b):
        succ.setdefault(a, set()).add(b)
        preds.setdefault(b, set()).add(a)

    def ret(pkey):
        return ("return", pkey)

    def conts_of(ckey, cnode):
        return [(ckey, dest) for (cn, ex), dest in procs[ckey].conts.items() if cn == cnode]

    entry_node = {}
    for pkey, p in procs.items():
        for st in p.states.get(p.entry, []):
            if st.stack == () and st.esc == 0:
                entry_node[pkey] = (pkey, (p.entry, st.key()))
                break
    always_live = set()
    slots = {PUSHED}

    # Pointer dispatch: per code, a node every site goes to and every target
    # follows, and one every target returns to and every site's continuations
    # follow.
    for pkey, p in procs.items():
        for addr, sts in p.states.items():
            for st in sts:
                node = (addr, st.key())
                code = dispatch_code(p, node, st)
                if code is None:
                    continue
                go, back = ("dispatch", code), ("back", code)
                add((pkey, node), go)
                after = conts_of(pkey, node)
                for c in after:
                    add(back, c)
                if not after:
                    add(back, ret(pkey))            # a tail jump: this procedure's return
                for t in p.calls.get(node, []):
                    if t in procs:
                        add(go, entry_node[t]) if t in entry_node else always_live.add(go)
                        add(ret(t), back)

    for pkey in procs:
        sites = list(prog.callers.get(pkey, ())) + list(prog.dyn_callers.get(pkey, ()))
        links = prog.exit_links.get(pkey, ())
        p = procs[pkey]
        if not sites and not links or any("bytes below" in x for x in p.problems):
            always_live.add(ret(pkey))              # a vector, or a return the analysis lost
        for (ckey, cnode, site) in sites:
            for c in conts_of(ckey, cnode):
                add(ret(pkey), c)
        for link in links:
            add(ret(pkey), ret(link[0]))
        for ckey in p.escaped_to:
            add(ret(pkey), ret(ckey))

    for pkey, p in procs.items():
        for addr, sts in p.states.items():
            d = p.insns.get(addr)
            for st in sts:
                node = (addr, st.key())
                g = (pkey, node)
                if d is None or node in p.traps:
                    use[g], kill[g] = REGS, 0
                    continue
                desc = p.dynamic.get(node, "")
                use[g] = uses(d.mnem) | reg_uses(d.mnem, d.mode, st.m8, st.x8)
                kill[g] = defs(d.mnem, d.mode, d.value) | reg_defs(d.mnem, d.mode, st.m8, st.x8)
                if addr in hooks:
                    use[g] |= REGS
                if d.mnem == "PHP":
                    slot = ("P", (pkey, len(st.stack) + 1))
                    slots.add(slot)
                    add(g, slot)
                    add(slot, PUSHED)
                elif d.mnem == "PLP":
                    slot = ("P", (pkey, len(st.stack))) if st.stack else PUSHED
                    slots.add(slot)
                    for kind, dest in p.succ.get(node, []):
                        add(slot, (pkey, dest))
                elif reads_pushed_p(d, st):
                    always_live.add(PUSHED)
                if desc.startswith(("ramcode", "ramjml")):
                    always_live.add(g)              # code this program does not contain
                    always_live.update(ret(t) for t in p.calls.get(node, []))
                for kind, dest in p.succ.get(node, []):
                    add(g, (pkey, dest))
                for target, ctx in p.calls.get(node, []):
                    ce = entry_node.get((target, ctx))
                    if ce is not None:
                        add(g, ce)
                if d.mnem in ("RTS", "RTL", "RTI") and not desc.startswith("stackjump"):
                    if d.mnem == "RTI" or st.switched:
                        always_live.add(g)          # into another context
                    else:
                        add(g, ret(pkey))
    kill.update({slot: REGS for slot in slots})
    for g in list(succ) + list(preds) + list(always_live) + list(slots):
        use.setdefault(g, 0)
        kill.setdefault(g, 0)
    live_in: dict = {g: 0 for g in use}
    live_out: dict = {g: (EVERY if g in always_live else 0) for g in use}
    work = list(use)
    in_work = set(work)
    while work:
        g = work.pop()
        in_work.discard(g)
        out = live_out[g]
        for s in succ.get(g, ()):
            out |= live_in[s]
        live_out[g] = out
        new_in = use[g] | (out & ~kill[g])
        if new_in != live_in[g]:
            live_in[g] = new_in
            for pr in preds.get(g, ()):
                if pr not in in_work:
                    in_work.add(pr)
                    work.append(pr)
    out = Live(live_out)
    out.pushed = {slot[1]: live_in[slot] & ALL for slot in slots}
    out.graph = succ, use, kill, always_live
    return out
