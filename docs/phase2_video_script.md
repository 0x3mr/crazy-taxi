# Phase 2 demo video – 2-minute script

| Time | On screen | Narration |
|---|---|---|
| 0:00–0:15 | Title slide, team roles | "Crazy Taxi, Phase 2: we moved our taxi zone/hour analytics from OpenMP threads to MPI processes." |
| 0:15–0:35 | Data-flow diagram (report §2) | "Each rank reads its own newline-aligned slice of the 536 MB CSV with MPI-IO, builds a 6,360-bin table, and one MPI_Reduce of about 100 KB combines the results on rank 0." |
| 0:35–0:55 | Terminal: `mpirun -np 4 ./build/mpi_taxi --input ... --output ...`, then `ctest` | "The output matches serial and OpenMP. Our tests check this for 1, 2, 4 and 8 ranks." |
| 0:55–1:15 | Strong- and weak-scaling plots | "Parsing scales 3.5× on 4 cores, but end-to-end speedup is only 1.66× because MPI_Init takes over a second. Eight ranks only add hyper-threads, so they are slower." |
| 1:15–1:35 | Ping-pong plots | "Under 1 µs latency for small messages and about 15 GB/s peak bandwidth. Our 100 KB reduction costs microseconds, so communication is not the bottleneck." |
| 1:35–1:50 | Implementation runtime plot, overlap table | "On one node OpenMP wins. Overlap with Isend/Irecv hid nothing measurable, because shared-memory transfers only progress inside Wait." |
| 1:50–2:00 | Challenges slide | "Challenges: newline-safe partitioning, giving every rank the same bins, and having only a single node. Next: run across machines." |
