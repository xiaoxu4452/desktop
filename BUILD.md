# Build Guide

This document describes how to build the Meter Gomoku 4.67 desktop project on Windows x64 from this repository.

## Prerequisites

| Component | Requirement | Used for |
| --- | --- | --- |
| Windows | Windows 10/11 x64 | All binaries |
| Python | 3.10 or newer | Build, verification, benchmark, and vision helper scripts |
| Node.js | 18 or newer | UI bundling, obfuscation, packaging, and signing tools |
| Node packages | `terser` and `acorn` available through `NODE_PATH` | `Source/tools/encrypt-connect-ui.js` |
| MSVC | Visual Studio Build Tools 2022/2026 with x64 C++ toolset | Native host and vision module |
| Windows SDK | 10.0.26100.0 (or another installed version set via `WIN_SDK_VER`) | `rc.exe`, Windows headers, and libraries |
| CMake + Ninja | CMake 3.20 or newer | Engine build orchestration |
| MinGW-w64 GCC | 13 or newer (for example MSYS2 UCRT64) | Engine compilation |
| Inno Setup | Version 7 | Installer packaging (optional) |
| OpenCV | 5.0.0 static build for `x64\vc18\staticlib\` | Vision module (optional) |

The host requires the WebView2 Evergreen Runtime on the target machine. It links against the provided static loader library and does not require a separate `WebView2Loader.dll`.

## 1. Prepare local UI packaging credentials

The UI bundle is encrypted and signed during the host build. No production keys are stored in this repository.

### 1.1 UI encryption key

Create a local `Source/tools/ui-key.json` from the example and replace the placeholder with your own 32-character key:

```powershell
Copy-Item Source\tools\ui-key.json.example Source\tools\ui-key.json
# Edit Source\tools\ui-key.json and set a unique 32-character key
```

Alternatively, set the `UI_KEY` environment variable for the current shell:

```powershell
$env:UI_KEY = "your-32-character-key-goes-here!!"
```

`ui-key.json` and `UI_KEY` must not be committed. The key is injected temporarily into `Source/desktop-connect/src/ui_crypto.h` during the host build and restored afterwards.

### 1.2 UI package signing key

The UI package (`ui.pak`) is signed with a local Windows CNG ECDSA P-256 key and verified by the host using the public key in `Source/desktop-connect/src/pak_public.h`.

Create a developer key pair and regenerate the matching public-key header once per machine:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Source\tools\sign-ui.ps1 -Init
```

The command creates the CNG user key `Meter.Gomoku.PakSigner.v3` and rewrites `Source\desktop-connect\src\pak_public.h`. The private key remains protected by Windows CNG and is never exported. If you change your signing key later, rerun `-Init` and rebuild the host so that the embedded public key and the package signature remain consistent.

During packaging, `Source/tools/uipak.js` automatically invokes `sign-ui.ps1` to sign `ui.pak`.

## 2. Build the engine variants

Build all five instruction-set variants from `engine-src/` with MinGW-w64. Make sure the MinGW `bin` directory is on `PATH`; otherwise the compiler driver may fail to locate `cc1plus` and exit silently.

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
python scripts\build_engines.py `
  --src engine-src `
  --gcc "C:/msys64/ucrt64/bin/g++.exe" `
  --gcc-c "C:/msys64/ucrt64/bin/gcc.exe" `
  --cmake "C:/msys64/ucrt64/bin/cmake.exe" `
  --jobs 8 `
  --out "Meter gomoku/rapfi-native"
```

The script configures CMake with Ninja, static runtime linking (`-static`), IPO/LTO, and Release flags, then produces:

| Variant | ISA option | Output file |
| --- | --- | --- |
| `sse` | `MOMOKU_NNUE_ISA=SSE` | `RapfiEngine-sse.exe` |
| `avx2` | `MOMOKU_NNUE_ISA=AVX2` | `RapfiEngine-avx2.exe` |
| `avxvnni` | `MOMOKU_NNUE_ISA=AVX2VNNI` | `RapfiEngine-avxvnni.exe` |
| `avx512` | `MOMOKU_NNUE_ISA=AVX512` | `RapfiEngine-avx512.exe` |
| `avx512vnni` | `MOMOKU_NNUE_ISA=AVX512VNNI` | `RapfiEngine-avx512vnni.exe` |

It also writes `engines.json` with the schema version, UTC generation time, variant file names, and SHA-256 checksums. The host uses this manifest to discover and verify available variants.

Intermediate build directories (`build-sse`, `build-avx2`, and so on) are created under the output directory and can be removed after copying the executables.

### Engine weights

NNUE weight files are not included in this repository. Copy the official Rapfi/Momoku Mix9SVQ weight files next to the built executables in `rapfi-native/`:

- `mix9svqfreestyle_bsmix.bin.lz4`
- `mix9svqstandard_bs15.bin.lz4`
- `mix9svqrenju_bs15_black.bin.lz4`
- `mix9svqrenju_bs15_white.bin.lz4`

See `engine-src/docs/NNUE.md` and `engine-src/docs/PROTOCOL.md` for weight options and rule-specific behavior. If weight files are missing, the engine can still run with classical evaluation, but NNUE modes require the corresponding `.bin.lz4` file.

Verify a built executable with the protocol smoke test:

```powershell
python scripts\verify_engine.py "Meter gomoku/rapfi-native/RapfiEngine-avxvnni.exe"
```

## 3. Build the native host executables

Install `terser` and `acorn` in a local or global `node_modules` directory and point `NODE_PATH` at the directory that contains `node_modules` (or set `GB_TERSER_PATH` to the terser module entry file).

```powershell
$env:NODE_PATH = "C:\path\to\node_modules"
$env:MSVC_ROOT = "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.40.33807"
$env:WIN_SDK_ROOT = "C:\Program Files (x86)\Windows Kits\10"
$env:WIN_SDK_VER = "10.0.26100.0"
$env:UI_KEY = "your-32-character-key-goes-here!!"

python scripts\build_host.py --out "Meter gomoku"
```

The build script:

1. Runs `Source/tools/encrypt-connect-ui.js --out .host-build/pak-trainer`, which rebuilds `ui/calc.js` from `ui/src/*.js`, obfuscates the UI assets, encrypts and signs `ui.pak`, and copies it to `meter-signed-ui.pak`.
2. Temporarily injects the UI key into `Source/desktop-connect/src/ui_crypto.h`.
3. Compiles and links both host targets with MSVC (`/O2 /GL /MT`, `/LTCG`, static WebView2 loader):
   - `Desktop GomokuTrainer.exe` (`/DMETER_FREE /DGB_SUITE_ENGINE`)
   - `Review and analyze.exe` (`/DMETER_FREE /DGB_REVIEW_APP`)
4. Restores `ui_crypto.h` to its placeholder state.

Outputs are written to the directory passed with `--out` (default `Meter gomoku` under the repository root). Intermediate objects are placed in `.host-build` and are ignored by Git.

The public build defines `METER_FREE`, so only free-edition host features are compiled. No activation or commercial licensing headers are required.

## 4. Assemble the portable runtime

A minimal portable directory needs the following files:

```text
Meter gomoku/
  Desktop GomokuTrainer.exe
  Review and analyze.exe
  rapfi-native/
    RapfiEngine-sse.exe
    RapfiEngine-avx2.exe
    RapfiEngine-avxvnni.exe
    RapfiEngine-avx512.exe
    RapfiEngine-avx512vnni.exe
    engines.json
    <NNUE weight files>.bin.lz4
  Vision/                  (optional)
    GomokuVision.exe
    GomokuVision.dll
```

`engines.json` and the engine executables are produced by `scripts/build_engines.py`. Copy `rapfi-native/` from the engine output directory into `Meter gomoku/` if the two builds used separate output folders.

## 5. Build the Windows installer (optional)

The installer script is `Source/installer/MeterGomoku.iss` (Inno Setup 7). Build the free edition with:

```powershell
& "C:\Program Files (x86)\Inno Setup 7\ISCC.exe" `
  /DFreeEdition `
  "/DMyAppDir=C:\path\to\Meter gomoku" `
  "/DMyOutputDir=C:\path\to\release" `
  Source\installer\MeterGomoku.iss
```

Notes:

- Default `MyAppDir` is `..\..\Meter gomoku` relative to the `.iss` file; default `MyOutputDir` is `..\..\release`.
- Missing optional files (`*.pdf`, `Vision\*`) are skipped automatically.
- The installer is bilingual and installs the trainer and review executables, engine files, and optional vision files.

## 6. Build and test the vision module (optional)

The vision module requires MSVC and OpenCV 5.0.0 static libraries arranged under `<OPENCV_STATIC_ROOT>\x64\vc18\staticlib\` with headers under `<OPENCV_STATIC_ROOT>\include\`.

```powershell
$env:OPENCV_STATIC_ROOT = "C:\opencv-static"
$env:MSVC_ROOT = "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.40.33807"
$env:WIN_SDK_ROOT = "C:\Program Files (x86)\Windows Kits\10"
$env:WIN_SDK_VER = "10.0.26100.0"

powershell -NoProfile -ExecutionPolicy Bypass -File desktop-vision\_build_vision.ps1
```

This produces:

- `desktop-vision/build/GomokuVision.exe`
- `desktop-vision/build/GomokuVision.dll` (exports `GbvScan`, `GbvScanImage`, `GbvRecognizeJson`, `GbvVersion`)

Copy both files into `Meter gomoku/Vision/` for installer packaging or runtime use. See `desktop-vision/README.md` and `desktop-vision/train/README.md` for recognition tests and the weight training pipeline.

Optional sync-cache unit test:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File desktop-vision\test\_build_test_sync_cache.ps1
```

## 7. Verification and quality checks

Run these checks after modifying the UI or tools:

```powershell
node --check Source\tools\encrypt-connect-ui.js
node Source\tools\split-ui-js.js --check
python -m py_compile scripts\build_engines.py scripts\build_host.py scripts\verify_engine.py
python scripts\verify_engine.py "Meter gomoku/rapfi-native\RapfiEngine-avxvnni.exe"
```

`node Source\tools\split-ui-js.js --check` verifies that the modules in `Source/desktop-connect/ui/src/` concatenate byte-for-byte to `Source/desktop-connect/ui/calc.js`.

Engine benchmark helpers:

```powershell
# Continuous analysis / NPS comparison
python scripts\bench_cont.py "Meter gomoku/rapfi-native/RapfiEngine-avxvnni.exe" "Meter gomoku/rapfi-native"

# Protocol stress and PV consistency test
python scripts\stress_data.py "Meter gomoku/rapfi-native/RapfiEngine-avxvnni.exe"

# Single-position benchmark probe
python bench-tools\tools\probe.py 300 "Meter gomoku/rapfi-native/RapfiEngine-avxvnni.exe"
```

## Troubleshooting

- **`g++` or `cc1plus` exits with a missing DLL error**: add the MinGW `bin` directory (for example `C:\msys64\ucrt64\bin`) to `PATH` in the same shell before invoking `build_engines.py`.
- **`MSVC cl.exe not found` or `Windows SDK not found`**: set `MSVC_ROOT`, `WIN_SDK_ROOT`, and `WIN_SDK_VER` explicitly to installed paths.
- **`terser` not found during `encrypt-connect-ui.js`**: install `terser` and `acorn` locally or globally and set `NODE_PATH` to the directory containing `node_modules`.
- **`Missing UI key` from `build_host.py`**: set `UI_KEY` or create `Source/tools/ui-key.json` with a 32-character `key`.
- **`UI signing key unavailable`**: run `powershell -File Source\tools\sign-ui.ps1 -Init` once, then rebuild the host.
- **`UI public key mismatch`**: run `sign-ui.ps1 -Init` again to regenerate `pak_public.h`, then rebuild the host.
- **Engine fails to load NNUE weights**: copy the required `.bin.lz4` weight files into `rapfi-native/` next to the engine executable, or select classical evaluation.

## Cleanup

Build outputs and local credentials are intentionally excluded from Git. Clean generated directories before creating a release archive:

```powershell
Remove-Item -Recurse -Force .host-build, desktop-vision\build, release -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force "Meter gomoku\rapfi-native\build-*" -ErrorAction SilentlyContinue
```
