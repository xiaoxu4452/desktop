#!/usr/bin/env python3
"""Paired colour-swapped Piskvork clock matches (Gomocup TIMEOUT_MATCH + TIME_LEFT).

Clocks are tracked from local wall time per move; negative remaining time is a
time-forfeit loss. Incremental TURN protocol mirrors arena.play_game exactly,
with INFO TIME_LEFT sent immediately before each TURN/BOARD trigger.
"""
import argparse
import concurrent.futures as cf
import json
import math
import os
import random
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arena import Engine, five_in_row, is_move_line, parse_move


def load_openings(path):
    if path.endswith(".json"):
        d = json.load(open(path, encoding="utf-8"))
        items = d["openings"] if isinstance(d, dict) else d
        return [[tuple(map(int, m.split(","))) for m in it["moves"]] for it in items]
    out = []
    for line in open(path, encoding="utf-8"):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        out.append([tuple(map(int, t.split(","))) for t in line.split()])
    return out


def play_clock_game(black, white, opening, base_ms, inc_ms, size=15, move_cap=200):
    board = {}
    history = []
    clock = {"black": float(base_ms), "white": float(base_ms)}
    for e in (black, white):
        e.start()
        e.send(f"START {size}")
        ok, _ = e.wait_for(lambda l: l == "OK", 15.0)
        if not ok:
            raise RuntimeError(f"{e.name} failed START")
        e.send("INFO TIMEOUT_TURN 0")
        e.send(f"INFO TIMEOUT_MATCH {int(base_ms)}")
        e.send(f"INFO TIME_INCREMENT {int(inc_ms)}")
        e.send("INFO THREAD_NUM 1")
        e.send("INFO RULE 0")
        e.send("INFO HASH_SIZE 65536")
        for extra in getattr(e, "info", ()):
            e.send(extra)
        e.drain(0.03)

    turn = 0
    for (x, y) in opening:
        if (x, y) in board:
            raise ValueError("bad opening")
        board[(x, y)] = turn
        history.append((x, y))
        turn ^= 1

    if not opening:
        black.send("INFO TIME_LEFT " + str(int(clock["black"])))
        black.send("BEGIN")
    else:
        mover = black if turn == 0 else white
        other = white if turn == 0 else black
        mover_side = "black" if turn == 0 else "white"
        mover.send("INFO TIME_LEFT " + str(int(clock[mover_side])))
        lines = ["BOARD"]
        for (x, y), color in board.items():
            lines.append(f"{x},{y},{1 if color == turn else 2}")
        lines.append("DONE")
        mover.send("\n".join(lines))
        other_lines = ["YXBOARD"]
        for (x, y), color in board.items():
            other_lines.append(f"{x},{y},{1 if color != turn else 2}")
        other_lines.append("DONE")
        other.send("\n".join(other_lines))

    winner = "draw"
    reason = "cap"
    times = {"black": [], "white": []}

    for _ in range(move_cap - len(history)):
        side_name = "black" if turn == 0 else "white"
        mover = black if turn == 0 else white
        # mover's search was already triggered by BEGIN / BOARD / previous TURN.
        # Bound wall wait generously so a true forfeit is detected by clock<0 rather than hang.
        max_wait_s = max(30.0, (clock[side_name] / 1000.0) * 3.0 + 20.0)
        t0 = time.monotonic()
        ok, line = mover.wait_for(is_move_line, max_wait_s)
        dt_ms = (time.monotonic() - t0) * 1000.0
        times[side_name].append(dt_ms)
        if not ok:
            winner = "white" if turn == 0 else "black"
            reason = ("timeout" if mover.proc.poll() is None else "crash") + ":" + mover.name
            break
        clock[side_name] -= dt_ms
        if clock[side_name] < 0:
            winner = "white" if turn == 0 else "black"
            reason = "time_forfeit:" + mover.name
            break
        clock[side_name] += inc_ms

        x, y = parse_move(line)
        if not (0 <= x < size and 0 <= y < size) or (x, y) in board:
            winner = "white" if turn == 0 else "black"
            reason = "illegal:" + mover.name
            break
        board[(x, y)] = turn
        history.append((x, y))
        outcome = five_in_row(board, x, y, size, 0)
        if outcome == "win":
            winner = "black" if turn == 0 else "white"
            reason = "five"
            break
        if len(board) >= size * size:
            winner = "draw"
            reason = "full"
            break
        opponent = white if turn == 0 else black
        nxt_turn = 1 - turn
        nxt_side = "black" if nxt_turn == 0 else "white"
        opponent.send("INFO TIME_LEFT " + str(int(clock[nxt_side])))
        opponent.send(f"TURN {x},{y}")
        turn = nxt_turn

    for e in (black, white):
        e.close()
    avg_t = {k: (sum(v) / len(v) if v else 0.0) for k, v in times.items()}
    return winner, reason, len(history), clock, avg_t


def elo_from_score(p):
    p = min(max(p, 1e-6), 1 - 1e-6)
    return -400.0 * math.log10(1.0 / p - 1.0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--a", required=True, help="name|exe|cwd|extra_args")
    ap.add_argument("--b", required=True)
    ap.add_argument("--base-ms", type=int, default=180000)
    ap.add_argument("--inc-ms", type=int, default=0)
    ap.add_argument("--pairs", type=int, default=16)
    ap.add_argument("--workers", type=int, default=3)
    ap.add_argument("--openings", default="")
    ap.add_argument("--seed", type=int, default=12345)
    ap.add_argument("--threads", type=int, default=1)
    ap.add_argument("--hash-kb", type=int, default=65536)
    ap.add_argument("--a-info", default="")
    ap.add_argument("--b-info", default="")
    ap.add_argument("--json", default="")
    args = ap.parse_args()

    def spec(s):
        parts = s.split("|")
        return parts[0], parts[1], parts[2], parts[3] if len(parts) > 3 else ""

    an, ae, ac, aext = spec(args.a)
    bn, be, bc, bext = spec(args.b)

    def info_list(extra):
        base = [f"THREAD_NUM {args.threads}", f"HASH_SIZE {args.hash_kb}"]
        return base + [x.strip() for x in extra.split(";") if x.strip()]

    a_info = info_list(args.a_info)
    b_info = info_list(args.b_info)
    a_extra_args = aext.split()
    b_extra_args = bext.split()

    openings = load_openings(args.openings) if args.openings else [[(7, 7), (8, 8), (6, 7)]]
    rng = random.Random(args.seed)
    idxs = list(range(len(openings)))
    rng.shuffle(idxs)
    chosen = [openings[idxs[i % len(openings)]] for i in range(args.pairs)]

    jobs = []
    for i, op in enumerate(chosen):
        jobs.append((i, op, True))
        jobs.append((i, op, False))

    def run_job(j):
        pair_idx, op, a_black = j
        if a_black:
            b1 = Engine(an, ae, ac, a_extra_args, info=a_info)
            w1 = Engine(bn, be, bc, b_extra_args, info=b_info)
        else:
            b1 = Engine(bn, be, bc, b_extra_args, info=b_info)
            w1 = Engine(an, ae, ac, a_extra_args, info=a_info)
        winner, reason, plies, clk, avg_t = play_clock_game(b1, w1, op, args.base_ms, args.inc_ms)
        if winner == "draw":
            score_a = 0.5
        elif (winner == "black" and a_black) or (winner == "white" and not a_black):
            score_a = 1.0
        else:
            score_a = 0.0
        return {"pair": pair_idx, "a_black": a_black, "score_a": score_a, "winner": winner,
                "reason": reason, "plies": plies, "avg_ms_a": avg_t["black" if a_black else "white"],
                "avg_ms_b": avg_t["white" if a_black else "black"]}

    t_start = time.time()
    results = []
    with cf.ThreadPoolExecutor(max_workers=args.workers) as ex:
        futs = [ex.submit(run_job, j) for j in jobs]
        for f in cf.as_completed(futs):
            r = f.result()
            results.append(r)
            done = len(results)
            if done % max(1, args.workers) == 0 or done == len(jobs):
                sa = sum(x["score_a"] for x in results)
                n = len(results)
                print(f"  {done}/{len(jobs)} A_score={sa:.1f} ({sa/n*100:.1f}%) elapsed={time.time()-t_start:.0f}s", flush=True)

    results.sort(key=lambda r: (r["pair"], not r["a_black"]))
    w = sum(1 for r in results if r["score_a"] == 1.0)
    d = sum(1 for r in results if r["score_a"] == 0.5)
    l = sum(1 for r in results if r["score_a"] == 0.0)
    pent = [0, 0, 0, 0, 0]
    for i in range(0, len(results) - 1, 2):
        s = results[i]["score_a"] + results[i + 1]["score_a"]
        pent[int(round(s * 2))] += 1
    mean = sum(r["score_a"] for r in results) / len(results)
    npairs = max(1, sum(pent))
    pm = sum(k * v for k, v in enumerate(pent)) / npairs
    pvar = sum(v * (k - pm) ** 2 for k, v in enumerate(pent)) / max(1, npairs - 1)
    se = math.sqrt(pvar / 4.0 / npairs) if npairs > 1 else 0.05
    lo = elo_from_score(max(1e-6, mean - 1.96 * se))
    hi = elo_from_score(min(1 - 1e-6, mean + 1.96 * se))
    elo = elo_from_score(mean)
    forfeits = sum(1 for r in results if "forfeit" in r["reason"] or r["reason"].startswith("timeout"))
    summary = {
        "games": len(results), "a_wins": w, "draws": d, "a_losses": l,
        "score_pct": round(mean * 100, 2), "elo": round(elo, 2), "elo_ci95": [round(lo, 1), round(hi, 1)],
        "pentanomial": pent, "forfeit_or_timeout_games": forfeits,
        "avg_ms_a": round(sum(r["avg_ms_a"] for r in results) / len(results), 1),
        "avg_ms_b": round(sum(r["avg_ms_b"] for r in results) / len(results), 1),
        "wall_s": round(time.time() - t_start, 1), "results": results,
    }
    print(f"=== {an} vs {bn} @ {args.base_ms/1000:.0f}+{args.inc_ms/1000:.2f} T{args.threads} ===")
    print(f"A W/D/L = {w}/{d}/{l}  score={summary['score_pct']}%  Elo(A-B)={elo:+.1f} CI=[{lo:+.1f},{hi:+.1f}]")
    print(f"pentanomial={pent} forfeits/timeouts={forfeits} avg_ms A={summary['avg_ms_a']} B={summary['avg_ms_b']}")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(summary, f, indent=2)


if __name__ == "__main__":
    main()
