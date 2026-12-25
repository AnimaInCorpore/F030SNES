#!/usr/bin/env python3
"""Stage 2 on the Falcon as it is played: pictures a second and the game's speed.

    python tools/s2_live.py STATE... [--program build/s2l/AXLX.TOS] [--jobs 5]

STATE as for tools/s2_ticks.py; the program is built with AXLX_S2=1 AXLX_S2_DRAW=2
AXLX_S2_LIVE=1 AXLX_S2_TICKS=N.  It plays N ticks from each state, a picture
every second V-blank when it can, and logs every picture (falcon/s2_live.s).
The memory after the last tick, and the picture, are compared with the SNES's
where the capture has them (PREFIXnnnn.mem, .ppm).
Emulator times, not a Falcon's.
"""
from __future__ import annotations
import argparse, collections, re, shutil, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from s2_ticks import AREAS, ROOT, pixels

SKIP = 4        # pictures: the first ones draw everything


def run(job: int, state: str, a) -> str:
    tag = f"{a.tag}{job}"
    drive = ROOT / "build/axlx" / f"{tag}-drive"
    drive.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(state + ".s2", drive / "S2ST00.BIN")
    p = subprocess.run([sys.executable, str(ROOT / "scripts/run_smkx.py"), "--fast", "--timeout", str(a.timeout),
                        "--program", str(a.program), "--tag", tag, "--grep", ""], capture_output=True, text=True)
    name = f"{Path(state).name:9}"
    m, t = re.search(r"S2 live (\w+) (\w+) (\w+)", p.stdout), re.search(r"S2 state \w+ \w+ \w+ \w+ ticks (.*)", p.stdout)
    if not m or not t:
        return f"{name} did not finish:\n" + "\n".join(p.stdout.splitlines()[-12:]) + p.stderr[-400:]
    pics, field, n = int(m.group(1), 16), int(m.group(2), 16), len(t.group(1).split())
    log = [struct.unpack_from(">HHhHHHHH", (drive / "S2LIVE.BIN").read_bytes(), 16 * i) for i in range(min(pics, 3000))]
    log = log[SKIP:]
    took = [(y[0] - x[0]) & 0xFFFF for x, y in zip(log, log[1:])]
    ticks = [(y[1] - x[1]) & 0xFFFF for x, y in zip(log, log[1:])]
    sec = sum(took) * field / 38400
    ms = lambda i: sum(x[i] for x in log) / len(log) / 38.4
    row = (f"{name} {len(took) / sec:5.1f} pictures/s, {sum(ticks) / sec:5.1f} ticks/s over {sec:.1f} s; V-blanks a picture "
           + " ".join(f"{k}:{v}" for k, v in sorted(collections.Counter(took).items()))
           + "; ticks a picture " + " ".join(f"{k}:{v}" for k, v in sorted(collections.Counter(ticks).items()))
           + f"\n{'':9} ms a picture: DSP wait {ms(3):.1f}, V-blank wait {ms(4):.1f}, commands {ms(5):.1f} (max {max(x[5] for x in log) / 38.4:.1f}), walk {ms(6):.1f} (max {max(x[6] for x in log) / 38.4:.1f})"
           + f", {ms(7) * 38.4:.0f} words; walks started {min(x[2] for x in log) / 38.4:.1f} to {max(x[2] for x in log) / 38.4:.1f} ms from their V-blank, {sum(x[2] > 77 for x in log)} later than 2 ms")
    if int(m.group(3), 16):
        row += f"\n{'':9} LEFT OUT of some picture: {int(m.group(3), 16)} (s2p_stat.unsupported, src/s2_pic.h)"
    mem, got = Path(f"{state}{n:04d}.mem"), drive / "S2OUT00.BIN"
    if mem.is_file() and got.is_file():
        x, y = mem.read_bytes(), got.read_bytes()
        row += f"\n{'':9} after {n} ticks: " + " ".join(f"{k} {sum(x[o + i] != y[o + i] for i in range(z))}" for k, o, z in AREAS) + " bytes differ"
    ppm, got = Path(f"{state}{n:04d}.ppm"), drive / "S2PX00.BIN"
    if ppm.is_file() and got.is_file():
        row += f", picture: {pixels(ppm, got, a.pictures and Path(a.pictures) / (Path(state).name + 'live.png'))} pixels"
    if a.verbose:
        row += "".join(f"\n{'':9} V-blank {x[0]} tick {x[1]} start {x[2] / 38.4:.1f} dsp {x[3] / 38.4:.1f} vbl {x[4] / 38.4:.1f} cmd {x[5] / 38.4:.1f} walk {x[6] / 38.4:.1f} words {x[7]}" for x in log[:a.verbose])
    return row


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("states", nargs="+")
    ap.add_argument("--program", type=Path, default=ROOT / "build/s2l/AXLX.TOS")
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--timeout", type=float, default=200)
    ap.add_argument("--tag", default="s2l")
    ap.add_argument("--pictures")
    ap.add_argument("--verbose", type=int, default=0, metavar="N", help="list the first N pictures")
    a = ap.parse_args()
    with ThreadPoolExecutor(a.jobs) as ex:
        for r in ex.map(lambda x: run(*x, a), enumerate(a.states)):
            print(r)
    return 0


if __name__ == "__main__":
    sys.exit(main())
