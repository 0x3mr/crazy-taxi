# Phase 2 performance experiments

Run from the repository root on `phase2/performance-analysis`. Use the existing Release build, datasets, Open MPI and `.venv`; no downloads or preprocessing are required.

## Build and smoke checks

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target mpi_pingpong mpi_overlap
mpirun --map-by core --bind-to core -np 2 build/mpi_pingpong --warmup 2 --iterations 5 --output results/phase2/smoke/pingpong.csv
mpirun --map-by core --bind-to core -np 2 build/mpi_overlap --warmup 2 --iterations 10 --output results/phase2/smoke/overlap.csv
.venv/bin/python scripts/benchmark_mpi.py --smoke
.venv/bin/python scripts/summarize_mpi.py --smoke
.venv/bin/python scripts/plot_mpi_results.py --smoke
```

Smoke uses the committed `data/sample/taxi_sample_10k.csv` at 1 and 2 workers with one measured repetition. It exercises weak-scaling code using the same small input at both ranks, so it does **not** measure weak scaling. Check that smoke produces 7 timing rows (2 strong MPI, 2 weak MPI, 1 serial and 2 OpenMP), 13 ping-pong rows, three summary CSVs and nine PNG files. Smoke outputs live in `results/phase2/smoke/` and `plots/phase2/smoke/`.

## Formal measurements (run manually under controlled conditions)

```sh
mpirun --map-by core --bind-to core -np 2 build/mpi_pingpong
.venv/bin/python scripts/benchmark_mpi.py --experiments strong,weak,comparison
.venv/bin/python scripts/summarize_mpi.py
.venv/bin/python scripts/plot_mpi_results.py
```

The runner uses five measured repetitions by default, one untimed warm-up per experiment configuration, and one serial reference per distinct dataset. The existing `tests/validate_results.py` compares each distinct configuration's warm-up aggregate against its serial reference once, outside measured runs. All runs are sequential. MPI comparison reuses the strong-scaling rows, so there are 65 timed rows: 20 strong, 20 weak, 5 serial and 20 OpenMP. Formal outputs: `results/phase2/{timings,pingpong,summary_strong,summary_weak,summary_comparison}.csv` and nine PNGs in `plots/phase2/`.

For standalone experiments, use distinct output paths, e.g.:

```sh
.venv/bin/python scripts/benchmark_mpi.py --experiments strong --output results/phase2/strong_only.csv
.venv/bin/python scripts/benchmark_mpi.py --experiments weak --output results/phase2/weak_only.csv
.venv/bin/python scripts/benchmark_mpi.py --experiments comparison --output results/phase2/comparison_only.csv
```

The comparison selection includes strong scaling, so use the combined command above to avoid duplicate MPI runs. To summarize a standalone run, pass `--input` and a distinct `--output-dir`; to plot it pass that directory to `--results` and a separate `--output-dir`. The runner refuses to overwrite existing timing CSVs, including partial runs. Move the old CSV aside or select a fresh `--output` before rerunning. Completed rows are flushed immediately; partial runs may lack a baseline and must not be treated as complete experiments.

## Timing and statistical definitions

- `wall_ms`: external `perf_counter` duration around the subprocess (includes launcher/startup, process termination and MPI finalization). Internal `end_to_end_ms`: application-reported duration through its timing endpoint; MPI includes measured initialization, but excludes final timing collection/reporting and finalization. Serial/OpenMP report their own internal start-through-writing interval. Their internal timers do not include process startup. Use external timings separately when comparing full process overhead.
- Summary runtime is the median; variability is sample standard deviation, minimum and maximum for internal and external runtime separately. Standard deviation is empty for one repetition.
- Strong speedup: median MPI one-rank time divided by median MPI p-rank time. Strong efficiency: speedup divided by p. Weak efficiency: median one-rank weak runtime divided by median p-rank weak runtime. Serial-relative speedup uses the full-dataset serial median. These ratios use internal `end_to_end_ms` only. Efficiencies are fractions, not percentages; values are not clipped.
- Initialization and reduction fractions: median stage time divided by median internal runtime. MPI stage timers are independently maximized across ranks; do not sum them or treat reduction as pure network transfer. No initialization-excluded runtime is estimated.
- Ping-pong: 100 untimed warm-up and 1,000 timed round trips per message size; RTT is mean elapsed time per exchange, one-way latency is RTT/2, effective bandwidth is 2 × bytes / RTT / 1,000,000 (decimal MB/s). The 101,760-byte case approximates the aggregation payload; it is not a measurement of the collective itself.

## CPU placement and experimental limitations

- MPI ranks 1, 2 and 4 use `--map-by core --bind-to core`; eight ranks use `--map-by hwthread:HWTCPUS --bind-to hwthread`. Do not oversubscribe. For explicit overrides, pass e.g. `--mpi-launcher-args='--map-by core --bind-to core' --mpi-launcher-args-8='--map-by hwthread:HWTCPUS --bind-to hwthread'` (verify placement matches the target machine). The launcher and effective requested arguments are recorded in each row.
- OpenMP uses `local`, `static`, `OMP_DYNAMIC=FALSE`, `OMP_PROC_BIND=spread`, and `OMP_PLACES=cores` at 1, 2 and 4 threads, `OMP_PLACES=threads` at 8. Serial uses OS default placement. The CSV records the requested placement settings, not an independently verified CPU binding map.
- The target i7-7700HQ has four physical cores and eight logical threads. Eight workers use SMT, not eight physical cores. Keep the machine otherwise idle, on AC power, and with consistent power/thermal conditions. Warm-up does not clear OS file caches; repeated runs may benefit from cached data. Weak-scaling samples are approximately size-scaled; actual bytes and parsed records are recorded.
- These are single-node experiments, subject to memory bandwidth, cache, storage, SMT and MPI local transport effects. They do not establish inter-node network performance.

## Performance analysis

All formal measurements were collected on a single 4-core / 8-thread Intel Core i7-7700HQ machine (2.80 GHz base, 3.80 GHz max, 6 MiB shared L3, 15 GiB RAM) running Linux with Open MPI 5.0.11 and GCC 16.2.1 (`results/phase2/environment.txt`). Every configuration was executed five times after one untimed warm-up, and comparisons use median `end_to_end_ms`.

### 1. Strong-scaling results

Adding MPI processes improves end-to-end runtime up to the physical core count (`p = 4`), after which performance degrades at `p = 8` (`results/phase2/summary_strong.csv`, `plots/phase2/strong_runtime.png`, `plots/phase2/strong_speedup.png`, `plots/phase2/strong_efficiency.png`):

| Processes (`p`) | Median `end_to_end_ms` | `init_ms` (% of total) | `parse_ms` | `read_ms` | `reduction_ms` | Strong speedup | Strong efficiency |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 3,918.05 | 1,097.31 (28.0%) | 2,450.24 | 178.01 | 0.060 | 1.00× | 100.0% |
| 2 | 2,686.79 | 1,174.75 (43.7%) | 1,252.13 | 152.80 | 0.110 | 1.46× | 72.9% |
| 4 | 2,359.94 | 1,323.79 (56.1%) | 705.00 | 226.45 | 0.664 | 1.66× | 41.5% |
| 8 | 2,695.72 | 1,638.78 (60.8%) | 701.03 | 245.31 | 0.648 | 1.45× | 18.2% |

While the compute-heavy `parse_ms` phase scales well across physical cores—dropping from 2,450.24 ms at `p = 1` to 1,252.13 ms at `p = 2` (1.96×) and 705.00 ms at `p = 4` (3.48×)—end-to-end speedup peaks at only **1.66×** (`41.5%` efficiency) at `p = 4` and regresses to **1.45×** (`18.2%` efficiency) at `p = 8`. By Amdahl's Law, `MPI_Init` acts as a non-parallelizable overhead that actually *grows* with rank count (from 1,097 ms to 1,639 ms), capping end-to-end scaling even when parsing scales nearly linearly on physical cores.

### 2. Weak-scaling results

Under weak scaling (~32 MB / ~2.96 M trips per process, from `taxi_32mb.csv` at `p = 1` to `taxi_256mb.csv` at `p = 8`), ideal scaling would keep runtime constant. Instead, median `end_to_end_ms` increases monotonically (`results/phase2/summary_weak.csv`, `plots/phase2/weak_runtime.png`, `plots/phase2/weak_efficiency.png`):

| Processes (`p`) | Dataset | Median `end_to_end_ms` | `init_ms` (% of total) | `read_ms` | `parse_ms` | Weak efficiency |
|---:|---|---:|---:|---:|---:|---:|
| 1 | `taxi_32mb.csv` | 1,266.38 | 1,094.96 (86.5%) | 10.24 | 145.38 | 100.0% |
| 2 | `taxi_64mb.csv` | 1,368.85 | 1,172.79 (85.7%) | 18.29 | 158.22 | 92.5% |
| 4 | `taxi_128mb.csv` | 1,591.66 | 1,324.11 (83.2%) | 57.93 | 177.69 | 79.6% |
| 8 | `taxi_256mb.csv` | 2,184.19 | 1,641.13 (75.1%) | 122.95 | 355.73 | 58.0% |

MPI handles proportionally more data reasonably well up to 4 physical cores (`79.6%` weak efficiency), where the runtime increase (+325 ms vs. `p = 1`) comes mainly from `init_ms` (+229 ms) and `read_ms` (+48 ms). At `p = 8`, however, weak efficiency drops sharply to **58.0%**: `init_ms` rises another 317 ms, `read_ms` more than doubles (57.93 ms → 122.95 ms), and `parse_ms` doubles (177.69 ms → 355.73 ms) because all 8 ranks share 4 physical cores and a single node's memory/I/O subsystem.

### 3. MPI vs. OpenMP vs. Sequential

On the full 536 MB dataset (`results/phase2/summary_comparison.csv`, `plots/phase2/implementation_runtime.png`), **OpenMP (`local`, `static`) is the fastest implementation at every worker count**, and MPI only beats the Sequential baseline at `p = 4`:

| Workers (`p`) | Sequential (ms) | OpenMP (ms) | OpenMP speedup vs. Serial | MPI (ms) | MPI speedup vs. Serial |
|---:|---:|---:|---:|---:|---:|
| 1 | 2,660.83 | 2,604.37 | 1.02× | 3,918.05 | 0.68× |
| 2 | — | 1,498.52 | 1.78× | 2,686.79 | 0.99× |
| 4 | — | 914.51 | 2.91× | 2,359.94 | 1.13× |
| 8 | — | 911.68 | 2.92× | 2,695.72 | 0.99× |

Why OpenMP outperforms MPI on a single node:
1. **No multi-process initialization overhead:** OpenMP spawns lightweight threads inside one process (`p = 4` takes 914.51 ms total), whereas MPI spends 1,097–1,639 ms in `MPI_Init` alone—longer than OpenMP's entire execution time at 4 or 8 threads.
2. **Shared-memory aggregation without replication/IPC:** OpenMP threads read from a single shared input buffer (`read_ms` stays ~172–173 ms) and merge thread-local tables in memory. MPI allocates separate process address spaces, performs collective file reads (`MPI_File_read_at_all`), and synchronizes across processes.
3. **Comparable compute once initialized:** At `p = 4`, MPI's `parse_ms` (705.00 ms) and `aggregation_ms` (45.96 ms) are close to OpenMP's `parse_ms` (642.04 ms) and `aggregation_ms` (92.34 ms). MPI's disadvantage on one node is overwhelmingly startup and I/O contention, not computation.

### 4. Communication overhead

Actual MPI message-passing overhead during the analytics pipeline is **negligible** (`results/phase2/summary_strong.csv`, `plots/phase2/mpi_stage_timings.png`):
- `reduction_ms` (`MPI_Reduce` of the 6,360-bin counts and distance sums) takes **0.060 ms** at `p = 1`, **0.110 ms** at `p = 2`, **0.664 ms** at `p = 4`, and **0.648 ms** at `p = 8`—accounting for at most **0.028%** of `end_to_end_ms`.
- `zone_range_ms` (two `MPI_Allreduce` calls for min/max zone IDs plus local scan) takes **45.9–66.6 ms**, dominated by the local vector scan rather than the 4-byte collective communication.
- `open_partition_ms` (header check, newline alignment via `MPI_File_read_at`, and `MPI_Send`/`MPI_Recv` of partition bounds) takes **0.56–1.17 ms**.

In contrast, `init_ms` (`MPI_Init`) consumes **28.0% to 60.8%** of `end_to_end_ms` in strong scaling (and **75.1% to 86.5%** in weak scaling), making process/runtime initialization—not data exchange—the dominant MPI overhead on a single node.

### 5. Bottlenecks at 8 processes

Performance degrades at `p = 8` in both strong scaling (2,359.94 ms → 2,695.72 ms) and weak scaling (58.0% efficiency) for four reasons:
1. **SMT instead of physical cores:** The i7-7700HQ has 4 physical cores and 8 hardware threads. Going from 4 to 8 ranks oversubscribes physical execution units via SMT, so `parse_ms` stops scaling in strong scaling (705.00 ms → 701.03 ms) and doubles in weak scaling (177.69 ms → 355.73 ms).
2. **Rising `MPI_Init` cost:** `init_ms` increases from 1,323.79 ms at `p = 4` to 1,638.78 ms at `p = 8` (+315 ms), immediately wiping out any minor compute gains.
3. **Shared memory-bandwidth and I/O contention:** Eight concurrent processes performing `MPI_File_read_at_all` and allocating independent parse buffers contend for the same 6 MiB L3 cache, DRAM channels, and OS page cache, pushing `read_ms` from 226.45 ms to 245.31 ms (strong) and 57.93 ms to 122.95 ms (weak).
4. **Finalization/barrier and write-stage overhead:** `writing_ms` nearly doubles at `p = 8` (8.12 ms → 15.56 ms), reflecting OS scheduling contention across 8 active ranks.

### 6. Ping-pong latency and bandwidth

The point-to-point ping-pong benchmark (`results/phase2/pingpong.csv`, 1,000 timed round-trips between 2 pinned ranks, `plots/phase2/pingpong_rtt.png`, `plots/phase2/pingpong_bandwidth.png`) clearly separates the intra-node transport regimes:
- **Latency-dominated region (1 B – 1,024 B):** Round-trip time (RTT) stays nearly flat under 1 µs—**0.46 µs** at 1 B (0.23 µs one-way), **0.50 µs** at 64 B, and **0.93 µs** at 1,024 B—so effective bandwidth scales almost linearly with message size (4.3 MB/s → 2,213 MB/s).
- **Protocol transition (4,096 B):** At 4 KiB, RTT jumps from 0.93 µs to **4.25 µs** (bandwidth dips to 1,928 MB/s), marking the switch from eager/inline short-message transfer to larger-buffer shared-memory staging.
- **Bandwidth-dominated region (16 KiB – 1 MiB):** Effective bandwidth climbs steadily from 4,895 MB/s (16 KiB) to 10,206 MB/s (64 KiB), 14,066 MB/s (256 KiB), and peaks at **15,652 MB/s** (~15.65 GB/s, RTT = 133.98 µs) at 1 MiB, reflecting single-node DRAM/shared-memory copy throughput. At 4 MiB (exceeding per-core L2 and approaching the 6 MiB shared L3), cache eviction drops bandwidth to **9,416 MB/s** (RTT = 890.86 µs).
- **Application relevance:** `mpi_taxi` reduces 6,360 bins of `(uint64_t count, double sum)`, roughly **101,760 bytes** per rank. At 101,760 B, ping-pong measures **17.32 µs RTT** (8.66 µs one-way) and **11,752 MB/s**. This sub-millisecond transfer cost explains why `reduction_ms` remains under **0.7 ms** even at 8 ranks and why communication is not the bottleneck in single-node runs.


## Correctness run script and multi-node hostfile

`scripts/run_mpi.sh [input] [hostfile]` runs `mpi_taxi` at 1, 2, 4 and 8 ranks, prints each `mpirun` command, and checks every output against `serial` with `tests/validate_results.py`. Outputs go to `results/phase2/runs/` (git-ignored).

- Single node: ranks use `--map-by core --bind-to core`. If there are more ranks than cores, the script switches to `--oversubscribe --bind-to none` and warns that timings are not meaningful.
- Multi-node: copy `hostfile.example` to `hostfile`, list your nodes, and pass it as the second argument. Ranks are then placed with `--map-by node`. Every node needs Open MPI, the build, and the dataset at the same path.
- As root in a container, Open MPI also needs `OMPI_ALLOW_RUN_AS_ROOT=1 OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1`.

### Linux verification (cloud container)

Ubuntu 24.04, Open MPI 4.1.6, 4 cores: all 6 CTest tests passed (`analytics_synthetic`, `results_validation`, `thread_pool_sample`, `preprocessing_synthetic`, `benchmark_smoke`, `mpi_synthetic`). `mpi_synthetic` passed at 1, 2, 4 and 8 ranks; 8 ranks used the test's `--oversubscribe` retry. `run_mpi.sh` was tested on the 10k sample at 1/2/4/8 ranks and with a localhost hostfile. Smoke runs produced the expected 7 timing rows, 13 ping-pong rows, 3 summary CSVs and 9 plots. The committed `results/phase2/ctest_report.txt` predates the launcher fix.

Still to run on real hardware: a 2+ node hostfile run, `run_mpi.sh` on the full 536 MB dataset, and the 8-rank timings, which were measured on a 4-core / 8-thread machine (so 8 ranks shared physical cores).
