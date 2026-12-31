#!/usr/bin/env python3
"""Run build/smkx/SMKX.TOS in F030Arcade's patched Hatari and print its log.

The runtime reports over NatFeats (NF_STDERR). It quits by itself after the
frame limit it was built with, or at the first trap; this script then stops
Hatari. Use only the patched Hatari named in AGENTS.md.
"""

from __future__ import annotations

import argparse
import stat
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HATARI = ROOT.parents[2] / "F030Arcade/third_party/hatari/build/src/hatari"
TOS = ROOT.parents[2] / "F030Arcade/third_party/tos/tos404.img"
PROGRAM = ROOT / "build/smkx/SMKX.TOS"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--timeout", type=float, default=300.0)
    ap.add_argument("--final", action="append", default=[],
                    help="a debugger command sent after the program ends, before quit "
                         "(e.g. 'dspprofile cycles 40'); repeatable")
    ap.add_argument("--screenshot", type=Path)
    ap.add_argument("--fast", action="store_true", help="--fast-forward on")
    ap.add_argument("--program", type=Path, default=PROGRAM)
    ap.add_argument("--tag", default="hatari", help="prefix of the log, trace and FIFO files")
    ap.add_argument("--monitor", choices=("rgb", "vga"), default="rgb")
    ap.add_argument("--parse", type=Path, help="Hatari debugger commands to run at start")
    ap.add_argument("--grep", default="SMKX", help="print log lines containing this")
    ap.add_argument("--until", help="stop waiting once the log contains this text (a SMKX_HOLD=1 build prints "
                                    "'holding'; the screenshot is taken then)")
    args = ap.parse_args()
    if not HATARI.is_file():
        raise SystemExit(f"patched F030Arcade Hatari missing: {HATARI}")
    out = ROOT / "build/smkx"
    fifo = out / f"{args.tag}.fifo"
    trace = out / f"{args.tag}-trace.log"
    log = out / f"{args.tag}-stderr.log"
    if fifo.exists():
        if not stat.S_ISFIFO(fifo.stat().st_mode):
            raise SystemExit(f"refusing to replace non-FIFO {fifo}")
        fifo.unlink()
    for f in (trace, log):
        if f.exists():
            f.unlink()
    command = [
        str(HATARI), "--machine", "falcon", "--dsp", "emu", "--memsize", "14",
        "--ttram", "0", "--tos", str(TOS), "--fast-boot", "true",
        "--cpu-exact", "true", "--compatible", "true", "--patch-tos", "true",
        "--monitor", args.monitor, "--sound", "off", "--natfeats", "true",
        "--confirm-quit", "off", "--alert-level", "fatal",
        "--fast-forward", "true" if args.fast else "false",
        "--trace", "event", "--trace-file", str(trace), "--cmd-fifo", str(fifo),
        "--screenshot-dir", str(out),
    ]
    if args.parse:
        command += ["--parse", str(args.parse.resolve())]
    command.append(str(args.program))
    with log.open("w") as err:
        proc = subprocess.Popen(command, cwd=ROOT, stdout=err, stderr=subprocess.STDOUT)
    started = time.monotonic()
    status = 1
    try:
        while time.monotonic() - started < args.timeout:
            text = trace.read_text(errors="replace") if trace.exists() else ""
            if "Program termination" in text or proc.poll() is not None:
                status = 0
                break
            if args.until and log.exists() and args.until in log.read_text(errors="replace"):
                time.sleep(2.0)                 # the last VBL loads the colours
                status = 0
                break
            time.sleep(0.5)
        else:
            print(f"timeout after {args.timeout:.0f}s", file=sys.stderr)
        if args.screenshot and proc.poll() is None:
            with fifo.open("w") as f:
                f.write(f"hatari-debug screenshot {args.screenshot}\n")
            time.sleep(1.0)
        for cmd in args.final:
            if proc.poll() is None and fifo.exists():
                with fifo.open("w") as f:
                    f.write(f"hatari-debug {cmd}\n")
                time.sleep(2.0)
        if proc.poll() is None and fifo.exists():
            with fifo.open("w") as f:
                f.write("hatari-debug quit\n")
            proc.wait(timeout=10)
    finally:
        if proc.poll() is None:
            proc.kill()
    lines = [l for l in log.read_text(errors="replace").splitlines() if args.grep in l]
    print("\n".join(lines))
    return status


if __name__ == "__main__":
    sys.exit(main())
