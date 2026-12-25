#!/usr/bin/env python3
"""Stage 2's game logic on the Falcon, timed and checked against snes9x.

    python tools/s2_ticks.py STATE... [--program build/s2x/AXLX.TOS] [--jobs 5]

STATE is a prefix written by `tools/s9x_play.cpp -ticks F:N:K:PREFIX` (PREFIX.s2,
the machine before the first tick, and PREFIXnnnn.mem after tick nnnn).  The
program (Makefile AXLX_S2=1 AXLX_S2_TICKS=N) runs N ticks from each state in
F030Arcade's patched Hatari; this prints the time per tick and the bytes of
WRAM, VRAM, CGRAM and OAM that differ from the SNES's after the same tick.
Built with AXLX_S2_DRAW=1 it also draws after every second tick: the time per
picture, what was drawn, and how many pixels of the last one differ from the
SNES's (PREFIXnnnn.ppm).
Times are emulator times (scripts/run_smkx.py names the binary), not a Falcon's.
"""
from __future__ import annotations
import argparse, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
AREAS = (("WRAM", 0, 0x20000), ("VRAM", 0x20000, 0x10000), ("CGRAM", 0x30000, 512), ("OAM", 0x30200, 544))


PIPE = "cells,redrawn live cells,sprite tiles,head characters,text cells,words to the DSP,rebased,head scan,unsupported".split(",")
STATS = "clean cells,clean rows,restored px,bg tiles,cut tiles,sprites,stars,overlaid,compiled,code bytes,drawn px,head rows,head off,rebased".split(",")


def pixels(ppm: Path, got: Path, png) -> int:
    """Pixels that differ by more than one step of 31 in a colour."""
    import numpy as np
    want = np.frombuffer(ppm.read_bytes()[-224 * 256 * 3:], np.uint8).reshape(224, 256, 3).astype(int)
    v = np.frombuffer(got.read_bytes(), ">u2").reshape(224, 256).astype(int)
    have = np.stack([v >> 11, v >> 6 & 31, v & 31], 2)
    bad = (abs(have - (want * 31 + 127) // 255) > 1).any(2)
    if png:
        from PIL import Image
        mark = want // 3
        mark[bad] = 255, 0, 255
        Image.fromarray(np.hstack([have * 255 // 31, want, mark]).astype(np.uint8)).save(png)
    return int(bad.sum())


def run(job: int, states: list[str], a) -> list[str]:
    # One drive per number of states: the program stops at the first missing file.
    tag = f"{a.tag}{job}n{len(states)}"
    drive = ROOT / "build/axlx" / f"{tag}-drive"
    drive.mkdir(parents=True, exist_ok=True)
    for i, s in enumerate(states):
        shutil.copyfile(s + ".s2", drive / f"S2ST{i:02d}.BIN")
    p = subprocess.run([sys.executable, str(ROOT / "scripts/run_smkx.py"), "--fast", "--timeout", str(a.timeout),
                        "--program", str(a.program), "--tag", tag, "--grep", ""], capture_output=True, text=True)
    out, seen, n, names = [], 0, 0, STATS
    for line in p.stdout.splitlines():
        m = re.search(r"S2 draw (\w+) (.*)", line)
        if m and out:
            d = [int(x, 16) / 38.4 for x in m.group(2).split()][a.skip:]
            out[-1] += f"\n{'':10} draw {sum(d) / len(d):6.2f} ms (max {max(d):6.2f})  interrupts {int(m.group(1), 16) / 38.4 / ticks:5.2f}"
            ppm, got = Path(f"{states[n]}{ticks:04d}.ppm"), drive / f"S2PX{n:02d}.BIN"
            if ppm.is_file() and got.is_file():
                out[-1] += f"  picture: {pixels(ppm, got, a.pictures and Path(a.pictures) / (Path(states[n]).name + 'png'))} pixels differ"
            continue
        m = re.search(r"S2 pipe (.*)", line)
        if m and out:
            v = [int(x, 16) for x in m.group(1).split()]
            k = ticks // 2 - a.skip          # S2_SKIP in falcon/s2_rt.s
            out[-1] += f"\n{'':10} pipe: wait {v[0] / 38.4 / k:.2f}, commands {v[1] / 38.4 / k:.2f}, walk {v[2] / 38.4 / k:.2f} ms a picture; {v[3] / k:.0f} words" + (f"; {v[4]} BAD LISTS" if v[4] else "")
            names = PIPE
            continue
        m = re.search(r"S2 stat (.*)", line)
        if m and out:
            v = [int(x, 16) / (ticks // 2 - (a.skip if names is PIPE else 0)) for x in m.group(1).split()]
            out[-1] += f"\n{'':10} a picture: " + ", ".join(f"{k} {x:.0f}" for k, x in zip(names, v) if x >= .5)
            continue
        m = re.search(r"S2 state (\w+) (\w+) (\w+) (\w+) ticks (.*)", line)
        if not m:
            continue
        seen += 1
        n, nmi, main, worst = (int(x, 16) for x in m.group(1, 2, 3, 4))
        t = [int(x, 16) / 38.4 for x in m.group(5).split()]
        ticks = len(t)
        row = f"{Path(states[n]).name:10} tick {sum(t) / len(t):6.2f} ms (max {max(t):6.2f})  main loop {main / 38.4 / len(t):6.2f} (max pass {worst / 38.4:7.2f})"
        mem = Path(f"{states[n]}{len(t):04d}.mem")
        got = drive / f"S2OUT{n:02d}.BIN"
        if mem.is_file() and got.is_file():
            x, y = mem.read_bytes(), got.read_bytes()
            row += "  differ:"
            for name, at, size in AREAS:
                d = [i for i in range(size) if x[at + i] != y[at + i]]
                row += f" {name} {len(d)}"
                if a.verbose and d:
                    row += "[" + " ".join(f"{i:X}:{x[at+i]:02X}/{y[at+i]:02X}" for i in d[:a.verbose]) + "]"
        out.append(row)
    if seen < len(states):
        out.append(f"{tag}: {seen} of {len(states)} states done; the log ends:\n" + "\n".join(p.stdout.splitlines()[-12:]) + p.stderr[-400:])
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("states", nargs="+")
    ap.add_argument("--program", type=Path, default=ROOT / "build/s2x/AXLX.TOS")
    ap.add_argument("--jobs", type=int, default=5, help="Hatari instances at a time")
    ap.add_argument("--timeout", type=float, default=100)
    ap.add_argument("--tag", default="s2t")
    ap.add_argument("--skip", type=int, default=4, help="pictures left out of the average (the first ones fill the pages)")
    ap.add_argument("--pictures", help="write ours, the SNES's and the difference as PNGs into this folder")
    ap.add_argument("--verbose", type=int, default=0, metavar="N", help="list the first N differing bytes per area (SNES/Falcon)")
    a = ap.parse_args()
    jobs = [a.states[i::a.jobs] for i in range(min(a.jobs, len(a.states)))]
    with ThreadPoolExecutor(len(jobs)) as ex:
        rows = [r for part in ex.map(lambda x: run(*x, a), enumerate(jobs)) for r in part]
    order = {Path(s).name: i for i, s in enumerate(a.states)}
    print("\n".join(sorted(rows, key=lambda r: order.get(r.split()[0], 99))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
