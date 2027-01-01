#!/usr/bin/env python3
"""Renju tactical conversion benchmark on Meter's bundled 100 white-to-win puzzle set.

White (to move, side 2, rule=2 Renju) is the engine under test.
Black defense is a fixed independent reference engine (MomokuOrig AVX2VNNI) at a fixed per-move time.
Measures how often each engine actually converts a known forced-win puzzle within 60 plies.
"""
import argparse, json, os, re, sys, time, pathlib
import concurrent.futures as cf

ROOT = str(pathlib.Path(__file__).resolve().parent)  # bench-tools root (contains tools/ and puzzles/)
sys.path.insert(0, os.path.join(ROOT, "tools"))
from arena import Engine, play_game

def parse_stones(s):
    out = []
    for x, y in re.findall(r'([A-O])(\d{1,2})', s):
        out.append((ord(x) - ord('A'), int(y) - 1))
    return out

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--white-exe", required=True)
    ap.add_argument("--white-args", default="--meter")
    ap.add_argument("--white-cwd", default=None)
    ap.add_argument("--turn-ms", type=int, default=1000)
    ap.add_argument("--label", required=True)
    ap.add_argument("--json", required=True)
    ap.add_argument("--workers", type=int, default=6)
    ap.add_argument("--def-ms", type=int, default=500)
    ap.add_argument("--limit", type=int, default=100)
    a = ap.parse_args()

    cwd_w = a.white_cwd or os.path.dirname(os.path.abspath(a.white_exe))
    puzzle_path = os.path.join(ROOT, "puzzles", "white_win100_puzzle.json")
    puzzles = json.load(open(puzzle_path, encoding="utf-8"))["puzzles"][:a.limit]
    openings = [parse_stones(p["stones"]) for p in puzzles]

    DEF_EXE = os.environ.get("REF_DEF_EXE", sys.argv[0])
    if os.environ.get("REF_DEF_EXE") is None: raise SystemExit("Set REF_DEF_EXE to a reference Momoku engine exe for the fixed Black defender")
    DEF_CWD = cwd_w

    def run_one(idx):
        opening = openings[idx]
        w = Engine(a.label, a.white_exe, cwd_w, a.white_args.split(), info=[f"INFO HASH_SIZE 65536"])
        d = Engine("RefDef", DEF_EXE, DEF_CWD, ["--piskvork", "--rule", "renju", "--hash", "64", "--threads", "1"], info=[f"INFO HASH_SIZE 65536"])
        # play_game sets both black & white TIMEOUT_TURN to turn_ms; use custom loop for asymmetric turn_ms
        from arena import five_in_row, is_move_line, parse_move
        board = {}
        history = []
        for e in (d, w):
            e.start()
            e.send("START 15")
            ok, _ = e.wait_for(lambda l: l == "OK", 15.0)
            assert ok, f"{e.name} START failed"
        def setup_info(e, tms):
            e.send(f"INFO TIMEOUT_TURN {tms}")
            e.send("INFO TIMEOUT_MATCH 0")
            e.send("INFO THREAD_NUM 1")
            e.send("INFO RULE 2")
            e.send("INFO HASH_SIZE 65536")
            e.drain(0.02)
        setup_info(d, a.def_ms)
        setup_info(w, a.turn_ms)

        turn = 0
        for (x, y) in opening:
            board[(x, y)] = turn
            history.append((x, y))
            turn ^= 1
        mover = d if turn == 0 else w
        other = w if turn == 0 else d
        lines = ["BOARD"] + [f"{x},{y},{1 if c == turn else 2}" for (x, y), c in board.items()] + ["DONE"]
        mover.send("\n".join(lines))
        lines = ["YXBOARD"] + [f"{x},{y},{1 if c != turn else 2}" for (x, y), c in board.items()] + ["DONE"]
        other.send("\n".join(lines))

        winner, reason = "draw", "maxmoves"
        max_ply = len(history)
        for _ in range(max_ply, 61):
            mover = d if turn == 0 else w
            tms = a.def_ms if turn == 0 else a.turn_ms
            ok, line = mover.wait_for(is_move_line, tms / 1000.0 + 2.5)
            if not ok:
                winner = "white" if turn == 0 else "black"
                reason = "timeout:" + mover.name
                break
            x, y = parse_move(line)
            if not (0 <= x < 15 and 0 <= y < 15) or (x, y) in board:
                winner = "white" if turn == 0 else "black"
                reason = "illegal:" + mover.name
                break
            board[(x, y)] = turn
            history.append((x, y))
            outcome = five_in_row(board, x, y, 15, 2)
            if outcome == "win":
                winner = "black" if turn == 0 else "white"
                reason = "five"
                break
            if outcome == "forbidden":
                winner, reason = "white", "forbidden"
                break
            other = w if turn == 0 else d
            other.send(f"TURN {x},{y}")
            turn ^= 1
        w.close(); d.close()
        return {"idx": idx, "winner": winner, "reason": reason, "plies": len(history)}

    t0 = time.time()
    results = []
    with cf.ThreadPoolExecutor(max_workers=a.workers) as ex:
        futs = [ex.submit(run_one, i) for i in range(len(openings))]
        for n, f in enumerate(cf.as_completed(futs), 1):
            r = f.result()
            results.append(r)
            if n % 20 == 0 or n == len(openings):
                wins = sum(1 for r in results if r["winner"] == "white")
                print(f"[{a.label}] {n}/{len(openings)} whiteWins={wins} elapsed={time.time()-t0:.0f}s", flush=True)

    results.sort(key=lambda r: r["idx"])
    wins = sum(1 for r in results if r["winner"] == "white")
    timeouts = sum(1 for r in results if r["reason"].startswith("timeout"))
    illegals = sum(1 for r in results if r["reason"].startswith("illegal"))
    avg_wply = round(sum(r["plies"] for r in results if r["winner"] == "white") / max(1, wins), 2)
    summary = {"label": a.label, "whiteTurnMs": a.turn_ms, "defTurnMs": a.def_ms, "total": len(results),
               "whiteWins": wins, "conversionPct": round(100.0 * wins / len(results), 2),
               "timeouts": timeouts, "illegals": illegals, "avgPliesWhenWon": avg_wply,
               "elapsedS": round(time.time() - t0, 1), "details": results}
    open(a.json, "w", encoding="utf-8").write(json.dumps(summary, ensure_ascii=False, indent=2))
    print("SUMMARY", json.dumps({k: v for k, v in summary.items() if k != "details"}, ensure_ascii=False), flush=True)

if __name__ == "__main__":
    main()
