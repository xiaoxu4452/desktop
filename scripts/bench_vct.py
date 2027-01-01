#!/usr/bin/env python3
"""VCF / VCT puzzle benchmark for the fused Meter engine (Momoku search + vct::Solver).

The two bundled puzzle sets in bench-tools/puzzles are Renju puzzle collections
("white to move"): the bundled VCF puzzle set (548 VCF positions) and the VCT subset
of the bundled 100 white-to-win puzzle set (47 VCT positions). The threat-space solver deliberately models
Freestyle (no forbidden moves) and whatever it proves is a real forced win under
Freestyle; running it on these Renju puzzles with RULE 0 is a sound strength probe
(attacker = white never has forbidden moves in Renju).

Usage:
  python scripts/bench_vct.py --kind vct
  python scripts/bench_vct.py --kind vcf --limit 60 --depth 20 --time 4000 --nodes 12000000
  python scripts/bench_vct.py --kind both --limit 0 --json
"""
import argparse
import json
import os
import queue
import re
import subprocess
import sys
import threading
import time


class Engine:
    def __init__(self, exe, cwd):
        self.p = subprocess.Popen(
            [exe, "--meter"], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace", bufsize=1)
        self.q = queue.Queue()
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        for line in self.p.stdout:
            self.q.put(line.rstrip("\r\n"))

    def send(self, text):
        self.p.stdin.write(text if text.endswith("\n") else text + "\n")
        self.p.stdin.flush()

    def wait_for(self, pred, timeout):
        end = time.time() + timeout
        while time.time() < end:
            try:
                line = self.q.get(timeout=max(0.01, end - time.time()))
            except queue.Empty:
                break
            if pred(line):
                return line
        return None

    def drain(self):
        while True:
            try:
                self.q.get_nowait()
            except queue.Empty:
                return

    def close(self):
        try:
            self.send("END")
            self.p.wait(timeout=4)
        except Exception:
            self.p.kill()


STONE_RE = re.compile(r"([A-O])(\d{1,2})")


def parse_stones(s):
    out = []
    for m in STONE_RE.finditer(s):
        x = ord(m.group(1)) - ord("A")
        y = int(m.group(2)) - 1
        if 0 <= x < 15 and 0 <= y < 15:
            out.append((x, y))
    return out


def load_puzzles(path, kind):
    data = json.load(open(path, encoding="utf-8"))
    items = []
    for p in data.get("puzzles", []):
        tag = ""
        for k, v in p.items():
            if k.startswith("//") and ("VCT" in str(v) or "VCF" in str(v)):
                tag = str(v)
        if kind == "vct" and "VCT" not in tag:
            continue
        if kind == "vcf" and "VCF" not in tag:
            continue
        stones = parse_stones(p.get("stones", ""))
        if len(stones) < 4:
            continue
        items.append((p.get("side", 2), stones, tag))
    return items


def board_line(stones):
    toks = []
    for i, (x, y) in enumerate(stones):
        c = 1 if (i % 2 == 0) else 2
        toks.append(f"{x},{y},{c}")
    return "YXBOARD " + " ".join(toks) + " DONE\n"


def run_kind(eng, puzzles, kind, args):
    solved = 0
    aborted = 0
    total_ms = 0.0
    rows = []
    cmd_word = "YXVCF" if kind == "vcf" else "YXVCT"
    for idx, (side, stones, tag) in enumerate(puzzles):
        eng.drain()
        eng.send("INFO RULE 0\n" + board_line(stones))
        eng.send(f"INFO VCT_ATTACKER {2 if side == 2 else 1}\n"
                 f"INFO VCT_TIME {args.time}\nINFO VCT_RECON_NODES {args.nodes}\n")
        t0 = time.time()
        eng.send(f"{cmd_word} {args.depth}\n")
        line = eng.wait_for(lambda l: l.startswith("YXVCTLINE") or l.startswith("YXVCTNONE"),
                            args.time / 1000.0 + args.grace)
        ms = (time.time() - t0) * 1000.0
        ok = bool(line and line.startswith("YXVCTLINE"))
        is_abort = bool(line and line.startswith("YXVCTNONE") and line.split()[-1] == "1")
        if ok:
            solved += 1
            total_ms += ms
        if is_abort:
            aborted += 1
        rows.append({"i": idx + 1, "ok": ok, "aborted": is_abort, "ms": round(ms), "tag": tag,
                     "line": (line or "TIMEOUT")[:80]})
        if not args.quiet and (idx + 1) % 10 == 0:
            print(f"  [{kind}] {idx + 1}/{len(puzzles)} solved={solved} aborted={aborted}", flush=True)
    return {"kind": kind, "total": len(puzzles), "solved": solved, "aborted": aborted,
            "rate": round(100.0 * solved / max(1, len(puzzles)), 1),
            "avg_ms": round(total_ms / max(1, solved), 1), "rows": rows}


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.abspath(os.path.join(here, ".."))
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(root, "Meter gomoku", "rapfi-native", "RapfiEngine-avx2.exe"))
    ap.add_argument("--kind", choices=["vcf", "vct", "both"], default="both")
    ap.add_argument("--limit", type=int, default=0, help="max puzzles per kind (0 = all)")
    ap.add_argument("--depth", type=int, default=20)
    ap.add_argument("--time", type=int, default=4000, help="INFO VCT_TIME ms budget")
    ap.add_argument("--nodes", type=int, default=12000000)
    ap.add_argument("--grace", type=float, default=2.0, help="extra seconds to read the reply")
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--json", action="store_true", help="also print full per-puzzle rows")
    args = ap.parse_args()

    exe = os.path.abspath(args.exe)
    cwd = os.path.dirname(exe)
    eng = Engine(exe, cwd)
    eng.send("START 15\nINFO RULE 0\nINFO SHOW_DETAIL 0\nINFO METER_PROTO 1\nINFO THREAD_NUM 4\n")
    eng.wait_for(lambda l: l.strip() == "OK", 8.0)

    vcf_path = os.path.join(root, "bench-tools", "puzzles", "white_vcf_puzzle.json")
    vct_path = os.path.join(root, "bench-tools", "puzzles", "white_win100_puzzle.json")
    reports = []
    kinds = ["vcf", "vct"] if args.kind == "both" else [args.kind]
    for kind in kinds:
        puzzles = load_puzzles(vcf_path if kind == "vcf" else vct_path, kind)
        if args.limit > 0:
            puzzles = puzzles[: args.limit]
        if not puzzles:
            print(f"[{kind}] no puzzles found")
            continue
        if not args.quiet:
            print(f"[{kind}] {len(puzzles)} puzzles depth={args.depth} time={args.time}ms nodes={args.nodes}")
        reports.append(run_kind(eng, puzzles, kind, args))
    eng.close()

    print("== summary ==")
    for r in reports:
        print(f"{r['kind'].upper()}: solved {r['solved']}/{r['total']} ({r['rate']}%) "
              f"avg {r['avg_ms']}ms aborted {r['aborted']}")
    if args.json:
        print(json.dumps(reports, ensure_ascii=False, indent=1))


if __name__ == "__main__":
    main()
