#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/check
for program in mapper reducer combiner zone_mapper zone_reducer; do
  test -x "build/phase3/$program" || { echo "Missing $program" >&2; exit 1; }
done
for script in phase3/*/*.sh; do bash -n "$script"; done
input=data/sample/taxi_sample_10k.csv
build/serial --input "$input" --output build/check/reference.csv
if [[ $# == 1 ]]; then
  python3 tests/validate_results.py build/check/reference.csv "$1"
fi
echo "Build and reference check complete. No Hadoop job was launched."
