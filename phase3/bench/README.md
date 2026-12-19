# Cross-model benchmarks

Run from the repository root with Bash. Build Release executables first.

Local smoke (three measured runs):

```bash
SIZES=100 REPEATS=1 bash phase3/bench/compare.sh phase3/work/input -
```

Formal local run (27 measurements):

```bash
bash phase3/bench/compare.sh phase3/work/input -
```

With Hadoop, stage identical 100.csv, 250.csv and full.csv in HDFS using the cluster instructions, then replace `-` with the HDFS directory. This runs 36 measurements including Hadoop, combiner off. Use the same host and settings for comparisons. Hadoop worker count in the CSV denotes reducers, not physical cores. WORKERS defaults to 4, REDUCERS to 4, REPEATS to 3. MPI_ARGS supplies optional launcher flags.

Each run creates a fresh directory under phase3/work/bench. The serial reference is generated outside timing; every measured output is validated before recording. Wall time includes process startup and output writing, and for Hadoop includes blocking submission but excludes HDFS staging and result retrieval/normalization. HDFS input hashes are checked before timing. No cache flushing is performed. The serial reference also warms the input cache; report this limitation. Hadoop and local storage differ.

Run `python3 phase3/bench/analyze.py RUN_DIRECTORY` (requires matplotlib) to generate summary.csv and two plots. Inspect run counts before reporting; a failed command stops the benchmark and leaves partial evidence. Do not combine partial and complete runs without checking repetition counts. Logs and outputs remain in the ignored work directory.
