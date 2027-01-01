import subprocess, time, threading, re, json, random, math, sys, os, pathlib

EXE = sys.argv[1] if len(sys.argv) > 1 else str(pathlib.Path(__file__).resolve().parent.parent / "Meter gomoku" / "rapfi-native" / "RapfiEngine-avxvnni.exe")
CWD = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(EXE)

p = subprocess.Popen([EXE, "--meter"], cwd=CWD, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
ev = []
lock = threading.Lock()
def rd():
    for l in p.stdout:
        with lock:
            ev.append((time.time(), l.rstrip("\r\n")))
threading.Thread(target=rd, daemon=True).start()

def send(s):
    p.stdin.write(s if s.endswith("\n") else s + "\n")
    p.stdin.flush()

def wait_pred(pred, timeout=5.0, start_idx=0):
    end = time.time() + timeout
    i = start_idx
    while time.time() < end:
        with lock:
            n = len(ev)
            while i < n:
                t, l = ev[i]; i += 1
                if pred(l): return t, l
        time.sleep(0.003)
    return None, None

def is_bare(l):
    return bool(re.fullmatch(r"\d+,\d+", l))

def check_pv_blocks(lines):
    """Verify WINRATE/EVAL consistency, DEPTH range, BESTLINE non-empty and 0..14 bounds."""
    bad = []
    pv_open = False
    depth = None; evalv = None; wr = None; numpv = None; slot = None
    nblocks = 0
    for l in lines:
        if l.startswith("INFO PV ") and l != "INFO PV DONE":
            pv_open = True; slot = int(l.split()[2]); depth = evalv = wr = numpv = None
        elif l.startswith("INFO NUMPV "):
            numpv = int(l.split()[2])
        elif l.startswith("INFO DEPTH "):
            depth = int(l.split()[2])
        elif l.startswith("INFO EVAL "):
            evalv = l[10:]
        elif l.startswith("INFO WINRATE "):
            wr = float(l.split()[2])
        elif l.startswith("INFO BESTLINE"):
            coords = l[14:].strip().split()
            nblocks += 1
            if not coords: bad.append("empty BESTLINE"); continue
            if not re.fullmatch(r"\d+,\d+", coords[0]): bad.append("bad coord " + coords[0]); continue
            x, y = map(int, coords[0].split(","))
            if not (0 <= x < 15 and 0 <= y < 15): bad.append(f"out of range {x},{y}")
            if depth is None or depth < 1 or depth > 225: bad.append(f"bad depth {depth}")
            if wr is None or not (0.0 <= wr <= 1.0): bad.append(f"bad wr {wr}")
            if evalv is not None and not evalv.startswith(("+M", "-M")) and wr is not None:
                evn = int(evalv)
                if evn > 0 and wr < 0.5: bad.append(f"sign mismatch ev={evn} wr={wr}")
                if evn < 0 and wr > 0.5: bad.append(f"sign mismatch ev={evn} wr={wr}")
            if numpv is None or slot is None or slot >= numpv:
                bad.append(f"slot {slot} >= NUMPV {numpv}")
            pv_open = False
    return bad, nblocks

t0 = time.time()
send("START 15\nINFO RULE 0\nINFO SHOW_DETAIL 2\nINFO METER_PROTO 1\nINFO WEIGHTS nnue\nINFO THREAD_NUM 4\nINFO HASH_SIZE 131072\nABOUT\n")
_, ok = wait_pred(lambda l: l == "OK", 5.0)
_, ab = wait_pred(lambda l: l.startswith("name="), 5.0)
assert ok == "OK" and ab and ab.startswith('name="Rapfi"'), f"boot failed: {ok} {ab}"

rng = random.Random(42)
cycles_ok = 0
total_blocks = 0
all_bad = []
t_sum = []
max_stop_ms = 0

# Pre-generate 40 valid alternating positions via deterministic random placement (f1 black=1, f2 white=2)
for cyc in range(40):
    nstones = 4 + (cyc % 10)  # 4..13 stones
    avail = [(x, y) for y in range(3, 12) for x in range(3, 12)]
    rng.shuffle(avail)
    stones = avail[:nstones]
    # build alternating valid order with first field alternating
    f1 = stones[0::2]; f2 = stones[1::2]
    seq = []
    for i in range(len(f1)):
        seq.append((f1[i][0], f1[i][1], 1))
        if i < len(f2): seq.append((f2[i][0], f2[i][1], 2))
    # ensure balanced |f1-f2|<=1 and alternating valid -> f1 count == f2 or f1 = f2+1
    while len(seq) > 2:
        c1 = sum(1 for s in seq if s[2]==1); c2 = sum(1 for s in seq if s[2]==2)
        if abs(c1-c2) <= 1: break
        seq.pop()
    # trim to valid alternating
    clean = []
    expected = 1 if seq[0][2]==1 else 2
    for s in seq:
        if s[2] == expected:
            clean.append(s); expected = 3 - expected
    # remove last if unbalanced
    while True:
        a = sum(1 for s in clean if s[2]==1); b = sum(1 for s in clean if s[2]==2)
        if a == b or a == b + 1: break
        clean.pop()
    occupied = {(s[0], s[1]) for s in clean}
    inline = " ".join(f"{s[0]},{s[1]},{s[2]}" for s in clean)
    send(f"INFO MAX_DEPTH 0\nINFO MAX_NODE 0\nINFO TIMEOUT_MATCH 0\nINFO TIMEOUT_TURN 0\nYXBOARD {inline} DONE\n")

    # 1) live YXNBEST (pv mode 1..4) for 0.35s -> STOP -> bare move must be an EMPTY square
    mp = 1 + (cyc % 4)
    idx = len(ev)
    ts = time.time()
    send(f"YXNBEST {mp}")
    time.sleep(0.35)
    with lock:
        pre = [l for t, l in ev[idx:] if t - t0 >= 0]
    stop_at = time.time()
    send("STOP")
    _, bm = wait_pred(is_bare, 3.0, idx)
    if bm:
        stop_ms = (wait_pred and 0)  # measured below precisely via line timestamp
    # precise stop latency from line timestamps
    with lock:
        lines_now = [l for _, l in ev[idx:]]
        bare_ts = next((t for t, l in ev[idx:] if is_bare(l)), None)
    stop_ms = (bare_ts - stop_at) * 1000 if bare_ts else 99999
    max_stop_ms = max(max_stop_ms, stop_ms)
    bad, nb = check_pv_blocks(lines_now)
    all_bad.extend(bad)
    total_blocks += nb
    if bm and bm not in occupied and stop_ms < 100 and not bad:
        cycles_ok += 1
    else:
        print(f"cycle {cyc} issue: bm={bm} inOcc={bm in occupied} stopMs={stop_ms:.1f} bad={bad[:2]}", flush=True)

    # 2) timed node-limited or depth-limited YXNBEST self-stop (no STOP sent by us!)
    idx2 = len(ev)
    if cyc % 2 == 0:
        send("INFO MAX_DEPTH 5\nINFO TIMEOUT_TURN 8000\nYXNBEST 1")
    else:
        send("INFO MAX_DEPTH 0\nINFO MAX_NODE 50000\nINFO TIMEOUT_TURN 8000\nYXNBEST 1")
    _, bm2 = wait_pred(is_bare, 8.0, idx2)
    send("INFO MAX_DEPTH 0\nINFO MAX_NODE 0")
    with lock:
        l2 = [l for _, l in ev[idx2:]]
    bad2, nb2 = check_pv_blocks(l2)
    all_bad.extend(bad2)
    total_blocks += nb2
    # BM2 must be legal empty on occupied board
    if not (bm2 and bm2 not in occupied):
        print(f"self-limit cycle {cyc} bad bm2={bm2} occ={bm2 in occupied}", flush=True)

# 3) VCF / classic / rule stress
send("INFO WEIGHTS classic")
_, wc = wait_pred(lambda l: "classic" in l and "Evaluator" in l, 5.0, len(ev)-10)
send("YXBOARD 7,7,1 7,8,2 6,7,1 8,8,2 DONE\n")
send("INFO TIMEOUT_TURN 300\nINFO TIMEOUT_MATCH 5000\n")
send("YXNBEST 1")
_, bm3 = wait_pred(is_bare, 3.0, len(ev)-30)
send("INFO WEIGHTS nnue")
time.sleep(0.4)
send("YXVCF 8\nINFO VCT_TIME 1000\n")
# already set time before? fine

time.sleep(1.5)
send("END")
p.wait(timeout=5)
with lock:
    errs = [l for _, l in p.stdout.readlines()] if False else [l for _, l in ev if l.startswith("ERROR ")]
rep = {
    "engine": EXE, "liveCyclesClean": cycles_ok, "totalCycles": 40, "totalPvBlocksChecked": total_blocks,
    "dataConsistencyViolations": len(all_bad), "sampleViolations": all_bad[:5],
    "maxLiveStopLatencyMs": round(max_stop_ms, 1), "protocolErrors": errs[:5], "protocolErrorCount": len(errs),
    "exitCode": p.returncode, "elapsedS": round(time.time() - t0, 1),
}
txt = json.dumps(rep, indent=2, ensure_ascii=False)
print(txt)
out_f = sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.getcwd(), "stress_data_report.json")
open(out_f, "w", encoding="utf-8").write(txt)
print("saved", out_f)

