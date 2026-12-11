# Phase 2 – Scaling Across Nodes (MPI)

SW 401 Parallel and Distributed Systems, Fall 2025 – team Crazy Taxi

| Member | Role | Phase 2 work |
|---|---|---|
| Amr Abdelfattah | Parallelization Lead | `mpi_taxi`: MPI-IO partitioning, point-to-point and collective reductions |
| Momen Sanad | Performance Analyst | Ping-pong, strong/weak scaling, MPI vs OpenMP comparison, plots |
| Khalid Mohamed | Code Integrator / Tester | CMake MPI integration, MPI tests, `mpi_overlap` experiment |
| Abdelrahman Abdelrassoul | Documentation Coordinator | Topology/data-flow diagram, this report, README, demo video |

## 1. Problem and decomposition

The computation is the same as in Phase 1: for 47,316,745 cleaned 2025 NYC
yellow-taxi trips (536 MB CSV), count trips and sum distance per
(pickup zone, hour) group, then write the average distance per group.
There are 265 × 24 = 6,360 possible groups.

**Decomposition: 1-D block partition of the input file by bytes.** Every rank
opens the same CSV with MPI-IO and takes about `file_size / p` bytes. Each
internal boundary is moved forward to the next newline, so no record is split or
read twice. We chose this design for three reasons:

- Records are independent, so a block split needs no halo exchange.
- Each rank reads its own range, so rank 0 does not have to read and scatter
  536 MB. With `MPI_Scatter` the root's I/O would have been the bottleneck.
- The only data that needs to be combined is the fixed 6,360-bin table
  (6,360 × (8 B count + 8 B sum) ≈ 101,760 B per rank). That is tiny compared
  with the input, so a single reduction is enough.

**MPI operations used**

| Step | Call | Kind |
|---|---|---|
| Partition bounds after newline alignment | `MPI_File_read_at`, `MPI_Send` / `MPI_Recv` | point-to-point |
| Read own range | `MPI_File_read_at_all` | collective I/O |
| Global min/max zone, so all ranks use the same bins | `MPI_Allreduce` | collective |
| Combine counts and distance sums | `MPI_Reduce` to rank 0 | collective |
| Latency/bandwidth benchmark | `MPI_Send` / `MPI_Recv` ping-pong | point-to-point |
| Overlap experiment | `MPI_Isend` / `MPI_Irecv` / `MPI_Waitall` | non-blocking |

## 2. Topology and data flow

```mermaid
flowchart TD
    CSV["taxi_2025_clean.csv<br/>536 MB · 47.3 M trips<br/>(shared file)"]
    subgraph Node["Single node: i7-7700HQ, 4 cores / 8 HW threads, Open MPI 5.0.11 (shared-memory transport)"]
        R0["Rank 0<br/>bytes [0, N/p)"]
        R1["Rank 1<br/>bytes [N/p, 2N/p)"]
        R2["Rank 2<br/>…"]
        R3["Rank p-1<br/>bytes […, N)"]
    end
    CSV -- "MPI_File_read_at_all<br/>newline-aligned ranges" --> R0 & R1 & R2 & R3
    R1 & R2 & R3 -. "MPI_Send/Recv: partition bounds" .- R0
    R0 & R1 & R2 & R3 -- "parse + local 6,360-bin table" --> AR["MPI_Allreduce<br/>min/max zone"]
    AR --> RED["MPI_Reduce (SUM)<br/>counts[6360] + sums[6360] ≈ 100 KB/rank"]
    RED --> OUT["Rank 0 writes results CSV<br/>(identical to serial/OpenMP output)"]
```

All runs use one physical machine. Ranks are separate processes with separate
address spaces and talk through Open MPI's shared-memory transport. No
multi-node cluster was available, so these results do not cover network
latency between nodes (see §7).

Correctness: `tests/test_mpi.py` (CTest `mpi_synthetic`) runs `mpi_taxi` with
1, 2, 4 and 8 ranks on a synthetic input with uneven record lengths. It
compares every group against the serial output. `tests/validate_results.py`
checks the full-dataset warm-up run of each configuration against the serial
reference.

## 3. Experimental setup

Intel Core i7-7700HQ (4 cores / 8 threads, 6 MiB L3), 15 GiB RAM, Linux, GCC
16.2.1, Open MPI 5.0.11 (`results/phase2/environment.txt`). Each configuration
ran once untimed as a warm-up and then 5 timed runs. We report the median
internal `end_to_end_ms`. Ranks 1–4 are bound to cores. 8 ranks are bound to
hardware threads, so they use SMT and not 8 physical cores. Serial and OpenMP
were re-run on the same machine so the comparison is fair. The Phase 1
numbers were measured on a different (Windows) machine and are not used here.

## 4. Strong scaling (full 536 MB dataset)

![](../plots/phase2/strong_runtime.png)
![](../plots/phase2/strong_speedup.png)

| p | end-to-end (ms) | MPI_Init (ms, % of total) | parse (ms) | reduce (ms) | speedup | efficiency |
|--:|--:|--:|--:|--:|--:|--:|
| 1 | 3,918 | 1,097 (28%) | 2,450 | 0.06 | 1.00× | 100% |
| 2 | 2,687 | 1,175 (44%) | 1,252 | 0.11 | 1.46× | 73% |
| 4 | 2,360 | 1,324 (56%) | 705 | 0.66 | 1.66× | 42% |
| 8 | 2,696 | 1,639 (61%) | 701 | 0.65 | 1.45× | 18% |

Parsing alone scales almost linearly up to the physical core count
(3.48× at p = 4). End-to-end speedup is much lower because `MPI_Init` costs
1.1–1.6 s and gets slower as ranks are added. In Amdahl terms, this start-up
cost is a serial fraction that does not shrink with p. It grows with p.
p = 8 is slower than p = 4: parsing stops improving because two SMT threads
share each core, and `MPI_Init` takes 315 ms longer.

## 5. Weak scaling (~32 MB / ~2.96 M trips per rank)

![](../plots/phase2/weak_runtime.png)
![](../plots/phase2/weak_efficiency.png)

| p | dataset | end-to-end (ms) | MPI_Init (ms) | read (ms) | parse (ms) | weak efficiency |
|--:|--|--:|--:|--:|--:|--:|
| 1 | 32 MB | 1,266 | 1,095 | 10 | 145 | 100% |
| 2 | 64 MB | 1,369 | 1,173 | 18 | 158 | 93% |
| 4 | 128 MB | 1,592 | 1,324 | 58 | 178 | 80% |
| 8 | 256 MB | 2,184 | 1,641 | 123 | 356 | 58% |

Gustafson's view holds up to 4 ranks: 4× the data costs only 26% more time,
and most of that extra time is `MPI_Init`. At 8 ranks, parse time doubles
because of SMT, and read time doubles because all ranks share one memory bus
and one page cache.

## 6. Comparison with Sequential and OpenMP (same machine, full dataset)

![](../plots/phase2/implementation_runtime.png)

| workers | Sequential (ms) | OpenMP (ms) | MPI (ms) |
|--:|--:|--:|--:|
| 1 | 2,661 | 2,604 | 3,918 |
| 2 | – | 1,499 | 2,687 |
| 4 | – | 915 | 2,360 |
| 8 | – | 912 | 2,696 |

OpenMP is the fastest option on one node: 2.91× faster than serial at 4 threads,
against MPI's best of 1.13× at 4 ranks. Once start-up is excluded, the
computation itself is comparable. At p = 4, MPI parses in 705 ms and OpenMP in
642 ms. MPI loses on one node because of process start-up and because each
rank does its own I/O. Its advantage is that it can span several machines,
which OpenMP cannot.

## 7. Communication overheads

### 7.1 Latency vs bandwidth (ping-pong, 2 pinned ranks, 1,000 round trips)

![](../plots/phase2/pingpong_rtt.png)
![](../plots/phase2/pingpong_bandwidth.png)

- **Latency-dominated (1 B – 1 KiB):** round-trip time stays under 1 µs
  (0.46 µs at 1 B), so bandwidth grows almost linearly with message size.
- **Protocol switch (4 KiB):** round-trip time jumps to 4.25 µs. This is
  where Open MPI moves from the eager protocol to the larger-message protocol.
- **Bandwidth-dominated (16 KiB – 1 MiB):** effective bandwidth rises to a
  peak of about 15.7 GB/s at 1 MiB. At 4 MiB it drops to 9.4 GB/s as the
  message no longer fits in cache.
- **Our application:** each rank's 101,760 B reduction payload takes
  17.3 µs per round trip (11.8 GB/s). This matches the measured
  `MPI_Reduce` time of at most 0.66 ms, which is under 0.03% of runtime.

### 7.2 Communication/computation overlap (`MPI_Isend`/`MPI_Irecv`)

`mpi_overlap` sends a message with blocking calls and, separately, with
`MPI_Isend`/`MPI_Irecv`. In the non-blocking version it runs about 1 ms of
independent computation before `MPI_Waitall`. We tested messages from 101,760 B
(our reduction payload) to 16 MiB (`results/phase2/overlap_study*.csv`, three
repeats).

**Finding:** on one node the hidden communication time was within measurement
noise, and its sign changed between repeats (for example, at 16 MiB:
+0.02 ms, −0.43 ms and −1.94 ms). There are two reasons:

1. With the shared-memory transport, transferring the message is itself a
   memory copy. The copy only happens when the progress engine runs, which is
   inside `MPI_Waitall`. So nothing moves during the computation, and there is
   no network card to do the transfer in the background.
2. Our real reduction payload takes about 6 µs, while the run-to-run variation
   in the ~1 ms compute loop is larger than that. There is almost nothing to hide.

Overlap is therefore not worth adding to `mpi_taxi` on one node. It would
matter between nodes, where a 100 KB transfer takes tens of microseconds and
the network card can move data while the CPU computes.

### 7.3 Where the time goes

| Overhead | Cost | Share of end-to-end |
|---|---|---|
| `MPI_Init` (process/runtime start-up) | 1.1–1.6 s | 28–61% (strong), 75–87% (weak) |
| Global zone range (`MPI_Allreduce` + local scan) | 46–67 ms | ~2% |
| Partition bounds (`MPI_Send`/`MPI_Recv`) | 0.6–1.2 ms | <0.05% |
| `MPI_Reduce` of 6,360-bin table | 0.06–0.66 ms | <0.03% |

The data exchange itself is cheap. Start-up and shared-memory-bandwidth
contention dominate.

## 8. Reflection, limitations and next steps

- **Single node only.** No cluster or multi-container setup was available,
  so all MPI traffic went through shared memory. The next step is to run
  with a hostfile on 2 or more machines (or Docker containers) to measure
  real network latency and see whether overlap becomes useful.
- **Start-up dominates.** For a ~1–4 s job, `MPI_Init` decides the result.
  On larger inputs, or with start-up excluded, MPI would get close to OpenMP.
- **SMT limits.** p = 8 measures hyper-threads, not cores.
- **Hybrid MPI + OpenMP** (one rank per node, threads inside each rank) is the
  natural design for a real cluster and is a possible bonus extension.

## 9. Reproducing

See `README.md` (Phase 2 section) and `docs/phase2_performance.md` for the
exact `cmake`, `mpirun`, benchmark, summary and plot commands.
