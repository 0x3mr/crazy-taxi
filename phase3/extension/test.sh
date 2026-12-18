#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

repo_root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$repo_root"

find_bin() {
    local name=$1
    if [[ -n ${BIN_DIR:-} && -x $BIN_DIR/$name ]]; then
        printf '%s\n' "$BIN_DIR/$name"
    elif [[ -x build/phase3/$name ]]; then
        printf '%s\n' "build/phase3/$name"
    elif [[ -x build/$name ]]; then
        printf '%s\n' "build/$name"
    elif [[ -x build/$name.exe ]]; then
        printf '%s\n' "build/$name.exe"
    else
        echo "missing executable $name (build phase3 targets first)" >&2
        exit 1
    fi
}

mapper=$(find_bin zone_mapper)
reducer=$(find_bin zone_reducer)
work=phase3/work/extension
mkdir -p "$work"

python_bin=$(command -v python3 || command -v python)

# 1. Empty input -> empty output
empty_out=$("$mapper" < /dev/null | "$reducer")
[[ -z $empty_out ]] || { echo "expected empty output on empty input" >&2; exit 1; }

# 2. Edge cases: multi-hour zone with uneven counts, single-hour zone, CRLF,
#    trailing tabs, and final group at EOF.
edge_in="$work/edge_parts.csv"
edge_out="$work/edge_zones.csv"
printf '237,8,10,15.5000000000,1.5500000000\t\r\n' > "$edge_in"
printf '237,9,25,50.0000000000,2.0000000000\n' >> "$edge_in"
printf '4,0,7,14.0000000000,2.0000000000\t\n' >> "$edge_in"
printf '265,23,3,9.0000000000,3.0000000000' >> "$edge_in"

"$mapper" < "$edge_in" | LC_ALL=C sort | "$reducer" > "$edge_out"
"$python_bin" - "$edge_out" <<'PY'
import sys
from pathlib import Path

rows = [line.strip().split(',') for line in Path(sys.argv[1]).read_text().splitlines() if line.strip()]
got = {int(z): int(c) for z, c in rows}
expected = {4: 7, 237: 35, 265: 3}
assert got == expected, f"edge mismatch: {got} != {expected}"
PY

# 3. Malformed input must fail non-zero
if printf '161,8,0,0.0,0.0\n' | "$mapper" > /dev/null 2>&1; then
    echo "expected zone_mapper to reject zero trip count" >&2
    exit 1
fi

# 4. Stand-in check against results/serial.csv (or custom PARTS_CSV)
if [[ -f results/serial.csv ]]; then
    tail -n +2 results/serial.csv > "$work/parts.csv"
    "$mapper" < "$work/parts.csv" | LC_ALL=C sort | "$reducer" > "$work/zones.csv"
    "$python_bin" - results/serial.csv "$work/zones.csv" "$work/zone-check.txt" <<'PY'
import csv
import sys
from collections import defaultdict
from pathlib import Path

ref = defaultdict(int)
with open(sys.argv[1], newline='', encoding='utf-8') as f:
    for row in csv.DictReader(f):
        ref[int(row['pickup_zone_id'])] += int(row['trip_count'])

got = {}
for line in Path(sys.argv[2]).read_text(encoding='utf-8').splitlines():
    if not line.strip():
        continue
    z, c = line.strip().split(',')
    z, c = int(z), int(c)
    assert z not in got, f"duplicate zone {z}"
    got[z] = c

assert got == dict(ref), f"zone counts differ: {len(got)} vs {len(ref)} zones"
ranked = sorted(got.items(), key=lambda kv: (-kv[1], kv[0]))
total = sum(got.values())
summary = [
    f"PASS: {len(got)} zones match, total_trips={total}",
    "top 3 zones (descending trips, tie-break ascending zone):",
    *[f"  rank={i+1} zone={z} trips={c}" for i, (z, c) in enumerate(ranked[:3])]
]
text = "\n".join(summary) + "\n"
Path(sys.argv[3]).write_text(text, encoding='utf-8')
print(text, end="")
PY
else
    echo "results/serial.csv not found; skipping serial stand-in check" >&2
fi

echo "PASS: extension local tests"
