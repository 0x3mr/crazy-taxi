# Streaming development

Build from the repository root using the main CMake instructions on Linux.
Run `bash phase3/check.sh` for a local executable and reference check.
An optional argument supplies a normalized 10k result CSV for validation.
`core/`, `cluster/`, and `extension/` are implemented; `bench/compare.sh`
remains a scaffold until completed. Run scripts with Bash from the repository root.

## Components and reproduction order

1. **Core Streaming pipeline** — [`phase3/core/README.md`](core/README.md): build `mapper`, `reducer`, `combiner`, run `bash phase3/core/local.sh` and `bash phase3/core/test.sh`.
2. **Hadoop cluster & fault tolerance** — [`phase3/cluster/README.md`](cluster/README.md): start the cluster (`compose.yaml` or Hadoop VM), stage inputs with `hdfs.sh`, submit jobs with `submit.sh`, and run `failure.sh`.
3. **Cross-model benchmarks** — `phase3/bench/compare.sh`: compare Serial, OpenMP, MPI, and Hadoop across 100 MB, 250 MB, and full inputs.
4. **Combiner counters & zone totals** — [`phase3/extension/README.md`](extension/README.md): run `bash phase3/extension/test.sh`, then `counters.sh` (combiner off vs. on) and `zones.sh` (second MapReduce job).

## Stream formats

- Input is the cleaned CSV described in the root README. Skip the exact header
  wherever encountered. Diagnostics go to stderr.
- Mapper and combiner output one line per record with the format
  `zone,hour<TAB>count,sum`. Use canonical decimal integer keys without padding.
  Keep round-trip precision for distance sums. The combiner accepts its own output.
- Reducer reads grouped mapper or combiner output. Emit headerless
  `zone,hour,count,total_distance,average_distance` lines. Configure Streaming
  to avoid a trailing separator or strip a trailing tab during normalization.
- For validation, merge all part files, sort numerically by zone then hour and
  add the exact header from the serial output once. Never discard duplicate keys.
- The zone extension reads raw reducer rows, emits `zone<TAB>count` and produces
  headerless `zone,count` rows. Ignore trailing tabs.

## Planned command interfaces

Use Hadoop Streaming with HDFS and YARN. Build on a compatible Linux system
and check the worker runtime libraries. Use fresh output paths for every job.
Keep local outputs in the ignored directory `phase3/work/`.

| Bash script under phase3 | Arguments | Purpose |
|---|---|---|
| core/local.sh | CSV OUT_CSV | Local sorted pipeline and normalized output |
| cluster/submit.sh | HDFS_INPUT HDFS_OUTPUT off\|on | Blocking job, optional combiner, retain job logs |
| cluster/hdfs.sh | CSV HDFS_INPUT | Stage file and inspect block placement |
| cluster/failure.sh | HDFS_INPUT HDFS_OUTPUT WORKER | Controlled test on an isolated cluster |
| bench/compare.sh | LOCAL_DIR HDFS_DIR | Three sizes, four runtimes and output checks |
| extension/counters.sh | HDFS_INPUT OUTPUT_PREFIX | Paired counter runs |
| extension/zones.sh | HDFS_PART_DIR HDFS_OUTPUT | Separate zone totals job |

For comparison, use files named `100.csv`, `250.csv` and `full.csv` in both input
directories. Submit one file at a time. Keep reducer count and other job settings
constant between modes. See each component's README for runtime details as available.
