# scripts

Top-level build, verification, and benchmarking scripts for Meter Gomoku.

| Script | Purpose |
| --- | --- |
| `build_engines.py` | Builds the five ISA variants of the C++ engine with CMake/Ninja/MinGW, copies `RapfiEngine-<variant>.exe` outputs, and writes `engines.json` with SHA-256 checksums. |
| `build_host.py` | Packages/encrypts/signs the UI bundle and builds `Desktop GomokuTrainer.exe` and `Review and analyze.exe` with MSVC and the static WebView2 loader. |
| `verify_engine.py` | Protocol smoke and feature test for a built engine (boot/ABOUT, live analysis, Multi-PV, VCF/VCT, rule/weight hot-switch, turn consistency). |
| `stress_data.py` | Repeated live-analysis/PV consistency stress test and stop-latency measurement. |
| `bench_vct.py` | VCF/VCT benchmark script. |
| `bench_cont.py` | Continuous-analysis NPS/depth benchmark for the fused engine and optional baseline. |
| `run_matches.sh` | Example Bash batch runner for reference matches; configure `REF_ENGINE`/`BASE_ENGINE`. |

See [`../BUILD.md`](../BUILD.md) for complete command lines and prerequisites. Scripts default to repository-relative paths and accept explicit executable/output arguments.
