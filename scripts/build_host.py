#!/usr/bin/env python3
"""Build Meter Gomoku 4.67 native hosts (MSVC /MT static CRT + static WebView2LoaderStatic.lib).

Outputs (by default under <repo>/Meter gomoku/):
  Desktop GomokuTrainer.exe
  Review and analyze.exe

No WebView2Loader.dll and no MSVC/MinGW runtime DLL dependencies are produced.

Environment overrides:
  MSVC_ROOT       e.g. C:/Program Files/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.40.33807
  WIN_SDK_ROOT    default C:/Program Files (x86)/Windows Kits/10
  WIN_SDK_VER     default 10.0.26100.0
  NODE_PATH       directory containing node_modules with terser + acorn
  GB_TERSER_PATH  explicit path to terser module entry
  UI_KEY          32-char UI key (or put ui-key.json with {"key": "..."} in Source/tools/)
"""
import argparse
import glob
import json
import os
import shutil
import subprocess
import sys


def find_msvc():
    env = os.environ.get("MSVC_ROOT")
    if env:
        return env
    cands = sorted(glob.glob(r"C:/Program Files*/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*"))
    cands = [c for c in cands if os.path.isfile(os.path.join(c, "bin", "Hostx64", "x64", "cl.exe"))]
    if not cands:
        sys.exit("MSVC cl.exe not found; set MSVC_ROOT environment variable.")
    return cands[-1].replace("\\", "/")


def find_sdk():
    for root in [os.environ.get("WIN_SDK_ROOT"), r"C:/Program Files (x86)/Windows Kits/10", r"C:/Program Files/Windows Kits/10"]:
        if root and os.path.isdir(os.path.join(root, "Include")):
            return root.replace("\\", "/")
    sys.exit("Windows SDK not found; set WIN_SDK_ROOT environment variable.")


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    mg_dir = os.path.abspath(os.path.join(here, ".."))
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.join(mg_dir, "Source"), help="Source directory (contains desktop-connect, webview2, tools)")
    ap.add_argument("--out", default=os.path.join(mg_dir, "Meter gomoku"), help="Output directory for the two host exes")
    ap.add_argument("--build-dir", default=os.path.join(mg_dir, ".host-build"), help="Intermediate obj/pak staging dir (gitignored)")
    a = ap.parse_args()

    root = os.path.abspath(a.root)
    src = os.path.join(root, "desktop-connect", "src")
    w2 = os.path.join(root, "webview2")
    tools = os.path.join(root, "tools")
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)

    msvc = find_msvc()
    sdk = find_sdk()
    sdkver = os.environ.get("WIN_SDK_VER", "10.0.26100.0")
    cl = os.path.join(msvc, "bin", "Hostx64", "x64", "cl.exe")
    lk = os.path.join(msvc, "bin", "Hostx64", "x64", "link.exe")
    rc = os.path.join(sdk, "bin", sdkver, "x64", "rc.exe")

    env = os.environ.copy()
    if os.environ.get("NODE_PATH"):
        env["NODE_PATH"] = os.environ["NODE_PATH"]
    if os.environ.get("GB_TERSER_PATH"):
        env["GB_TERSER_PATH"] = os.environ["GB_TERSER_PATH"]
    env["PATH"] = os.path.join(msvc, "bin", "Hostx64", "x64") + ";" + os.path.join(sdk, "bin", sdkver, "x64") + ";" + env.get("PATH", "")
    env["INCLUDE"] = ";".join([
        os.path.join(msvc, "include"),
        os.path.join(sdk, "Include", sdkver, "ucrt"),
        os.path.join(sdk, "Include", sdkver, "um"),
        os.path.join(sdk, "Include", sdkver, "shared"),
        os.path.join(sdk, "Include", sdkver, "winrt"),
    ])
    env["LIB"] = ";".join([
        os.path.join(msvc, "lib", "x64"),
        os.path.join(sdk, "Lib", sdkver, "ucrt", "x64"),
        os.path.join(sdk, "Lib", sdkver, "um", "x64"),
    ])

    def run(cmd, cwd=None):
        print("[run]", os.path.basename(str(cmd[0])), "...", flush=True)
        r = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True, encoding="utf-8", errors="replace")
        if r.returncode != 0:
            print(r.stdout[-3000:], r.stderr[-3000:], flush=True)
            raise RuntimeError(f"Command failed ({r.returncode}): {cmd[0]}")

    stage_t = os.path.join(a.build_dir, "pak-trainer")
    os.makedirs(stage_t, exist_ok=True)
    run(["node.exe", os.path.join(tools, "encrypt-connect-ui.js"), "--out", stage_t])
    shutil.copyfile(os.path.join(stage_t, "ui.pak"), os.path.join(stage_t, "meter-signed-ui.pak"))

    key_env = os.environ.get("UI_KEY")
    key_file = os.path.join(tools, "ui-key.json")
    if key_env:
        key = key_env
    elif os.path.isfile(key_file):
        key = json.load(open(key_file, encoding="utf-8"))["key"]
    else:
        sys.exit("Missing UI key: set UI_KEY or place Source/tools/ui-key.json ({\"key\": \"...\"}) locally (32-char string).")
    assert len(key) == 32, "UI key must be 32 chars"

    uh = os.path.join(src, "ui_crypto.h")
    raw_orig = open(uh, "rb").read()
    bom = raw_orig.startswith(b"\xef\xbb\xbf")
    txt = raw_orig.decode("utf-8-sig")
    assert 'GB_CALC_UI_KEY = ""' in txt or key in txt
    if 'GB_CALC_UI_KEY = ""' in txt:
        txt_new = txt.replace('GB_CALC_UI_KEY = ""', f'GB_CALC_UI_KEY = "{key}"')
        open(uh, "wb").write((b"\xef\xbb\xbf" if bom else b"") + txt_new.encode("utf-8"))

    opt = ["/O2", "/Oi", "/Ot", "/Ob3", "/GL", "/Gy", "/Gw", "/Zc:inline", "/guard:cf", "/GS"]
    base = ["/nologo", "/DMETER_FREE", "/MT", "/EHsc", "/std:c++17", "/utf-8", "/DUNICODE", "/D_UNICODE", "/DNDEBUG"]
    libs = [
        os.path.join(w2, "x64", "WebView2LoaderStatic.lib"),
        "user32.lib", "gdi32.lib", "ole32.lib", "oleaut32.lib", "uuid.lib", "shell32.lib", "shlwapi.lib",
        "ws2_32.lib", "advapi32.lib", "comctl32.lib", "comdlg32.lib", "gdiplus.lib", "dwmapi.lib", "winmm.lib",
        "bcrypt.lib", "crypt32.lib",
    ]

    def build_one(name, is_review):
        tag = "review" if is_review else "trainer"
        bdir = os.path.join(a.build_dir, tag)
        os.makedirs(bdir, exist_ok=True)
        defs = list(base)
        rc_defs = ["/DMETER_FREE"]
        if is_review:
            defs.append("/DGB_REVIEW_APP")
            rc_defs.append("/DGB_REVIEW_APP")
        else:
            defs.append("/DGB_SUITE_ENGINE")
        res = os.path.join(bdir, "icon.res")
        run([rc, "/nologo"] + rc_defs + ["/I" + src, "/I" + stage_t, "/fo" + res, "icon.rc"], cwd=src)
        objs = []
        for srcf, oname in [("host.cpp", "host.obj"), ("engine_host.cpp", "engine_host.obj")]:
            obj = os.path.join(bdir, oname)
            run([cl] + defs + opt + ["/I" + os.path.join(w2, "include"), "/Fo" + obj, "/c", os.path.join(src, srcf)], cwd=src)
            objs.append(obj)
        exe = os.path.join(out, name)
        run([lk, "/nologo", "/SUBSYSTEM:WINDOWS", "/MANIFEST:NO", "/LTCG", "/OPT:REF", "/OPT:ICF", "/MACHINE:X64",
             "/DYNAMICBASE", "/NXCOMPAT", "/HIGHENTROPYVA", "/GUARD:CF", "/CETCOMPAT",
             "/OUT:" + exe, res] + objs + libs)
        data = open(exe, "rb").read()
        assert key.encode() in data, "UI key not embedded!"
        print(f"[OK] {name}: {len(data)} bytes, key verified", flush=True)

    try:
        build_one("Desktop GomokuTrainer.exe", False)
        build_one("Review and analyze.exe", True)
    finally:
        open(uh, "wb").write(raw_orig)
        print("[key] ui_crypto.h restored", flush=True)


if __name__ == "__main__":
    main()
