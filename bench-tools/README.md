# bench-tools

Protocol-level engine benchmarking, match running, puzzle testing, and tuning helpers.

## Contents

| Path | Description |
| --- | --- |
| `tools/arena.py` | Engine process abstraction (`Engine`), protocol line classification, and turn/match utilities. |
| `tools/match.py` | Multi-game match runner with configurable time control, workers, openings, rule, and JSON output. |
| `tools/piskvork_clock.py` | Piskvork-style time-control helper used by match scripts. |
| `tools/probe.py` | Single-turn probe that reports actual elapsed time, depth, node count, NPS, and chosen move. |
| `tools/openings/` | Opening book files used by `match.py` (including `gomocup_freestyle.txt`). |
| `puzzles/` | JSON puzzle collections for VCF and forced-win conversion tests. |
| `scripts/momoku_tune.py` | Engine parameter tuning and validation harness. |
| `scripts/match_report_template.html` | HTML template for generating match reports. |
| `puzzle_conversion_test.py` | Runs puzzle collections and checks expected move/solution behavior. |

## Quick examples

Probe the fused engine at a 300 ms turn budget:

```powershell
python bench-tools\tools\probe.py 300 "Meter gomoku\rapfi-native\RapfiEngine-avxvnni.exe"
```

Run a two-engine match with the fused engine and another executable:

```powershell
python bench-tools\tools\match.py --games 100 --workers 4 --turn-ms 300 --rule 0 `
  --openings bench-tools\tools\openings\gomocup_freestyle.txt `
  --a "Meter_Fused|Meter gomoku\rapfi-native\RapfiEngine-avxvnni.exe|Meter gomoku\rapfi-native|--meter" `
  --b "Reference|C:\path\to\engine.exe|C:\path\to|" `
  --json results\match.json
```

`scripts/run_matches.sh` provides a batch example for Bash environments; set `REF_ENGINE` and `BASE_ENGINE` to compare against external reference engines. Outputs default to the repository's ignored `results/` directory.

All scripts use only the Python standard library and communicate with engines over the Piskvork/Meter text protocols. See `engine-src/docs/PROTOCOL.md` for protocol details.
