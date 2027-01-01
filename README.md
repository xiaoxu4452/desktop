# Meter Gomoku Desktop

Meter Gomoku is a desktop Gomoku (five-in-a-row) training, analysis, and game-review suite for Windows. The project combines a native C++20 search engine, a lightweight Win32/WebView2 host, an HTML/CSS/JavaScript interface, image-recognition helpers, and supporting benchmark and build tools.

Version: **4.67**

## Repository layout

| Path | Description |
| --- | --- |
| `engine-src/` | C++20 Gomoku engine source (Momoku/Rapfi lineage) with freestyle, standard, and Renju rules, VCF/VCT search, classical evaluation, NNUE inference, opening books, CMake presets, tests, and documentation. Licensed under GPL-3.0-only. |
| `Source/desktop-connect/` | Native Win32 + WebView2 host (`src/`) and the UI runtime (`ui/`). `ui/calc.js` is generated from the modules in `ui/src/` in filename order. |
| `Source/tools/` | UI build, bundling, obfuscation, packaging, and signing tools. |
| `Source/webview2/` | Minimal WebView2 SDK headers and static loader library required to build the host. |
| `Source/installer/` | Inno Setup 7 script for the bilingual Windows installer. |
| `scripts/` | Top-level build and verification scripts for engines and host executables. |
| `bench-tools/` | Match runner, arena, clock, probe, puzzle sets, and tuning/report helper scripts for engine evaluation. |
| `desktop-vision/` | Optional C++ screen/board recognition module (OpenCV 5.0.0 static build), tests, and pure-NumPy CNN training pipeline for digit and stone recognition. |
| `classic-stones/` | Standalone SVG/WebP stone texture generator and offline preview page. |
| `LICENSE` | GPL-3.0-only license for the engine and derived project code. |

## Quick start

Full prerequisites and command lines are documented in [`BUILD.md`](BUILD.md). The typical Windows build sequence is:

1. Prepare local UI packaging credentials (a 32-character UI key and a local CNG ECDSA P-256 signing key).
2. Build the five ISA engine variants with `scripts/build_engines.py`.
3. Build the two host executables with `scripts/build_host.py`.
4. Copy the built engine binaries, `engines.json`, and NNUE weight files into the host's `rapfi-native/` directory.
5. Optionally build the installer with Inno Setup 7 or the vision module with MSVC and OpenCV.

## Runtime layout

The host loads its engine from a `rapfi-native/` folder located next to the executables:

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
    mix9svqfreestyle_bsmix.bin.lz4          (freestyle NNUE weights)
    mix9svqstandard_bs15.bin.lz4            (standard rule weights, optional)
    mix9svqrenju_bs15_black.bin.lz4         (Renju black weights, optional)
    mix9svqrenju_bs15_white.bin.lz4         (Renju white weights, optional)
  Vision/                                    (optional GomokuVision.exe/.dll)
```

The WebView2 Evergreen Runtime must be installed on the target Windows machine. The host links `WebView2LoaderStatic.lib` and does not ship a separate `WebView2Loader.dll`.

Large binary assets such as NNUE weight files are not stored in this repository. Place the required `.bin.lz4` files from the upstream engine release (or your own trained weights) next to the engine binaries before launching the trainer with NNUE evaluation enabled. The engine can still run with classical evaluation when weights are unavailable.

## Tools overview

- **Build scripts**: `scripts/build_engines.py`, `scripts/build_host.py`, and `Source/installer/MeterGomoku.iss`.
- **Engine verification**: `scripts/verify_engine.py`, `scripts/stress_data.py`, `scripts/bench_vct.py`, `scripts/bench_cont.py`.
- **Protocol benchmarks**: `bench-tools/tools/{arena.py,match.py,piskvork_clock.py,probe.py}` and puzzle collections under `bench-tools/puzzles/`.
- **UI tooling**: `Source/tools/encrypt-connect-ui.js` (bundle + encrypt + package), `split-ui-js.js`, `ui-obfuse.js`, `uipak.js`, `uipolish.js`, `obfuscator.js`, and `sign-ui.ps1`.
- **Vision module**: see [`desktop-vision/README.md`](desktop-vision/README.md).
- **Stone texture generator**: open `classic-stones/index.html` directly in a browser or run `node classic-stones/generate.mjs`.

## Source conventions

- Source comments, documentation, and build tooling are written in professional English. User-visible UI strings and runtime log strings may remain localized where required.
- `Source/desktop-connect/ui/calc.js` is a generated artifact. Edit the modules in `ui/src/` and let the packaging script rebuild `calc.js`; do not edit the bundle manually.
- Keep generated binaries, local signing/encryption keys, and weight files out of version control. See `.gitignore`.
- Never commit real UI keys, signing private keys, activation secrets, or personal machine paths.

## License

The engine in `engine-src/` is licensed under GPL-3.0-only (see `LICENSE`). The desktop host, UI, and tools are derived from and distributed consistently with that license. Third-party components retain their respective licenses and notices.
