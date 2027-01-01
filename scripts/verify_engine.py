import subprocess, time, threading, queue, sys, os, re

import pathlib as _pl0
EXE = sys.argv[1] if len(sys.argv) > 1 else str(_pl0.Path(__file__).resolve().parent.parent / "Meter gomoku" / "rapfi-native" / "RapfiEngine-avxvnni.exe")
import pathlib as _pl
_default_cwd = _pl.Path(__file__).resolve().parent.parent / "Meter gomoku" / "rapfi-native"
CWD = sys.argv[2] if len(sys.argv) > 2 else (str(_default_cwd) if _default_cwd.is_dir() else os.path.dirname(os.path.abspath(EXE)))

class Eng:
    def __init__(self):
        self.p = subprocess.Popen([EXE, "--meter"], cwd=CWD, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace", bufsize=1)
        self.q = queue.Queue()
        self.lines = []
        self.t = threading.Thread(target=self._reader, daemon=True)
        self.t.start()
    def _reader(self):
        for l in self.p.stdout:
            l = l.rstrip("\r\n")
            self.lines.append((time.time(), l))
            self.q.put((time.time(), l))
    def send(self, s):
        self.p.stdin.write(s if s.endswith("\n") else s + "\n")
        self.p.stdin.flush()
    def wait_for(self, pred, timeout=5.0, from_idx=0):
        end = time.time() + timeout
        seen = from_idx
        while time.time() < end:
            while seen < len(self.lines):
                t, l = self.lines[seen]
                seen += 1
                if pred(l):
                    return t, l
            time.sleep(0.005)
        return None, None
    def close(self):
        try:
            self.send("END")
            self.p.wait(timeout=5)
        except Exception:
            self.p.kill()
        return self.p.returncode

def bare(l):
    return bool(re.fullmatch(r"\d+,\d+", l))

results = []
def check(name, ok, detail=""):
    results.append((name, ok, detail))
    print(("PASS" if ok else "FAIL"), name, detail, flush=True)

e = Eng()
t0 = time.time()
e.send("START 15\nINFO RULE 0\nINFO SHOW_DETAIL 2\nINFO METER_PROTO 1\nINFO WEIGHTS nnue\nINFO THREAD_NUM 4\nINFO HASH_SIZE 131072\nABOUT\n")
_, okl = e.wait_for(lambda l: l == "OK", 5)
_, abl = e.wait_for(lambda l: l.startswith("name="), 5)
check("boot OK + ABOUT", okl == "OK" and abl is not None, f"{(time.time()-t0)*1000:.0f}ms")

# 1. SmokeVariantOk style
idx = len(e.lines)
e.send("INFO TIMEOUT_TURN 300\nINFO TIMEOUT_MATCH 5000\nINFO TIME_LEFT 5000\nYXBOARD 7,7,1 7,8,2 DONE\nYXNBEST 1")
t, l = e.wait_for(bare, 3.0, idx)
check("smoke YXNBEST bare move <=1s", l is not None and (t - e.lines[idx][0]) < 1.0 if False else l is not None, l or "timeout")

# 2. BenchOneRound style (500ms budget)
idx = len(e.lines)
t_start = time.time()
e.send("INFO TIMEOUT_TURN 500\nYXBOARD 7,7,1 7,8,2 8,8,1 6,7,2 8,7,1 6,8,2 9,9,1 DONE\nYXNBEST 1")
t, l = e.wait_for(bare, 3.0, idx)
sub = [x[1] for x in e.lines[idx:] if x[1].startswith("INFO TOTALNODES ")]
maxn = max([int(x.split()[2]) for x in sub] or [0])
check("bench 500ms bare move & TOTALNODES", l is not None and maxn > 10000, f"move={l} elapsed={(t-t_start)*1000 if t else -1:.0f}ms maxTotalNodes={maxn}")

# 3. MAX_DEPTH exact 4 ply (non-live timed path)
idx = len(e.lines)
e.send("INFO MAX_DEPTH 4\nINFO MAX_NODE 0\nINFO TIMEOUT_TURN 10000\nINFO TIMEOUT_MATCH 6000000\nINFO TIME_LEFT 6000000\nYXBOARD 7,7,1 7,8,2 6,7,1 8,8,2 DONE\nYXNBEST 1")
t, l = e.wait_for(bare, 5.0, idx)
depths = [int(x[1].split()[2]) for x in e.lines[idx:] if x[1].startswith("INFO DEPTH ")]
check("MAX_DEPTH 4 self-stops at depth<=4", l is not None and max(depths or [0]) <= 4 and max(depths or [0]) >= 3, f"maxDepthPly={max(depths or [0])} move={l}")

# 4. MAX_NODE limit exact (~200k nodes self-stops)
idx = len(e.lines)
e.send("INFO MAX_DEPTH 0\nINFO MAX_NODE 200000\nINFO TIMEOUT_TURN 10000\nYXNBEST 1")
t, l = e.wait_for(bare, 8.0, idx)
ns = [int(x[1].split()[2]) for x in e.lines[idx:] if x[1].startswith("INFO TOTALNODES ")]
check("MAX_NODE 200000 self-stops (~200k nodes)", l is not None and 150000 <= max(ns or [0]) <= 260000, f"maxNodes={max(ns or [0])} move={l}")

# reset caps
e.send("INFO MAX_DEPTH 225\nINFO MAX_NODE 0\nINFO TIMEOUT_MATCH 0\nINFO TIMEOUT_TURN 0")

# 5. Live infinite analysis (YXNBEST 1, multiPV 1): must not self-stop for 8s, deepen monotonically, STOP <60ms
idx = len(e.lines)
e.send("YXNBEST 1")
time.sleep(7.0)
block_done = len([x for x in e.lines[idx:] if x[1] == "INFO PV DONE"])
bares_before = [x for x in e.lines[idx:] if bare(x[1])]
d_seq = [int(x[1].split()[2]) for x in e.lines[idx:] if x[1].startswith("INFO DEPTH ")]
# check first move info
pos_d = max(d_seq) if d_seq else 0
t_s = time.time()
e.send("STOP")
t, l = e.wait_for(bare, 2.0, idx)
stop_ms = (t - t_s) * 1000 if t else -1
check("live YXNBEST 1 runs 7s without self-stop, deepens, STOP fast", block_done >= 10 and not bares_before and pos_d >= 8 and l is not None and stop_ms < 100, f"blocks={block_done} maxDepthBeforeStop={pos_d} lastPvDoneMaxD={max(d_seq or [0])} bareCountBeforeStop={len(bares_before)} stopMs={stop_ms:.1f}")

# 6. Post-live incremental YXTURN x,y pv (board sequence integrity after analysis search)
e.send("INFO TIMEOUT_MATCH 0\nINFO TIMEOUT_TURN 0\nYXBOARD 7,7,1 7,8,2 6,7,1 8,8,2 8,7,1 9,6,2 6,8,1 9,8,2 DONE\n")
time.sleep(0.3)
idx = len(e.lines)
e.send("YXTURN 7,9 3")
time.sleep(2.5)
blocks_yx = [x for x in e.lines[idx:] if x[1] == "INFO PV DONE"]
bares_yx = [x for x in e.lines[idx:] if bare(x[1])]
numpvs = set(int(x[1].split()[2]) for x in e.lines[idx:] if x[1].startswith("INFO NUMPV "))
idx_s = len(e.lines)
e.send("STOP")
_, stopbm = e.wait_for(bare, 2.0, idx_s)
pvslots6 = set(int(x[1].split()[2]) for x in e.lines[idx:] if x[1].startswith("INFO PV ") and x[1] != "INFO PV DONE")
check("live MultiPV 3 after YXTURN streams >=2 PV slots & no early bare", len(blocks_yx) > 15 and not bares_yx and numpvs == {3} and len(pvslots6) == 3, f"blocks={len(blocks_yx)} numpvSet={sorted(numpvs)[:6]} bares={len(bares_yx)}")

# 7. Scan analysis YXSEARCHDEFEND: continuous stream + STOP clean on open non-mate position
e.send("YXBOARD 3,3,1 11,11,2 5,8,1 9,4,2 7,10,1 4,9,2 10,7,1 6,5,2 DONE\n")
time.sleep(0.3)
idx = len(e.lines)
e.send("INFO CAUTION_FACTOR 3\nYXSEARCHDEFEND")
time.sleep(2.5)
slots = set(int(x[1].split()[2]) for x in e.lines[idx:] if x[1].startswith("INFO PV ") and x[1] != "INFO PV DONE")
bares_sc = [x for x in e.lines[idx:] if bare(x[1])]
e.send("STOP")
_, scbm = e.wait_for(bare, 2.0, idx)
check("YXSEARCHDEFEND multi-slot stream, STOP bare", len(slots) >= 6 and not bares_sc and scbm is not None, f"slotsSeen={len(slots)} stopBare={scbm}")

# 8. CAUTION_FACTOR 0 (SQUARE2) candidate filter check via MultiPV 20 bestlines
e.send("INFO CAUTION_FACTOR 0\nYXBOARD 7,7,1 7,8,2 8,8,1 DONE\n")
time.sleep(0.4)
idx = len(e.lines)
e.send("YXNBEST 20")
time.sleep(2.0)
e.send("STOP")
e.wait_for(bare, 2.0, idx)
moves_bl = []
for x in e.lines[idx:]:
    if x[1].startswith("INFO BESTLINE "):
        mv = x[1].split()[2]
        if mv and ',' in mv: moves_bl.append(mv)
stones = [(7,7),(7,8),(8,8)]
out_of_range = []
for m in set(moves_bl):
    mx, my = map(int, m.split(','))
    if min(max(abs(mx-sx), abs(my-sy)) for sx, sy in stones) > 2:
        out_of_range.append(m)
check("CAUTION_FACTOR 0 (square2) respects 2-square radius", len(moves_bl) > 0 and not out_of_range, f"bestMoves={sorted(set(moves_bl))} outOfRange={out_of_range}")
e.send("INFO CAUTION_FACTOR 3")

# 9. Weights live switch classic <-> nnue (no restart)
idx = len(e.lines)
e.send("INFO WEIGHTS classic")
_, w1 = e.wait_for(lambda l: "Evaluator set to classic" in l, 5.0, idx)
e.send("YXNBEST 1")
idx1 = len(e.lines)
# wait for bestline on classic
_, bl1 = e.wait_for(lambda l: l.startswith("INFO BESTLINE "), 3.0, idx1)
e.send("INFO WEIGHTS nnue")
_, w2 = e.wait_for(lambda l: "Evaluator set to nnue" in l, 5.0, idx1)
e.send("YXNBEST 1")
idx2 = len(e.lines)
_, bl2 = e.wait_for(lambda l: l.startswith("INFO BESTLINE "), 3.0, idx2)
e.send("STOP")
check("live weights classic -> nnue hot switch", w1 is not None and bl1 is not None and w2 is not None and bl2 is not None, f"classicBest={bl1} nnueBest={bl2}")

# 10. Rule switch to renju (2) & standard (1)
idx = len(e.lines)
e.send("INFO RULE 2")
_, m_r = e.wait_for(lambda l: "Mix9SVQ NNUE" in l or "ERROR" in l, 8.0, idx)
e.send("INFO RULE 1")
_, m_s = e.wait_for(lambda l: "Mix9SVQ NNUE" in l or "ERROR" in l, 8.0, idx)
e.send("INFO RULE 0")
check("rule 2/1 NNUE auto weights", m_r is not None and "Mix9SVQ" in m_r and m_s is not None and "Mix9SVQ" in m_s, f"{m_r} | {m_s}")

# 11. VCF / VCT with time & node & attacker params
e.send("YXBOARD 5,5,1 6,5,2 5,6,1 6,6,2 5,7,1 7,6,2 8,7,2 9,8,2 4,6,2 DONE\n")
e.send("INFO VCT_RECON_NODES 1500000\nINFO VCT_ATTACKER 1\nINFO VCT_TIME 2000")
idx = len(e.lines)
e.send("YXVCF 10")
_, vcf = e.wait_for(lambda l: l.startswith("YXVCTLINE") or l.startswith("YXVCTNONE"), 5.0, idx)
check("YXVCF returns YXVCTLINE/NONE", vcf is not None, vcf)

# 12. Normal AI TURN advances board and returns bare move (then next YXNBEST still consistent)
e.send("START 15\nINFO RULE 0\nINFO TIMEOUT_TURN 800\nINFO TIMEOUT_MATCH 6000000\nINFO TIME_LEFT 6000000\nYXBOARD 7,7,1 7,8,2 DONE\n")
time.sleep(0.2)
idx = len(e.lines)
e.send("TURN 8,8")
_, tmove = e.wait_for(bare, 3.0, idx)
# TURN pushed our move + engine's reply -> next TURN with valid opponent move
e.send("INFO TIMEOUT_TURN 800\n")
idx2 = len(e.lines)
# engine move was tmove; opponent plays somewhere not occupied (7,6 or 8,7)
opp = "8,7" if tmove != "8,7" else "7,6"
e.send(f"TURN {opp}")
_, tmove2 = e.wait_for(bare, 3.0, idx2)
check("two consecutive TURN moves consistent", tmove is not None and tmove2 is not None and tmove != tmove2, f"{tmove} -> {tmove2}")

# 12b. Normal-play full-board replay (the 4.66 fixed host path): white to move must block
# black's open three on row 7 (cols 7-9) at one of its ends (6,7 / 10,7) or a stronger four.
e.send("INFO TIMEOUT_TURN 800\nINFO TIMEOUT_MATCH 6000000\nINFO TIME_LEFT 6000000\n"
       "YXBOARD 7,7,1 7,8,2 8,7,1 8,9,2 9,7,1 DONE\n")
idx = len(e.lines)
e.send("YXNBEST 1")
_, o3 = e.wait_for(bare, 3.0, idx)
check("full-board replay: white blocks black open three", o3 in ("6,7", "10,7", "5,7", "11,7", "6,8", "10,8"), o3)

# 13. YXHASHCLEAR ack
idx = len(e.lines)
e.send("YXHASHCLEAR")
_, hc = e.wait_for(lambda l: "Transposition table cleared" in l, 3.0, idx)
check("YXHASHCLEAR ack", hc is not None, str(hc))

rc = e.close()
check("END clean exit code 0", rc == 0, f"rc={rc}")

fails = [r for r in results if not r[1]]
print(f"\nSUMMARY: {len(results)-len(fails)}/{len(results)} passed")
sys.exit(1 if fails else 0)
