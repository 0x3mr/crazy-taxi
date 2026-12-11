#!/usr/bin/env bash
# Run mpi_taxi at 1, 2, 4 and 8 ranks and check each output against serial.
# Usage: scripts/run_mpi.sh [input.csv] [hostfile]
#   input    default data/processed/taxi_2025_clean.csv
#   hostfile optional; when given, ranks are spread with --map-by node (multi-node run)
set -euo pipefail
cd "$(dirname "$0")/.."
INPUT=${1:-data/processed/taxi_2025_clean.csv}
HOSTFILE=${2:-}
BUILD=${BUILD:-build}
OUT=results/phase2/runs
PY=$(command -v python3 || command -v python)
mkdir -p "$OUT"

"$BUILD/serial" --input "$INPUT" --output "$OUT/serial.csv" >/dev/null
CORES=$(nproc 2>/dev/null || echo 1)

for P in 1 2 4 8; do
  ARGS=(-np "$P")
  if [[ -n "$HOSTFILE" ]]; then
    ARGS+=(--hostfile "$HOSTFILE" --map-by node)
  elif (( P > CORES )); then
    # --bind-to core fails when ranks exceed cores, even with --oversubscribe
    ARGS+=(--oversubscribe --bind-to none)
    echo "warning: $P ranks > $CORES cores, oversubscribed (timings not meaningful)" >&2
  else
    ARGS+=(--map-by core --bind-to core)
  fi
  echo "+ mpirun ${ARGS[*]} $BUILD/mpi_taxi --input $INPUT --output $OUT/mpi_$P.csv"
  mpirun "${ARGS[@]}" "$BUILD/mpi_taxi" --input "$INPUT" --output "$OUT/mpi_$P.csv" | grep -E "processes=|records=|end_to_end_ms="
  "$PY" tests/validate_results.py "$OUT/serial.csv" "$OUT/mpi_$P.csv"
done
echo "All rank counts match serial."
