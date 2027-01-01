#!/usr/bin/env python3
"""Probe effective time usage, depth and NPS of an engine at a fixed turn time."""
import os
import re
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from arena import Engine, is_move_line  # noqa: E402

ROOT = HERE.parent.parent
DEFAULT_EXE = ROOT / "Meter gomoku" / "rapfi-native" / "RapfiEngine-avxvnni.exe"


def make(exe=None, cwd=None):
    executable = str(exe or DEFAULT_EXE)
    workdir = str(cwd or os.path.dirname(executable))
    return Engine("meter", executable, workdir, ["--meter"])


def probe(e, move_ms, n=3, opening=((7, 7), (8, 8), (6, 8))):
    e.start()
    e.send("START 15")
    assert e.wait_for(lambda l: l == "OK", 15)[0]
    e.send(f"INFO TIMEOUT_TURN {move_ms}")
    e.send("INFO TIMEOUT_MATCH 0")
    e.send("INFO THREAD_NUM 1")
    e.send("INFO RULE 0")
    e.send("INFO HASH_SIZE 65536")
    lines = ["BOARD"]
    color = 1
    for (x, y) in opening:
        lines.append(f"{x},{y},{color}")
        color = 3 - color
    lines.append("DONE")
    e.send("\n".join(lines))
    e.wait_for(is_move_line, 10)
    res = []
    for _ in range(n):
        t0 = time.monotonic()
        e.send("TURN 7,6")
        ok, line = e.wait_for(is_move_line, move_ms / 1000 + 5)
        dt = (time.monotonic() - t0) * 1000
        msg = list(e.log)
        depth = nps = nodes = None
        for l in msg:
            if l.startswith("MESSAGE"):
                m = re.search(r"Depth (\d+)", l)
                if m:
                    depth = int(m.group(1))
            m2 = re.search(r"Speed ([0-9.]+)([KM]?)", l)
            if m2:
                v = float(m2.group(1))
                nps = v * (1000 if m2.group(2) == "K" else 1000000 if m2.group(2) == "M" else 1)
            m3 = re.search(r"Node(s)? ([0-9.]+)([KM]?)", l)
            if m3:
                v = float(m3.group(2))
                nodes = int(v * (1000 if m3.group(3) == "K" else 1000000 if m3.group(3) == "M" else 1))
        res.append((round(dt, 1), depth, nodes, nps, line))
        e.drain(0.05)
    e.close()
    return res


if __name__ == "__main__":
    move_ms = int(sys.argv[1]) if len(sys.argv) > 1 else 100
    exe = sys.argv[2] if len(sys.argv) > 2 else None
    for r in probe(make(exe), move_ms):
        print(f"meter   time={r[0]:6.1f}ms depth={r[1]} nodes={r[2]} nps={r[3]} move={r[4]}")
