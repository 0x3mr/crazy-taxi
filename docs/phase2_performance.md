# Phase 2 performance experiments

Run from the repository root on `phase2/performance-analysis`. Use the existing Release build, datasets, Open MPI and `.venv`; no downloads or preprocessing are required.

## Build and smoke checks

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target mpi_pingpong
mpirun --map-by core --bind-to core -np 2 build/mpi_pingpong --warmup 2 --iterations 5 --output results/phase2/smoke/pingpong.csv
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
