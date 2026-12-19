# Hadoop cluster, launcher and failure test

This directory holds the Hadoop Streaming job launcher used by the benchmark
and extension scripts. It also holds the HDFS staging script, the controlled
worker-loss test and a disposable Docker cluster for use when the course VM
cannot provide several workers. Run every command from the repository root
with Bash on Linux or WSL2.

| Script | Arguments | What it does |
|---|---|---|
| `submit.sh` | `HDFS_INPUT HDFS_OUTPUT off\|on` | Blocking Streaming job, combiner only for `on`, fixed reducer count. Exits with the job status and keeps the client log and job ID. |
| `hdfs.sh` | `CSV HDFS_INPUT` | Uploads a separate copy and records the requested and actual replicas, block IDs and the DataNodes holding each block. |
| `failure.sh` | `HDFS_INPUT HDFS_OUTPUT WORKER` | Kills one worker while a job runs a task on it and records YARN retries and HDFS repair. Then restarts the worker. **Use on an isolated cluster only.** |
| `lib.sh` | (sourced) | Client prefix, block table and snapshot helpers. |

Evidence goes to the ignored folder `phase3/work/cluster/`. It contains host
names and addresses, so do not commit it.

## Cluster

`compose.yaml` starts the image `apache/hadoop:3.4.1` (override with
`HADOOP_IMAGE`). It has the following containers.

- `namenode` (HDFS master), `resourcemanager` (YARN master) and
  `historyserver` (MapReduce JobHistory).
- `worker1`, `worker2` and `worker3`, each running a DataNode and a NodeManager.
  Stopping one container removes a whole worker host.
- `client`, with the repository mounted read-only at `/repo`. The scripts run
  every Hadoop command here.

Settings are in `hadoop.env`. The cluster default replication is 1. Each
NodeManager offers 3 GiB and 2 vcores. Failure detection is shortened to fit
a test slot. YARN marks a silent NodeManager LOST after 60 s and HDFS declares
a DataNode dead after 60 s. The defaults are about 10 minutes. Report these
values together with the failure results.

Requirements are Docker Engine with Compose v2 and about 8 GiB of free memory.

```bash
docker compose -f phase3/cluster/compose.yaml up -d
export HADOOP_EXEC="docker compose -f phase3/cluster/compose.yaml exec -T client"
$HADOOP_EXEC hadoop version
$HADOOP_EXEC hdfs getconf -confKey fs.defaultFS
$HADOOP_EXEC hdfs dfsadmin -report          # expect 3 live DataNodes
$HADOOP_EXEC yarn node -list                # expect worker1-3 RUNNING
```

Web UIs are at <http://localhost:9870> (NameNode), <http://localhost:8088>
(ResourceManager) and <http://localhost:19888> (JobHistory). Stop the cluster
with `docker compose -f phase3/cluster/compose.yaml down`. This discards HDFS.

The image runs Hadoop 3.4.1 on OpenJDK 1.8.0_212.

### Hosts with about 4 GiB free

`compose.small.yaml` overrides the memory settings for a small host such as
Google Cloud Shell (2 vCPUs, 8 GB). Each NodeManager offers 768 MiB, so it
runs one 512 MiB container at a time, and each container has a memory limit.
Pass both files to every compose command:

```bash
C='-f phase3/cluster/compose.yaml -f phase3/cluster/compose.small.yaml'
docker compose $C up -d
export HADOOP_EXEC="docker compose $C exec -T client"
```

With one slot per worker, the ApplicationMaster takes a whole worker. If it
lands on the worker that `failure.sh` targets, no task runs there and the test
stops without killing anything. Kill the application, remove its output
directory and run the test again.

When you run `docker compose exec` by hand in an interactive shell, under
`timeout` or with `&`, redirect stdin from `/dev/null`. Otherwise the shell
stops the job when it reads the terminal. The scripts already run without a
terminal.

On the course VM, or any machine with a Hadoop client on `PATH`, leave
`HADOOP_EXEC` unset. On a VM, run `failure.sh` only if you own the workers.
Pass `WORKER_STOP` and `WORKER_START` as shown below.

## Binaries

The Streaming tasks run the C++ programs on the workers. The worker image may
have an older C library than the build host. Build static executables in a
separate tree. `submit.sh` uses `build-static/phase3` when it exists.

```bash
cmake -S . -B build-static -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_EXE_LINKER_FLAGS=-static -DCMAKE_DISABLE_FIND_PACKAGE_MPI=ON
cmake --build build-static --target mapper reducer combiner zone_mapper zone_reducer -j 4
```

`submit.sh` first runs the mapper on the client, which uses the worker image.
If the binary cannot load there, the script stops before submitting. Set
`BIN_DIR` to use another directory.

## Running jobs

```bash
export BASE=/user/crazy-taxi/sw401 RUN=$(date +%Y%m%d-%H%M%S)
$HADOOP_EXEC hdfs dfs -mkdir -p "$BASE/input" "$BASE/jobs"
$HADOOP_EXEC hdfs dfs -put data/sample/taxi_sample_10k.csv "$BASE/input/smoke.csv"
bash phase3/cluster/submit.sh "$BASE/input/smoke.csv" "$BASE/jobs/smoke-$RUN" off
set -o pipefail
$HADOOP_EXEC hdfs dfs -cat "$BASE/jobs/smoke-$RUN/part-*" |
    bash phase3/core/normalize.sh > phase3/work/cluster/smoke.csv
bash phase3/check.sh phase3/work/cluster/smoke.csv      # results match
```

`submit.sh` options are set through environment variables.

- `REDUCERS` sets the reducer count. The default is 4. Keep it the same for
  every compared run.
- `JOB_OPTS` adds generic options, for example
  `-D mapreduce.input.fileinputformat.split.maxsize=67108864` for more map tasks.
- `STREAMING_JAR` sets the jar path when it cannot be found automatically.
- `LOG_DIR` changes the log folder. The default is `phase3/work/cluster/logs/`.
  The client log, with all counters, goes to `<output-name>.log`. The
  application ID, job ID and exit status go to `<output-name>.id`.

Reducer part files end each row with a tab because Streaming writes an empty
value. `normalize.sh` removes it.

## Storage and replication

```bash
F="$BASE/jobs/storage-$RUN.csv"
bash phase3/cluster/hdfs.sh phase3/work/input/full.csv "$F"         # replication 1
$HADOOP_EXEC hdfs dfs -setrep -w 2 "$F"
SNAPSHOT_ONLY=1 bash phase3/cluster/hdfs.sh phase3/work/input/full.csv "$F"
bash phase3/cluster/submit.sh "$F" "$BASE/jobs/healthy-$RUN" off
```

Each snapshot writes `.ls`, `.stat`, `.fsck`, `.report` and a readable `.txt`.
The `.txt` file lists `block live_replicas datanodes` and the fsck summary.
`REPLICATION` and `BLOCK_SIZE` control the upload. The script refuses to
request more replicas than there are live DataNodes. `-setrep -w` waits for
the copies, so never ask for more copies than hosts.

## Worker-loss test

Use the replication-2 copy so that a surviving spare worker can receive the
replacement block. Save the healthy output first, then run the test.

```bash
$HADOOP_EXEC hdfs dfs -cat "$BASE/jobs/healthy-$RUN/part-*" |
    bash phase3/core/normalize.sh > phase3/work/cluster/healthy.csv
WORKER=worker2
HEALTHY_CSV=phase3/work/cluster/healthy.csv \
    bash phase3/cluster/failure.sh "$F" "$BASE/jobs/failure-$RUN" "$WORKER"
```

The script works through these steps.

1. Check that the worker is a RUNNING NodeManager and a live DataNode. Refuse
   master or client names. Record block placement in `before.txt`.
2. Start a combiner-off job and wait until a task container, not the
   ApplicationMaster, runs on the worker.
3. Kill the worker with `docker compose kill`, which stops the DataNode and
   NodeManager together.
4. Every `POLL` seconds (default 5), append the YARN node state, live and dead
   DataNodes and the container list to `offline.txt`. The timeline records
   when YARN marks the node LOST, when the NameNode declares the DataNode dead
   (`during.txt`) and when fsck reports no under-replicated blocks
   (`repaired.txt`).
5. After the job ends, save `mapred job -history all` to `history.txt`, with
   the failed and killed attempts and their hosts listed in `attempts.txt`.
6. Restart the worker and wait until it rejoins YARN and HDFS. Record
   `restored.txt`.
7. Compare the recovered output with `HEALTHY_CSV` in `validation.txt`.

The worker is restarted on any error or Ctrl-C. Everything for one run is in
`phase3/work/cluster/failure-<time>/`, and `timeline.txt` is the summary.
YARN task retries and NameNode block repair are separate mechanisms. The
timeline records them as separate events.

If the job finishes before a task reaches the worker, add map tasks. Use
`JOB_OPTS="-D mapreduce.input.fileinputformat.split.maxsize=33554432"` or a
smaller `BLOCK_SIZE` when staging. If HDFS has not repaired the file within
`REPAIR_WAIT` seconds (default 600) after the job ends, the timeline says so.
Record that result as it is.

On a VM cluster, replace the Docker commands. `{}` stands for the worker name.

```bash
WORKER_STOP='ssh {} "hdfs --daemon stop datanode; yarn --daemon stop nodemanager"' \
WORKER_START='ssh {} "hdfs --daemon start datanode; yarn --daemon start nodemanager"' \
    bash phase3/cluster/failure.sh "$F" "$BASE/jobs/failure-$RUN" "$WORKER"
```
