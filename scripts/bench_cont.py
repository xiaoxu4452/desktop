import subprocess, time, threading, re, json, sys, os

import pathlib
RN = sys.argv[2] if len(sys.argv) > 2 else str(pathlib.Path(__file__).resolve().parent.parent / "Meter gomoku" / "rapfi-native")
YX = sys.argv[3] if len(sys.argv) > 3 else RN

def run_cont(exe, args, cwd, label, dur=12.0, threads=4):
    p = subprocess.Popen([exe] + args, cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
    ev = []
    t0 = time.time()
    def rd():
        for l in p.stdout:
            ev.append((time.time() - t0, l.rstrip("\r\n")))
    threading.Thread(target=rd, daemon=True).start()
    time.sleep(0.4)
    p.stdin.write(f"START 15\nINFO RULE 0\nINFO SHOW_DETAIL 2\nINFO THREAD_NUM {threads}\nINFO HASH_SIZE 131072\n"); p.stdin.flush()
    time.sleep(0.8)
    base = len(ev)
    t_s = time.time()
    p.stdin.write("YXBOARD 7,7,1 7,8,2 8,8,1 6,7,2 8,7,1 6,8,2 9,9,1 DONE\nINFO TIMEOUT_MATCH 0\nINFO TIMEOUT_TURN 0\nINFO MAX_NODE 0\nYXNBEST 1\n"); p.stdin.flush()
    time.sleep(dur)
    # stop timing
    ts = time.time()
    p.stdin.write("STOP\n"); p.stdin.flush()
    # read until bare move
    end = ts + 3.0
    stop_lat = None; bare_at_stop = None
    seen_i = 0
    while time.time() < end:
        while seen_i < len(ev):
            t, l = ev[seen_i]; seen_i += 1
            if re.fullmatch(r"\d+,\d+", l):
                stop_lat = (t - (ts - t0)) * 1000.0
                bare_at_stop = l
                break
        if stop_lat is not None: break
        time.sleep(0.002)
    seg = ev[base:]
    # cut seg at STOP time
    seg_run = [x for x in seg if x[0] <= ts - t0 + 0.05]
    max_d = 0; max_nodes = 0; speeds = []; blocks = 0; errs = []
    bare_before_stop = []
    npvs = set()
    for t, l in seg_run:
        if l.startswith("INFO DEPTH "): max_d = max(max_d, int(l.split()[2]))
        elif l.startswith("INFO TOTALNODES "): max_nodes = max(max_nodes, int(l.split()[2]))
        elif l.startswith("INFO SPEED "): speeds.append(int(l.split()[2]))
        elif l.startswith("INFO NUMPV "): npvs.add(int(l.split()[2]))
        elif l.startswith("INFO PV DONE"): blocks += 1
        elif l.startswith("ERROR "): errs.append(l)
        elif re.fullmatch(r"\d+,\d+", l): bare_before_stop.append(l)
    nps_avg = max_nodes / dur if max_nodes else 0
    # stress 3 rapid YXTURN + YXNBEST switches (board integrity)
    sw_base = len(ev)
    p.stdin.write("YXTURN 5,6 2\n"); p.stdin.flush(); time.sleep(1.0)
    p.stdin.write("STOP\n"); p.stdin.flush(); time.sleep(0.15)
    p.stdin.write("YXTURN 9,8 2\n"); p.stdin.flush(); time.sleep(1.0)
    p.stdin.write("STOP\n"); p.stdin.flush(); time.sleep(0.15)
    sw_seg = ev[sw_base:]
    sw_errs = [l for _, l in sw_seg if l.startswith("ERROR ")]
    sw_blocks = sum(1 for _, l in sw_seg if l == "INFO PV DONE")
    p.stdin.write("END\n"); p.stdin.flush()
    try: p.wait(timeout=4)
    except Exception: p.kill()
    rc = p.poll()
    return {
        "label": label, "dur_s": dur, "maxDepthPly": max_d, "maxTotalNodes": max_nodes,
        "avgNps": int(nps_avg), "maxInfoSpeedNps": max(speeds or [0]), "pvBlocks": blocks,
        "bareMovesDuringRun": len(bare_before_stop), "errsDuringRun": errs[:3], "numPvReported": sorted(npvs)[:5],
        "stopLatencyMs": round(stop_lat, 1) if stop_lat is not None else None, "stopBare": bare_at_stop,
        "switchStressBlocks": sw_blocks, "switchStressErrs": sw_errs[:3], "exitCode": rc,
    }

out = []
import sys as _s
OUR = _s.argv[1] if len(_s.argv) > 1 else str(pathlib.Path(__file__).resolve().parent.parent / "Meter gomoku" / "rapfi-native" / "RapfiEngine-avxvnni.exe")
out.append(run_cont(OUR, ["--meter"], os.path.dirname(OUR), "Meter fused engine (Momoku search core)", 12.0))
if os.path.isfile(os.path.join(YX, "engine.exe")):
    out.append(run_cont(os.path.join(YX, "engine.exe"), [], YX, "Rapfi-YixinBoard engine.exe", 12.0))
out_path = sys.argv[4] if len(sys.argv) > 4 else "cont_analysis_bench.json"
open(out_path, "w", encoding='utf-8').write(json.dumps(out, indent=2))
print("saved", out_path)
for r in out:
    print(json.dumps(r, ensure_ascii=False))
