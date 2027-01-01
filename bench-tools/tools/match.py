#!/usr/bin/env python3
"""Run colour-swapped matches between two Rapfi-family engines."""
import argparse
import concurrent.futures as cf
import math
import os
import random
import shlex
import sys
import time
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arena import Engine, play_game, elo_from_score

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NATIVE = os.path.join(ROOT, "rapfi-native")
RUN = os.path.join(ROOT, "run")
BUILD = os.path.join(ROOT, "build")


def make_spec(kind, exe, cwd, args):
    return {"exe": exe, "cwd": cwd, "args": args.split() if args else []}


def engine_from_spec(name, spec, extra_args=""):
    args = list(spec["args"])
    if extra_args:
        args += extra_args.split()
    return Engine(name, spec["exe"], spec["cwd"], args)


def default_openings():
    """A compact deterministic opening set (freestyle): centre + varied 2nd/3rd stones."""
    opens = []
    # (move1 black, move2 white, move3 black)
    second = [(7, 8), (8, 8), (8, 7), (6, 8), (7, 9), (6, 6), (8, 6), (5, 7), (9, 7), (7, 5)]
    third = [(8, 8), (6, 8), (8, 6), (6, 6), (7, 8), (8, 7), (6, 7), (7, 6), (9, 8), (5, 8)]
    for i in range(len(second)):
        opens.append([(7, 7), second[i], third[i]])
    return opens


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--a", required=True)
    ap.add_argument("--a-args", default="")
    ap.add_argument("--b", required=True)
    ap.add_argument("--b-args", default="")
    ap.add_argument("--games", type=int, default=40, help="total games (even)")
    ap.add_argument("--a-info", default="", help="semicolon separated extra INFO lines (e.g. 'TUNE lmr 110')")
    ap.add_argument("--b-info", default="")
    ap.add_argument("--a-env", default="", help="semicolon separated KEY=VALUE env vars")
    ap.add_argument("--b-env", default="")
    ap.add_argument("--turn-ms", type=int, default=200)
    ap.add_argument("--workers", type=int, default=3)
    ap.add_argument("--rule", type=int, default=0)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--openings", default="")
    ap.add_argument("--json", default="")
    args = ap.parse_args()

    specs = {}
    for key in ("a", "b"):
        parts = getattr(args, key).split("|")
        name = parts[0]
        exe = parts[1]
        cwd = parts[2] if len(parts) > 2 else os.getcwd()
        extra = parts[3] if len(parts) > 3 else ""
        specs[key] = (name, {"exe": exe, "cwd": cwd, "args": shlex.split(extra) if extra else []})
    a_args = shlex.split(args.a_args) if args.a_args else []
    b_args = shlex.split(args.b_args) if args.b_args else []
    a_info = [x.strip() for x in args.a_info.split(";") if x.strip()]
    b_info = [x.strip() for x in args.b_info.split(";") if x.strip()]
    def parse_env(spec):
        d = {}
        for x in spec.split(";"):
            x = x.strip()
            if "=" in x:
                k, v = x.split("=", 1)
                d[k.strip()] = v.strip()
        return d
    a_env = parse_env(args.a_env)
    b_env = parse_env(args.b_env)

    openings = default_openings()
    if args.openings:
        # custom file with lines "x1,y1 x2,y2 ..."
        openings = []
        for line in open(args.openings):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            moves = []
            for tok in line.split():
                x, y = tok.split(",")
                moves.append((int(x), int(y)))
            openings.append(moves)
    rng = random.Random(args.seed)
    rng.shuffle(openings)

    pairs = max(1, args.games // 2)
    jobs = []
    for i in range(pairs):
        op = openings[i % len(openings)]
        jobs.append((i, op, "a_black"))
        jobs.append((i, op, "a_white"))

    def run(job):
        idx, op, side = job
        a_name, a_spec = specs["a"]
        b_name, b_spec = specs["b"]
        a_args_game = list(a_args)
        b_args_game = list(b_args)
        if side == "a_black":
            black = Engine(a_name, a_spec["exe"], a_spec["cwd"], a_spec["args"] + a_args_game, info=a_info, env=a_env)
            white = Engine(b_name, b_spec["exe"], b_spec["cwd"], b_spec["args"] + b_args_game, info=b_info, env=b_env)
        else:
            black = Engine(b_name, b_spec["exe"], b_spec["cwd"], b_spec["args"] + b_args_game, info=b_info, env=b_env)
            white = Engine(a_name, a_spec["exe"], a_spec["cwd"], a_spec["args"] + a_args_game, info=a_info, env=a_env)
        try:
            res = play_game(black, white, op, args.turn_ms, args.rule)
        except Exception as exc:  # noqa
            return (idx, side, "error", str(exc), op, 0)
        # convert to a perspective
        if res.winner == "black":
            outcome = "a" if side == "a_black" else "b"
        elif res.winner == "white":
            outcome = "a" if side == "a_white" else "b"
        elif res.winner == "draw":
            outcome = "d"
        else:
            outcome = "b" if side == "a_black" else "a"
        return (idx, side, outcome, res.reason, op, len(res.moves))

    t0 = time.time()
    results = []
    with cf.ThreadPoolExecutor(max_workers=args.workers) as ex:
        futs = [ex.submit(run, j) for j in jobs]
        done = 0
        for fut in cf.as_completed(futs):
            r = fut.result()
            results.append(r)
            done += 1
            if done % 10 == 0 or done == len(jobs):
                w = sum(1 for x in results if x[2] == "a")
                d = sum(1 for x in results if x[2] == "d")
                l = sum(1 for x in results if x[2] == "b")
                print(f"  {done}/{len(jobs)}  A:{w} D:{d} B:{l}  ({time.time()-t0:.0f}s)", flush=True)

    w = sum(1 for x in results if x[2] == "a")
    d = sum(1 for x in results if x[2] == "d")
    l = sum(1 for x in results if x[2] == "b")
    err = sum(1 for x in results if x[2] == "error")
    n = w + d + l + err
    pf = (w + 0.5 * d + (err if False else 0)) / n if n else 0.0
    elo, (lo, hi) = elo_from_score(pf, n) if n else (0, (0, 0))
    a_name = specs["a"][0]
    b_name = specs["b"][0]
    reasons = Counter(x[3] for x in results)
    print(f"\n=== {a_name} vs {b_name}: {w}W {d}D {l}L (err {err}) ===")
    print(f"score={pf*100:.2f}%  Elo(A-B)={elo:+.1f}  95%CI=[{lo:+.1f}, {hi:+.1f}]")
    print(f"reasons: {dict(reasons)}  avg_len={sum(x[5] for x in results)/max(1,len(results)):.1f}")
    if err:
        for x in results:
            if x[2] == "error":
                print("  ERR:", x[1], x[3], x[4])
                break
    if args.json:
        import json
        json.dump({"a": a_name, "b": b_name, "w": w, "d": d, "l": l, "err": err,
                   "pf": pf, "elo": elo, "ci": [lo, hi],
                   "reasons": dict(reasons)},
                  open(args.json, "w"), indent=1)


if __name__ == "__main__":
    main()
