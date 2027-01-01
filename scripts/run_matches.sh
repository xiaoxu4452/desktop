#!/bin/bash
# Example batch match runner for the fused engine.
# Required environment variables for the external reference matches:
#   REF_ENGINE   path to a reference engine executable (optional)
#   BASE_ENGINE  path to an unmodified baseline engine executable (optional)
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
FUSED_EXE="$ROOT/Meter gomoku/rapfi-native/RapfiEngine-avxvnni.exe"
RN="$(dirname "$FUSED_EXE")"
OUT_DIR="$ROOT/results"
mkdir -p "$OUT_DIR"
cd "$ROOT"

if [ -n "$REF_ENGINE" ]; then
  echo "=== M1 fused vs reference 300ms 84g ==="
  python bench-tools/tools/match.py --games 84 --workers 6 --turn-ms 300 --rule 0 \
    --openings bench-tools/tools/openings/gomocup_freestyle.txt \
    --a "Meter_Fused|$FUSED_EXE|$RN|--meter" \
    --b "Reference|$REF_ENGINE|$(dirname "$REF_ENGINE")|" \
    --json "$OUT_DIR/m_fused_vs_reference_300.json" 2>&1 | tail -n 8
fi

if [ -n "$BASE_ENGINE" ]; then
  echo "=== M2 fused vs baseline 300ms 100g ==="
  python bench-tools/tools/match.py --games 100 --workers 6 --turn-ms 300 --rule 0 \
    --openings bench-tools/tools/openings/gomocup_freestyle.txt \
    --a "Meter_Fused|$FUSED_EXE|$RN|--meter" \
    --b "Baseline|$BASE_ENGINE|$(dirname "$BASE_ENGINE")|" \
    --json "$OUT_DIR/m_fused_vs_baseline_300.json" 2>&1 | tail -n 8
fi

echo "=== ALL MATCHES DONE ==="
