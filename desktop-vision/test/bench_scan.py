import json, os, subprocess, glob, time, sys
_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(os.path.dirname(_HERE))
EXE = os.environ.get("GOMOKU_VISION_EXE", os.path.join(_REPO, "desktop-vision", "build", "GomokuVision.exe"))
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(_HERE, "samples")
files = sorted([p for p in glob.glob(os.path.join(SRC, "*")) if os.path.splitext(p)[1].lower() in (".jpg",".jpeg",".png",".bmp",".webp")])
out_rows = []
for p in files:
    t0 = time.time()
    try:
        raw = subprocess.run([EXE, "--scan-image", p], capture_output=True, timeout=120).stdout.decode("utf-8","replace")
        j = json.loads(raw[raw.find("{"):]) if "{" in raw else {}
    except Exception as e:
        j = {"ok": False, "err": str(e)[:40]}
    dt = time.time()-t0
    b, w = len(j.get("black",[]) or []), len(j.get("white",[]) or [])
    mv = j.get("moves",[]) or []
    nums = [int(m.get("n",0)) for m in mv]
    got = [n for n in nums if n > 0]
    N = len(mv)
    uniq = len(set(got))
    contig = (N>0 and len(got)==N and sorted(got)==list(range(1,N+1)))
    out_rows.append(dict(f=os.path.basename(p), ok=j.get("ok"), b=b, w=w, N=N, got=len(got), uniq=uniq, contig=contig, ms=int(dt*1000), method=(j.get("diag") or {}).get("method")))
print(f"{'file':40s} {'ok':5s} {'B':3s} {'W':3s} {'N':3s} {'num':3s} {'uniq':4s} {'cont':5s} {'ms':5s}")
for r in out_rows:
    print(f"{r['f'][:38]:40s} {str(r['ok']):5s} {r['b']:<3d} {r['w']:<3d} {r['N']:<3d} {r['got']:<3d} {r['uniq']:<4d} {str(r['contig']):5s} {r['ms']:<5d}")
good = sum(1 for r in out_rows if r['contig'])
anynum = sum(1 for r in out_rows if r['got']>0)
print(f"\nimages={len(out_rows)} numberingComplete={good} anyNumberRead={anynum} avgMs={sum(r['ms'] for r in out_rows)//max(1,len(out_rows))}")
