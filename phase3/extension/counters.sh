#!/usr/bin/env bash
# Usage: counters.sh HDFS_INPUT OUTPUT_PREFIX
# Runs phase3/cluster/submit.sh twice (off then on) with fixed parameters,
# validates both normalized outputs against REFERENCE_CSV (default results/serial.csv),
# and extracts Map-Reduce Framework counters into phase3/extension/counters.csv.
set -euo pipefail
source "$(dirname "$0")/../cluster/lib.sh"

if [[ $# != 2 ]]; then
    echo "Usage: $0 HDFS_INPUT OUTPUT_PREFIX" >&2
    exit 2
fi

input=$1
prefix=$2
reducers=${REDUCERS:-4}
reference=${REFERENCE_CSV:-results/serial.csv}
ext_work="$repo_root/phase3/work/extension"
log_dir="$ext_work/logs"
mkdir -p "$ext_work" "$log_dir"
cd "$repo_root"

[[ -f $reference ]] || die "missing reference CSV: $reference"
python_bin=$(command -v python3 || command -v python)

run_mode() {
    local mode=$1
    local out="${prefix}-${mode}"
    local name
    name=$(basename "$out")

    LOG_DIR="$log_dir" REDUCERS="$reducers" \
        bash phase3/cluster/submit.sh "$input" "$out" "$mode"

    local norm="$ext_work/${name}.csv"
    hx hdfs dfs -cat "$out/part-*" | bash phase3/core/normalize.sh > "$norm"
    "$python_bin" tests/validate_results.py "$reference" "$norm" \
        | tee "$ext_work/${name}-validation.txt"
}

run_mode off
run_mode on

off_name=$(basename "${prefix}-off")
on_name=$(basename "${prefix}-on")

"$python_bin" - \
    "$log_dir/${off_name}.log" "$log_dir/${off_name}.id" \
    "$log_dir/${on_name}.log" "$log_dir/${on_name}.id" \
    "$reducers" \
    "phase3/extension/counters.csv" "$ext_work/counters.txt" <<'PY'
import csv
import re
import sys
from pathlib import Path

off_log, off_id, on_log, on_id, reducers, csv_out, txt_out = sys.argv[1:]

COUNTERS = [
    "Map output records",
    "Combine input records",
    "Combine output records",
    "Reduce shuffle bytes",
]

def read_id(path):
    info = {}
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        if '=' in line:
            k, v = line.split('=', 1)
            info[k.strip()] = v.strip()
    return info

def parse_counters(log_path):
    text = Path(log_path).read_text(encoding='utf-8', errors='replace')
    found = {}
    for name in COUNTERS:
        matches = re.findall(rf"^\s*{re.escape(name)}=(\d+)\s*$", text, flags=re.MULTILINE)
        found[name] = int(matches[-1]) if matches else None
    return found

off_info = read_id(off_id)
on_info = read_id(on_id)
off_c = parse_counters(off_log)
on_c = parse_counters(on_log)

rows = []
for name in COUNTERS:
    ov = off_c[name]
    nv = on_c[name]
    pct = ""
    if name == "Reduce shuffle bytes" and ov not in (None, 0) and nv is not None:
        pct = f"{100.0 * (ov - nv) / ov:.4f}"
    rows.append({
        "counter": name,
        "without_combiner": "MISSING" if ov is None else str(ov),
        "with_combiner": "MISSING" if nv is None else str(nv),
        "reduction_pct": pct,
        "reducers": reducers,
        "job_off": off_info.get("job", "unknown"),
        "job_on": on_info.get("job", "unknown"),
    })

with open(csv_out, "w", newline="", encoding="utf-8") as f:
    w = csv.DictWriter(f, fieldnames=[
        "counter", "without_combiner", "with_combiner", "reduction_pct",
        "reducers", "job_off", "job_on"
    ])
    w.writeheader()
    w.writerows(rows)

summary = [
    f"job_off={off_info.get('job', 'unknown')} ({off_info.get('application', 'unknown')})",
    f"job_on={on_info.get('job', 'unknown')} ({on_info.get('application', 'unknown')})",
    f"reducers={reducers}",
    *[f"  {r['counter']}: off={r['without_combiner']} on={r['with_combiner']}"
      + (f" reduction={r['reduction_pct']}%" if r['reduction_pct'] else "")
      for r in rows],
]
text = "\n".join(summary) + "\n"
Path(txt_out).write_text(text, encoding='utf-8')
print(text, end="")
PY
