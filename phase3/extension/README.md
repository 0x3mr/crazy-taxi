# Shuffle counters and zone totals extension

This component measures the effect of the Hadoop Streaming combiner on shuffle
traffic (`counters.sh`) and runs a second MapReduce job (`zone_mapper`,
`zone_reducer`, `zones.sh`) to compute annual trip totals per pickup zone.

## Local build and test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target zone_mapper zone_reducer -j 2
bash phase3/extension/test.sh
```

`test.sh` verifies empty input, multi-hour zones with uneven counts, single-hour
zones, CRLF/trailing-tab handling, malformed input rejection, and a full
stand-in check against `results/serial.csv` (saving `phase3/work/extension/zone-check.txt`).

## Hadoop Streaming runs

Run from the repository root after `phase3/core` and `phase3/cluster` are built
and `taxi_2025_clean.csv` is staged in HDFS:

```bash
export BASE=/user/crazy-taxi/sw401
export RUN=$(date +%Y%m%d-%H%M%S)
P="$BASE/jobs/pair-$RUN"

# 1. Paired full-input runs (combiner off vs on) with fixed reducers=4
bash phase3/extension/counters.sh "$BASE/input/full.csv" "$P"

# 2. Second MapReduce job on the first job's -on output parts
bash phase3/extension/zones.sh "$P-on" "$BASE/jobs/zones-$RUN"
```

If using the Docker cluster in `phase3/cluster/compose.yaml`, export
`HADOOP_EXEC="docker compose -f phase3/cluster/compose.yaml exec -T client"`
and build static Linux binaries (`build-static/phase3/`).

Outputs:
- `phase3/extension/counters.csv`: paired `Map output records`, `Combine input records`,
  `Combine output records`, and `Reduce shuffle bytes` (plus `%` reduction).
- `phase3/extension/top_zones.csv`: all pickup zones ranked by descending annual trips
  (tie-break: ascending `pickup_zone_id`).
- `phase3/work/extension/`: raw logs, job IDs, validation logs, and `zone-check.txt`.
