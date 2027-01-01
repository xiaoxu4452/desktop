#!/usr/bin/env python3
"""Minimal Gomocup/Piskvork arena for Rapfi-family engines.

Plays colour-swapped pairs from a small set of fixed openings, enforces the
engine's turn timeout, and reports W/D/L + Elo with a 95% confidence interval.
"""
import math
import os
import queue
import subprocess
import sys
import threading
import time
from dataclasses import dataclass, field


class Engine:
    def __init__(self, name, exe, cwd, args=(), env=None, info=()):
        self.name = name
        self.info = list(info)
        self.exe = exe
        self.cwd = cwd
        self.args = list(args)
        self.env = env
        self.proc = None
        self.q = None
        self.log = []
        self._reader = None

    def start(self):
        full_env = os.environ.copy()
        if self.env:
            full_env.update(self.env)
        self.proc = subprocess.Popen(
            [self.exe] + self.args,
            cwd=self.cwd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
            env=full_env,
        )
        self.q = queue.Queue()
        self.log = []

        def _read():
            try:
                for raw in self.proc.stdout:
                    line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
                    self.log.append(line)
                    self.q.put(line)
            except Exception:
                pass
            self.q.put(None)

        self._reader = threading.Thread(target=_read, daemon=True)
        self._reader.start()

    def send(self, line):
        self.proc.stdin.write((line + "\n").encode("utf-8"))
        self.proc.stdin.flush()

    def wait_for(self, predicate, timeout):
        """Read lines until predicate(line) is true. Returns (ok, response_line)."""
        deadline = time.monotonic() + timeout
        while True:
            remain = deadline - time.monotonic()
            if remain <= 0:
                return False, None
            try:
                line = self.q.get(timeout=remain)
            except queue.Empty:
                return False, None
            if line is None:
                return False, None
            if predicate(line):
                return True, line

    def drain(self, seconds=0.0):
        end = time.monotonic() + seconds
        while True:
            remain = end - time.monotonic()
            if remain <= 0:
                break
            try:
                line = self.q.get(timeout=remain)
            except queue.Empty:
                break
            if line is None:
                break

    def close(self):
        if self.proc is None:
            return
        try:
            self.send("END")
        except Exception:
            pass
        try:
            self.proc.wait(timeout=0.5)
        except Exception:
            try:
                self.proc.kill()
            except Exception:
                pass
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        self.proc = None


def is_move_line(line):
    if not line or "," not in line:
        return False
    parts = line.split(",")
    if len(parts) != 2:
        return False
    return parts[0].strip().isdigit() and parts[1].strip().isdigit()


def parse_move(line):
    a, b = line.split(",")
    return int(a), int(b)


@dataclass
class GameResult:
    black: str
    white: str
    opening: tuple
    winner: str  # "black", "white", "draw", or "none"
    reason: str
    moves: list = field(default_factory=list)


def five_in_row(board, x, y, size, rule=0):
    """Rule-aware line check for the stone just played at (x, y).

    0 = freestyle (five or more wins), 1 = standard (exactly five wins; overline is not a win),
    2 = renju (black wins with exactly five, overline is forbidden -> opponent wins; white wins
    with five or more). Double-three / double-four forbidden points are not arbitrated here
    (engines do not play them); the return value is 'win', 'forbidden' or None.
    """
    color = board[(x, y)]
    best = 0
    for dx, dy in ((1, 0), (0, 1), (1, 1), (1, -1)):
        cnt = 1
        for s in (1, -1):
            nx, ny = x + s * dx, y + s * dy
            while 0 <= nx < size and 0 <= ny < size and board.get((nx, ny)) == color:
                cnt += 1
                nx += s * dx
                ny += s * dy
        best = max(best, cnt)
    if rule == 0:
        return "win" if best >= 5 else None
    if rule == 1:
        return "win" if best == 5 else None
    # renju: color 0 = black
    if color == 0:
        if best == 5:
            return "win"
        if best > 5:
            return "forbidden"
        return None
    return "win" if best >= 5 else None


def play_game(black: Engine, white: Engine, opening, turn_ms, rule=0, size=15, move_cap=400):
    """Play one game with given engines. opening = list of (x,y) moves (player 0 = black starts)."""
    board = {}
    history = []
    # Reset engines
    for e in (black, white):
        e.start()
        e.send(f"START {size}")
        ok, _ = e.wait_for(lambda l: l == "OK", 15.0)
        if not ok:
            raise RuntimeError(f"engine {e.name} failed START")
        e.send(f"INFO TIMEOUT_TURN {turn_ms}")
        e.send(f"INFO TIMEOUT_MATCH 0")
        e.send(f"INFO THREAD_NUM 1")
        e.send(f"INFO RULE {rule}")
        e.send("INFO HASH_SIZE 65536")
        for extra in getattr(e, "info", ()):
            e.send(extra)
        e.drain(0.02)

    # Position the engines:
    #  - the side to move gets BOARD (full position, its own stones = 1) and starts thinking;
    #  - the other engine gets YXBOARD (same position from its perspective, no search) so its
    #    internal board is in sync when the reply arrives via TURN.
    turn = 0  # 0 = black to move, 1 = white
    for (x, y) in opening:
        if not (0 <= x < size and 0 <= y < size) or (x, y) in board:
            raise ValueError("bad opening")
        board[(x, y)] = turn
        history.append((x, y))
        turn ^= 1

    if not opening:
        black.send("BEGIN")
    else:
        mover = black if turn == 0 else white
        other = white if turn == 0 else black
        lines = ["BOARD"]
        for (x, y), color in board.items():
            lines.append(f"{x},{y},{1 if color == turn else 2}")
        lines.append("DONE")
        mover.send("\n".join(lines))
        lines = ["YXBOARD"]
        for (x, y), color in board.items():
            lines.append(f"{x},{y},{1 if color != turn else 2}")
        lines.append("DONE")
        other.send("\n".join(lines))


    winner = "none"
    reason = "maxmoves"
    deadline_per_move = turn_ms / 1000.0 + 2.5

    for ply in range(len(history), move_cap):
        mover = black if turn == 0 else white
        t0 = time.monotonic()
        ok, line = mover.wait_for(is_move_line, deadline_per_move)
        elapsed = time.monotonic() - t0
        if not ok:
            # timeout or crash
            winner = "white" if turn == 0 else "black"
            reason = ("timeout:" if mover.proc.poll() is None else "crash:") + mover.name
            break
        x, y = parse_move(line)
        if not (0 <= x < size and 0 <= y < size) or (x, y) in board:
            # illegal move (occupied or out of board)
            winner = "white" if turn == 0 else "black"
            reason = "illegal:" + mover.name
            break
        if elapsed > turn_ms / 1000.0 + 1.5:
            # hard overstep (still accept move but flag)
            pass
        board[(x, y)] = turn
        history.append((x, y))
        outcome = five_in_row(board, x, y, size, rule)
        if outcome == "win":
            winner = "black" if turn == 0 else "white"
            reason = "five"
            break
        if outcome == "forbidden":
            # black overline in renju: illegal -> white wins
            winner = "white"
            reason = "forbidden:" + black.name
            break
        if len(board) >= size * size:
            winner = "draw"
            reason = "full"
            break
        opponent = white if turn == 0 else black
        opponent.send(f"TURN {x},{y}")
        turn ^= 1

    for e in (black, white):
        e.close()
    return GameResult(black.name, white.name, tuple(opening), winner, reason, history)


def elo_from_score(p, n):
    """Return elo diff and 95% CI from score p with n games (simple logistic)."""
    if n <= 0:
        return 0.0, (0.0, 0.0)
    if p <= 0:
        return -800.0, (-800.0, -400.0 / math.log10(1.0 - 0.5 / n) * -1 if False else -200.0)
    if p >= 1:
        return 800.0, (200.0, 800.0)
    elo = -400.0 * math.log10(1.0 / p - 1.0)
    se = math.sqrt(p * (1.0 - p) / n)
    lo = max(1e-6, p - 1.96 * se)
    hi = min(1 - 1e-6, p + 1.96 * se)
    elo_lo = -400.0 * math.log10(1.0 / hi - 1.0)
    elo_hi = -400.0 * math.log10(1.0 / lo - 1.0)
    return elo, (elo_lo, elo_hi)


if __name__ == "__main__":
    print("library module; import from driver script")
