"""Processor-flag liveness over the analysed program.

The emitter computes a 65816 flag only where a later instruction can read
it, and preserves a flag across an instruction only where it stays live.
Nodes are (procedure key, node) pairs; flags flow into callees at calls and
from every return back to each caller's continuation, and from the target
of a tail jump to the returns of the procedure that jumped. Returns from
procedures whose callers are not all known keep everything live.

The registers are followed the same way (AL, AH, XR, YR): a 16-bit store
swaps the register's bytes and need not swap them back when nothing reads
the register again (F030Axelay's `regs`).

The carry's value is followed forwards first (carry_known): after CLC, SEC
and on both ways out of BCC/BCS it is a constant, and what then reads it
(ADC after a clear carry, SBC after a set one, ...) does not need the flag.
"""

from __future__ import annotations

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
    "INY", "DEX", "DEY", "XBA", "PLD", "TCD",
}


def uses(mn: str, carry=None, decimal=False) -> int:
    """Flags an instruction reads; carry: the carry's value where known."""
    if mn in ("ADC", "SBC"):
        return 0 if carry == (0 if mn == "ADC" else 1) and decimal is False else C
    if mn in ("ROL", "ROR"):
        return 0 if carry == 0 else C
    if mn in ("BCC", "BCS"):
        return C if carry is None else 0
    if mn in ("BEQ", "BNE"):
        return Z
    if mn in ("BMI", "BPL"):
        return N
    if mn in ("BVC", "BVS"):
        return V
    if mn == "PHP":
        return ALL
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
    if mn in ACC_READ or (mn in ACC_STEP and mode == O.IMP):
        out |= AL if m8 else AR
    elif mn in ("TAX", "TAY"):
        out |= AL if x8 else AR
    elif mn in ("TCD", "TCS", "XBA"):
        out |= AR
    elif mn in ("TXA", "TXY", "TXS", "STX", "PHX", "CPX", "INX", "DEX"):
        out |= XR
    elif mn in ("TYA", "TYX", "STY", "PHY", "CPY", "INY", "DEY"):
        out |= YR
    elif mn in ("MVN", "MVP", "BRK", "COP", "WDM", "WAI", "STP", "RTI"):
        out |= REGS
    return out


def reg_defs(mn: str, m8, x8) -> int:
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


def carry_known(prog) -> dict:
    """(pkey, node) -> 0 or 1 where the carry has that value whenever the
    instruction starts. Procedures are entered, and calls return, with an
    unknown one."""
    known: dict = {}
    for pkey, p in prog.procs.items():
        val: dict = {}                  # node -> 0, 1 or None (unknown)
        work = []

        def meet(node, v):
            if node not in val:
                val[node] = v
            elif val[node] is None or val[node] == v:
                return
            else:
                val[node] = None
            work.append(node)

        for st in p.states.get(p.entry, []):
            meet((p.entry, st.key()), None)
        for dest in p.conts.values():
            meet(dest, None)
        while work:
            node = work.pop()
            d = p.insns.get(node[0])
            v = val[node]
            if d is None or node in p.traps:
                continue
            mn = d.mnem
            if mn in ("CLC", "SEC"):
                v = 0 if mn == "CLC" else 1
            elif mn in ("REP", "SEP"):
                if d.value & 1:
                    v = 0 if mn == "REP" else 1
            elif mn == "XCE" or defs(mn, d.mode, d.value) & C:
                v = None
            for kind, dest in p.succ.get(node, []):
                if mn in ("BCC", "BCS"):
                    meet(dest, int((mn == "BCS") == (kind == "branch")))
                elif mn in ("JSR", "JSL"):
                    meet(dest, None)
                else:
                    meet(dest, v)
        for node, v in val.items():
            if v is not None:
                known[(pkey, node)] = v
    return known


class Live(dict):
    """live_out: (pkey, node) -> mask of flags and registers."""
    carry: dict = {}


def compute(prog, off=frozenset()) -> Live:
    """off: optimisations left out ("carry", "regs"), to look for a fault."""
    procs = prog.procs
    carry = {} if "carry" in off else carry_known(prog)
    succ: dict = {}
    preds: dict = {}
    use: dict = {}
    kill: dict = {}

    def add(a, b):
        succ.setdefault(a, set()).add(b)
        preds.setdefault(b, set()).add(a)

    entry_node = {}
    for pkey, p in procs.items():
        for st in p.states.get(p.entry, []):
            if st.stack == () and st.esc == 0:
                entry_node[pkey] = (pkey, (p.entry, st.key()))
                break
    always_live = set()

    conts_index: dict = {}

    def conts_of(key):
        idx = conts_index.get(key)
        if idx is None:
            idx = conts_index[key] = {}
            for (cn, ex), dest in procs[key].conts.items():
                idx.setdefault(cn, set()).add(dest)
        return idx

    def returns(key):
        """The node every return of a procedure flows to: the continuations
        of its calls (direct ones, and pointer dispatch sites, whose
        continuation is the "assumed" one), and the returns of procedures
        that end in a jump to it."""
        ret = ("ret", key)
        if ret in use:
            return ret
        use[ret], kill[ret] = 0, 0
        callers = set(prog.callers.get(key, ())) | set(prog.dyn_callers.get(key, ()))
        links = prog.exit_links.get(key, ())
        if not callers and not links:
            always_live.add(ret)
        for (ckey, cnode, site) in callers:
            for dest in conts_of(ckey).get(cnode, ()):
                add(ret, (ckey, dest))
        for tkey, _ in links:
            add(ret, ("ret", tkey))
            todo.append(tkey)
        return ret

    todo: list = []
    for pkey, p in procs.items():
        for addr, sts in p.states.items():
            d = p.insns.get(addr)
            for st in sts:
                node = (addr, st.key())
                g = (pkey, node)
                if d is None or node in p.traps:
                    use[g], kill[g] = 0, 0
                    continue
                use[g] = uses(d.mnem, carry.get(g), st.d) | reg_uses(d.mnem, d.mode, st.m8, st.x8)
                kill[g] = defs(d.mnem, d.mode, d.value) | reg_defs(d.mnem, st.m8, st.x8)
                calls = [entry_node.get(t) for t in p.calls.get(node, [])]
                for ce in calls:
                    if ce is None:
                        always_live.add(g)
                    else:
                        add(g, ce)
                for kind, dest in p.succ.get(node, []):
                    # what is live after a call reaches it through the callee
                    if kind != "return" or not calls:
                        add(g, (pkey, dest))
                if d.mnem in ("RTS", "RTL"):
                    if p.escaped_to or p.escape_exits:
                        always_live.add(g)      # it may return for its caller
                    add(g, returns(pkey))
    while todo:
        returns(todo.pop())
    live_in: dict = {g: 0 for g in use}
    live_out: Live = Live({g: (EVERY if g in always_live else 0) for g in use})
    live_out.carry = carry
    work = list(use)
    in_work = set(work)
    while work:
        g = work.pop()
        in_work.discard(g)
        out = live_out[g]
        for s in succ.get(g, ()):
            out |= live_in.get(s, EVERY)
        live_out[g] = out
        new_in = use[g] | (out & ~kill[g])
        if new_in != live_in[g]:
            live_in[g] = new_in
            for pr in preds.get(g, ()):
                if pr not in in_work:
                    in_work.add(pr)
                    work.append(pr)
    if "regs" in off:
        for g in live_out:
            live_out[g] |= REGS
    return live_out
