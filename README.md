# Crazy Taxi

Crazy Taxi aggregates 2025 NYC TLC yellow taxi trips by pickup zone and local
hour. It reports trip counts, total miles and mean distance for each group.
The C++ versions use sequential processing, OpenMP, a thread pool and MPI.
[Hadoop Streaming support](phase3/README.md) is in development.

- Phase 1 report: [`report.pdf`](report.pdf) (source in `docs/report/`)
- Download instructions: [`data/README.md`](data/README.md)

## Repository layout

| path | contents |
|---|---|
| `preprocessing/` | Parquet → CSV cleaning, sample generation |
| `include/`, `src/` | shared analytics code, `serial`, `openmp`, `cache_test`, `false_sharing`, `mpi_taxi` |
| `scripts/` | build wrappers, benchmark runner, summary tables, plots, profiling |
| `tests/` | synthetic tests, result comparison, PyArrow cross-check |
| `data/` | download instructions and a 10k-row sample (full data is not committed) |
| `results/` | raw timings, summary tables, experiment logs, preprocessing statistics |
| `plots/` | figures used in the report |
| `phase3/` | Streaming build targets and experiment interfaces |
| `docs/` | Phase 0 proposal and report source |

## Requirements

- CMake ≥ 3.20 and a C++20 compiler with OpenMP (GCC 11+ recommended; we used
  MinGW-w64 GCC 13.2 from MSYS2 on Windows and GCC on Linux).
- MPI (optional for Phase 1; required to build `mpi_taxi` and run `mpi_synthetic`,
  e.g. Open MPI / MPICH on Linux or MS-MPI on Windows).
- Python ≥ 3.10 with the packages in `requirements.txt` (PyArrow, matplotlib, markdown).

```bash
python -m venv .venv
source .venv/bin/activate            # Windows: .venv\Scripts\activate
python -m pip install -r requirements.txt
```

## Build and test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
bash phase3/check.sh  # Linux
```

On Windows with MSYS2, add `-G Ninja -DCMAKE_CXX_COMPILER=g++` (or use
`scripts/build.ps1`). MinGW builds are linked statically, so the `.exe` files run
without the MSYS2 DLLs on `PATH`.

The tests use only synthetic data: hand-checked groups, 20k random trips run
through every strategy/schedule/thread count, malformed input with the expected
line number in the error, and the preprocessing rules on a small Parquet file.

## 1. Preprocessing

Download the twelve monthly files into `data/raw/` (see `data/README.md`), then:

```bash
python preprocessing/prepare_taxi.py          # -> data/processed/taxi_2025_clean.csv (+ .stats.json)
python preprocessing/generate_samples.py      # -> data/samples/taxi_100mb.csv, taxi_250mb.csv
```

Rules, applied in order (each dropped row is counted under its first failing rule):

| rule | dropped in 2025 |
|---|---|
| pickup timestamp missing | 0 |
| pickup not in 2025 | 29 |
| zone missing or outside 1..265 | 0 |
| distance missing / NaN / ≤ 0 | 1,402,958 |
| distance > 100 miles | 2,870 |
| exact duplicate row (10 trip fields) within a month | 0 |

| | records | size |
|---|---|---|
| before (12 Parquet files) | 48,722,602 | 829,973,299 B compressed, 1.29 GB uncompressed |
| after (CSV) | 47,316,745 | 536,349,586 B |
| 100 MB sample | 9,250,534 | 104,857,584 B |
| 250 MB sample | 23,126,336 | 262,144,884 B |

The cleaned CSV is only 536 MB because it keeps three columns, so the second
sample is 250 MB instead of 500 MB. The pickup hour is the stored local NYC
wall-clock hour. Full statistics: `results/preprocessing_stats.json`.

## 2. Running

```bash
./build/serial --input data/processed/taxi_2025_clean.csv --output results/serial.csv
./build/openmp --input data/processed/taxi_2025_clean.csv --output results/openmp.csv \
    --threads 8 --schedule static
```

`openmp` options:

| option | values | default |
|---|---|---|
| `--threads` | any positive number | 1 |
| `--schedule` | `static`, `dynamic`, `guided` (applied with `schedule(runtime)`) | `static` |
| `--chunk` | chunk size for the schedule, 0 = OpenMP default | 0 |
| `--strategy` | `local` (per-thread tables), `reduction` (array-section reduction), `atomic`, `critical`, `map` (per-thread `std::map`) | `local` |
| `--parse-tasks` | number of parse tasks, 0 = 8 per thread | 0 |

Both programs print `read_ms`, `parse_ms`, `aggregation_ms`, `writing_ms` and
`end_to_end_ms`.

Checking results:

```bash
python tests/validate_results.py results/serial.csv results/openmp.csv
python tests/crosscheck_pyarrow.py data/processed/taxi_2025_clean.csv results/serial.csv
```

Counts must match exactly; sums may differ in the last digits because the
parallel version adds in a different order.

## 3. Benchmarks, tables and plots

```bash
python scripts/benchmark.py --runs 5 --serial build/serial --openmp build/openmp
python scripts/summarize.py      # results/summary*.csv and results/summary.md
python scripts/plot_results.py   # plots/*.png
```

`benchmark.py` runs three experiments: thread scaling for every schedule on all
three dataset sizes, the five aggregation strategies on the 100 MB sample, and
chunk sizes 1/64/4096/65536 for each schedule on the full data. Every
configuration is repeated and the summary uses the median.

## 4. Memory hierarchy and profiling

```bash
./build/cache_test --input data/processed/taxi_2025_clean.csv > results/cache_test.txt
./build/false_sharing --input data/processed/taxi_2025_clean.csv > results/false_sharing.txt
```

`cache_test` sums the 47.3 M distances with strides 1…256 (every element is
still read once per pass) and compares the 16-byte `Trip` array (AoS) with a
packed `double` array (SoA). `false_sharing` updates per-thread counters that are
adjacent, padded to 64 bytes, or private with `reduction(+)`.

gprof (GCC/Clang):

```bash
cmake -S . -B build-gprof -DCMAKE_BUILD_TYPE=Release -DTAXI_GPROF=ON
cmake --build build-gprof
./build-gprof/serial --input data/samples/taxi_100mb.csv --output build-gprof/out.csv
gprof build-gprof/serial gmon.out > results/profiling/gprof_serial.txt
```

On Linux, hardware counters can be collected with
`perf stat -e cycles,instructions,cache-references,cache-misses ./build/cache_test --input ... --stride 1`
(repeat for other strides).

## Phase 2: MPI

Phase 2 adds distributed processing using MPI.

Each process reads a separate, newline-aligned portion of the cleaned taxi CSV. The processes aggregate their local records, then combine trip counts and distance totals using MPI.

Build:

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --parallel

Run with four processes:

    mpirun -np 4 ./build/mpi_taxi \
        --input data/processed/taxi_2025_clean.csv \
        --output results/mpi.csv

(On Open MPI when running more ranks than physical cores, add `--oversubscribe`. On MS-MPI, use `mpiexec -n 4`.)

`mpi_taxi` prints `init_ms`, `open_partition_ms`, `read_ms`, `parse_ms`, `zone_range_ms`, `aggregation_ms`, `reduction_ms`, `writing_ms`, and `end_to_end_ms` (use `--verbose` to log per-rank byte ranges).

Run the automated MPI tests:

    ctest --test-dir build --output-on-failure

The MPI program supports multiple processes on one computer. Multi-node execution can be configured separately.

Phase 2 report: [`docs/phase2_report.md`](docs/phase2_report.md) (diagram, scaling, communication analysis); video script: [`docs/phase2_video_script.md`](docs/phase2_video_script.md).

### C++ thread pool (fourth programming model)

    ./build/thread_pool --input data/processed/taxi_2025_clean.csv --output results/thread_pool.csv --threads 8

Checked against serial by CTest `thread_pool_sample` (1, 2, 4, 8 threads).

## Phase 3: Hadoop Streaming

Phase 3 runs the trip aggregation as a C++ Hadoop Streaming pipeline with HDFS
replication, combiner shuffle-traffic analysis, a second zone-totals MapReduce
job, and worker-failure recovery. See [`phase3/README.md`](phase3/README.md) for
stream contracts and reproduction order:

- **Core Streaming (`mapper`, `reducer`, `combiner`):** [`phase3/core/README.md`](phase3/core/README.md)
- **Hadoop cluster, HDFS staging, and failure recovery:** [`phase3/cluster/README.md`](phase3/cluster/README.md)
- **Cross-model benchmark runner:** [`phase3/bench/compare.sh`](phase3/bench/compare.sh)
- **Shuffle counters and zone-totals extension:** [`phase3/extension/README.md`](phase3/extension/README.md)

Quick local reproduction on Linux (after building from the repository root):

    bash phase3/check.sh
    bash phase3/core/test.sh
    bash phase3/extension/test.sh


### Phase 2 deliverables

- Report: [`docs/phase2_report.pdf`](docs/phase2_report.pdf) (source `docs/phase2_report.md`; diagram from `scripts/plot_phase2_diagram.py`)
- Demo video: [`phase2_demo.mp4`](phase2_demo.mp4) (regenerate with `python scripts/make_phase2_video.py`, Windows TTS + `imageio-ffmpeg`)
