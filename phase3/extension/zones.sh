#!/usr/bin/env bash
# Usage: zones.sh HDFS_PART_DIR HDFS_OUTPUT
# Runs the second Hadoop Streaming job (zone_mapper + zone_reducer) on the
# raw reducer part-* files of the first job, verifies counts against
# REFERENCE_CSV (default results/serial.csv), and writes top_zones.csv.
set -euo pipefail
source "$(dirname "$0")/../cluster/lib.sh"

if [[ $# != 2 ]]; then
    echo "Usage: $0 HDFS_PART_DIR HDFS_OUTPUT" >&2
    exit 2
fi

part_dir=$1
output=$2
reducers=${ZONE_REDUCERS:-1}
reference=${REFERENCE_CSV:-results/serial.csv}
ext_work="$repo_root/phase3/work/extension"
log_dir="$ext_work/logs"
mkdir -p "$ext_work" "$log_dir"
cd "$repo_root"

[[ -f $reference ]] || die "missing reference CSV: $reference"
python_bin=$(command -v python3 || command -v python)

bin=$(stream_bin_dir)
for p in zone_mapper zone_reducer; do
    [[ -x $bin/$p ]] || die "missing $bin/$p; build phase3 targets first"
done

zm=$(hx readlink -f "$bin/zone_mapper" | tr -d '\r')
zr=$(hx readlink -f "$bin/zone_reducer" | tr -d '\r')
if ! hx "$zm" < /dev/null > /dev/null; then
    die "$bin/zone_mapper does not run on Hadoop client; build static Linux binaries"
fi

jar=${STREAMING_JAR:-$(hx bash -c 'ls "${HADOOP_HOME:-/opt/hadoop}"/share/hadoop/tools/lib/hadoop-streaming-*.jar 2>/dev/null | head -n 1' | tr -d '\r')}
[[ -n $jar ]] || die "hadoop-streaming jar not found; set STREAMING_JAR"

hx hdfs dfs -test -e "$part_dir" || die "input $part_dir does not exist in HDFS"
if hx hdfs dfs -test -e "$output"; then
    die "output $output already exists; use a fresh path"
fi

name=$(basename "$output")
log="$log_dir/$name.log"
# shellcheck disable=SC2206
extra=(${JOB_OPTS:-})
cmd=(hadoop jar "$jar"
    -D "mapreduce.job.name=crazy-taxi-zones-$name"
    -D "mapreduce.job.reduces=$reducers"
    "${extra[@]}"
    -files "$zm,$zr"
    -input "$part_dir/part-*"
    -output "$output"
    -mapper zone_mapper
    -reducer zone_reducer)

{
    echo "# $(stamp) zones.sh $part_dir $output reducers=$reducers"
    echo "# jar=$jar bin=$bin"
} > "$log"
note "submitting zone aggregation $name (reducers=$reducers); log $log"

set +e
hx "${cmd[@]}" 2>&1 | tee -a "$log"
status=${PIPESTATUS[0]}
set -e

app=$(grep -o 'application_[0-9]*_[0-9]*' "$log" | head -n 1 || true)
job=$(grep -o 'job_[0-9]*_[0-9]*' "$log" | head -n 1 || true)
printf 'application=%s\njob=%s\nstatus=%s\nfinished=%s\n' \
    "${app:-unknown}" "${job:-unknown}" "$status" "$(stamp)" > "$log_dir/$name.id"

if [[ $status != 0 ]]; then
    die "zone job failed with status $status (${app:-no application id}); see $log"
fi
hx hdfs dfs -test -e "$output/_SUCCESS" || die "missing $output/_SUCCESS"

raw="$ext_work/${name}-raw.csv"
hx hdfs dfs -cat "$output/part-*" | sed -E 's/\t*\r?$//' > "$raw"

"$python_bin" - "$reference" "$raw" "phase3/extension/top_zones.csv" "$ext_work/zone-check.txt" "${job:-unknown}" <<'PY'
import csv
import sys
from collections import defaultdict
from pathlib import Path

ref_path, raw_path, top_out, check_out, job_id = sys.argv[1:]

ref = defaultdict(int)
with open(ref_path, newline='', encoding='utf-8') as f:
    for row in csv.DictReader(f):
        ref[int(row['pickup_zone_id'])] += int(row['trip_count'])

got = {}
for line in Path(raw_path).read_text(encoding='utf-8').splitlines():
    if not line.strip():
        continue
    z, c = line.strip().split(',')
    z, c = int(z), int(c)
    assert z not in got, f"duplicate zone {z}"
    got[z] = c

assert got == dict(ref), f"zone counts mismatch: {len(got)} vs {len(ref)}"
ranked = sorted(got.items(), key=lambda kv: (-kv[1], kv[0]))
total = sum(got.values())

with open(top_out, "w", newline="", encoding="utf-8") as f:
    w = csv.writer(f)
    w.writerow(["rank", "pickup_zone_id", "annual_trips"])
    for idx, (z, c) in enumerate(ranked, start=1):
        w.writerow([idx, z, c])

lines = [
    f"PASS: job={job_id}, zones={len(got)}, total_trips={total}",
    *[f"  rank={i+1} zone={z} trips={c}" for i, (z, c) in enumerate(ranked[:5])]
]
text = "\n".join(lines) + "\n"
Path(check_out).write_text(text, encoding='utf-8')
print(text, end="")
PY
