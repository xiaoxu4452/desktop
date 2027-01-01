"""A/B runner for GomokuVision --scan-image.

Runs one or two executables over the sample folder and reports, per image, the
stone counts, the move-number sequence quality and the wall time, plus a summary
line so a change can be judged without opening every screenshot.
"""

import glob
import json
import os
import subprocess
import sys
import time

EXTS = (".jpg", ".jpeg", ".png", ".bmp", ".webp")


MODE = os.environ.get("GB_BENCH_MODE", "recognize")


def run(exe, path, timeout=180):
    t0 = time.time()
    cmd = [exe, "--recognize-image", path]
    if MODE == "recognize":
        cmd += ["--algo", "sync"]
    else:
        cmd = [exe, "--scan-image", path]
    try:
        raw = subprocess.run(cmd, capture_output=True,
                             timeout=timeout).stdout.decode("utf-8", "replace")
        j = json.loads(raw[raw.find("{"):]) if "{" in raw else {}
    except Exception as e:  # noqa: BLE001
        j = {"ok": False, "err": str(e)[:60]}
    return j, time.time() - t0


def seq_quality(moves):
    nums = [m.get("n", 0) for m in moves]
    got = [n for n in nums if isinstance(n, int) and n > 0]
    n = len(moves)
    if n == 0:
        return dict(n=0, got=0, uniq=0, contiguous=False)
    return dict(n=n, got=len(got), uniq=len(set(got)),
                contiguous=(len(got) == n and sorted(got) == list(range(1, n + 1))))


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "samples")
    exe = sys.argv[2] if len(sys.argv) > 2 else "build/GomokuVision.exe"
    out = sys.argv[3] if len(sys.argv) > 3 else ""
    files = sorted(p for p in glob.glob(os.path.join(src, "*"))
                   if os.path.splitext(p)[1].lower() in EXTS)
    rows = []
    for p in files:
        j, dt = run(exe, p)
        q = seq_quality(j.get("moves") or [])
        d = j.get("diag") or {}
        rows.append(dict(
            file=os.path.basename(p), ok=bool(j.get("ok")),
            black=len(j.get("black") or []), white=len(j.get("white") or []),
            n=q["n"], nums=q["got"], uniq=q["uniq"], contiguous=q["contiguous"],
            reader=d.get("reader"), cnn_refined=d.get("cnn_refined"),
            ms=int(dt * 1000)))
        print("%-42s B%-3d W%-3d N%-3d num%-3d %s %5dms %s" % (
            rows[-1]["file"][:40], rows[-1]["black"], rows[-1]["white"], rows[-1]["n"],
            rows[-1]["nums"], "SEQ" if rows[-1]["contiguous"] else "   ",
            rows[-1]["ms"], rows[-1]["reader"] or ""), flush=True)

    nseq = sum(1 for r in rows if r["contiguous"])
    nany = sum(1 for r in rows if r["nums"] > 0)
    nstones = sum(1 for r in rows if r["black"] + r["white"] > 0)
    tot_b = sum(r["black"] for r in rows)
    tot_w = sum(r["white"] for r in rows)
    tot_ms = sum(r["ms"] for r in rows)
    print("\nimages=%d ok=%d withStones=%d seqComplete=%d(%.0f%%) anyNumber=%d "
          "black=%d white=%d avgMs=%d" % (
              len(rows), sum(1 for r in rows if r["ok"]), nstones, nseq,
              100.0 * nseq / max(1, len(rows)), nany, tot_b, tot_w,
              tot_ms // max(1, len(rows))))
    if out:
        json.dump(rows, open(out, "w", encoding="utf-8"), ensure_ascii=False, indent=1)
        print("wrote", out)


if __name__ == "__main__":
    main()
