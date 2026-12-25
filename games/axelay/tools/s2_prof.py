#!/usr/bin/env python3
"""Where stage 2's logic spends its time: the PC samples of an AXLX_S2_PROF=1
build (falcon/s2_rt.s), by 65816 procedure.

    python tools/s2_prof.py BUILD-DIR S2PCnn.BIN... [--top 40] [--by proc|label|node] [--in LABEL]

A sample inside a runtime helper counts for the translated code that called it
(the first of the three longs on its stack that lies in translated code) and is
listed under the helper as well.
"""
import argparse, bisect, collections, re, struct
from pathlib import Path

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("build", type=Path)
ap.add_argument("files", nargs="+", type=Path)
ap.add_argument("--top", type=int, default=40)
ap.add_argument("--by", default="proc", choices=("proc", "label", "node"))
ap.add_argument("--in", dest="inside", help="only samples in this procedure (65816 entry, hex)")
a = ap.parse_args()

nodes, glob = [], []
for line in (a.build / "AXLX.map").read_text(errors="replace").splitlines():
    m = re.match(r"\s*0x([0-9a-fA-F]+)\s+([A-Za-z_]\w*):", line)
    if not m:
        continue
    at, n = int(m.group(1), 16), m.group(2)
    if re.fullmatch(r"[neq]\d+(_\d+)?", n):
        nodes.append((at, n))
    else:
        glob.append((at, n))
base = min(at for at, n in glob if n == "start")
addr, proc = {}, {}
for src in (a.build / "sources.txt").read_text().split():
    cur = entry = None
    for line in (a.build / src).read_text().splitlines():
        m = re.match(r"e(\d+):", line)
        if m:
            cur = m.group(1)
        m = re.match(r"(n(\d+)_\d+):\s+; \$([0-9A-F]{6})", line)
        if m:
            addr[m.group(1)] = int(m.group(3), 16)
            proc.setdefault(m.group(2), int(m.group(3), 16))
nodes.sort(); glob.sort()
nk, gk = [x for x, _ in nodes], [x for x, _ in glob]
lo, hi = nk[0], nk[-1] + 400

def where(pc):
    """(procedure entry, address) of translated code, or None"""
    if not lo <= pc < hi:
        return None
    i = bisect.bisect_right(nk, pc) - 1
    p = re.match(r"[neq](\d+)", nodes[i][1]).group(1)
    j = i
    while j >= 0 and nodes[j][1] not in addr:
        j -= 1
    return proc.get(p, 0), addr.get(nodes[j][1], 0) if j >= 0 else 0

cnt, helper, pair, total = collections.Counter(), collections.Counter(), collections.Counter(), 0
for f in a.files:
    d = f.read_bytes()
    off = struct.unpack(">I", d[:4])[0] - base
    for k in range(4, len(d) - 15, 16):
        v = [x - off for x in struct.unpack(">4I", d[k:k + 16])]
        w, h = where(v[0]), None
        if w is None:
            h = glob[max(0, bisect.bisect_right(gk, v[0]) - 1)][1]
            w = next((x for x in map(where, v[1:]) if x), None)
        total += 1
        key = ("?" if w is None else f"{w[0]:06X}" if a.by == "proc" else f"{w[1]:06X}")
        if a.inside and (w is None or w[0] != int(a.inside, 16)):
            continue
        cnt[key] += 1
        helper[h or "(translated code)"] += 1
        if h:
            pair[key, h] += 1
print(f"{total} samples")
for k, n in cnt.most_common(a.top):
    hs = sorted(((c, h) for (x, h), c in pair.items() if x == k), reverse=True)[:4]
    print(f"{k} {100 * n / total:5.1f}%   " + "  ".join(f"{h} {100 * c / total:.1f}" for c, h in hs if c * 200 > total))
print("where the PC was:", ", ".join(f"{h} {100 * n / total:.1f}%" for h, n in helper.most_common(24)))
