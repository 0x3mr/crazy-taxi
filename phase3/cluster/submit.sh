#!/usr/bin/env bash
# Usage: submit.sh HDFS_INPUT HDFS_OUTPUT off|on
# Runs one blocking Hadoop Streaming job with the phase3 mapper and reducer,
# adding the combiner only for "on". Exits with the job's status.
#
# Environment (all optional):
#   REDUCERS       fixed reducer count, default 4
#   BIN_DIR        directory with mapper/reducer/combiner (default build-static/phase3
#                  when present, else build/phase3)
#   STREAMING_JAR  path to hadoop-streaming-*.jar on the client
#   JOB_OPTS       extra generic options placed before the streaming options,
#                  for example "-D mapreduce.input.fileinputformat.split.maxsize=67108864"
#   LOG_DIR        where the client log and job ID go, default phase3/work/cluster/logs
#   HADOOP_EXEC    client command prefix, see lib.sh
set -euo pipefail
source "$(dirname "$0")/lib.sh"

if [[ $# != 3 || ( $3 != off && $3 != on ) ]]; then
    echo "Usage: $0 HDFS_INPUT HDFS_OUTPUT off|on" >&2
    exit 2
fi
input=$1 output=$2 mode=$3
reducers=${REDUCERS:-4}
[[ $reducers =~ ^[1-9][0-9]*$ ]] || die "REDUCERS must be a positive integer"
cd "$repo_root"

bin=$(stream_bin_dir)
programs=(mapper reducer)
[[ $mode == on ]] && programs+=(combiner)
files=()
for p in "${programs[@]}"; do
    [[ -x $bin/$p ]] || die "missing $bin/$p; build the phase3 targets first"
    files+=("$(hx readlink -f "$bin/$p" | tr -d '\r')")
done

# The client uses the same image as the workers, so a binary that runs here
# will also load on the NodeManagers.
if ! hx "${files[0]}" < /dev/null > /dev/null; then
    die "$bin/mapper does not run on the Hadoop client; build static binaries (see README)"
fi

jar=${STREAMING_JAR:-$(hx bash -c 'ls "${HADOOP_HOME:-/opt/hadoop}"/share/hadoop/tools/lib/hadoop-streaming-*.jar 2>/dev/null | head -n 1' | tr -d '\r')}
[[ -n $jar ]] || die "hadoop-streaming jar not found; set STREAMING_JAR"

hx hdfs dfs -test -e "$input" || die "input $input does not exist in HDFS"
if hx hdfs dfs -test -e "$output"; then
    die "output $output already exists; use a fresh path"
fi

log_dir=${LOG_DIR:-$work_dir/logs}
mkdir -p "$log_dir"
name=$(basename "$output")
log="$log_dir/$name.log"

stream_opts=(-mapper mapper -reducer reducer)
[[ $mode == on ]] && stream_opts+=(-combiner combiner)
files_csv=$(IFS=,; echo "${files[*]}")

# Generic options (-D, -files) must precede the streaming options.
# shellcheck disable=SC2206
extra=(${JOB_OPTS:-})
cmd=(hadoop jar "$jar"
    -D "mapreduce.job.name=crazy-taxi-$name-$mode"
    -D "mapreduce.job.reduces=$reducers"
    "${extra[@]}"
    -files "$files_csv"
    -input "$input" -output "$output"
    "${stream_opts[@]}")

{
    echo "# $(stamp) submit.sh $input $output $mode reducers=$reducers"
    echo "# jar=$jar bin=$bin"
} > "$log"
note "submitting $name (combiner $mode, $reducers reducers); log $log"

set +e
hx "${cmd[@]}" 2>&1 | tee -a "$log"
status=${PIPESTATUS[0]}
set -e

app=$(grep -o 'application_[0-9]*_[0-9]*' "$log" | head -n 1 || true)
job=$(grep -o 'job_[0-9]*_[0-9]*' "$log" | head -n 1 || true)
printf 'application=%s\njob=%s\nstatus=%s\nfinished=%s\n' \
    "${app:-unknown}" "${job:-unknown}" "$status" "$(stamp)" > "$log_dir/$name.id"

if [[ $status != 0 ]]; then
    note "job failed with status $status (${app:-no application id}); see $log"
    exit "$status"
fi
if ! hx hdfs dfs -test -e "$output/_SUCCESS"; then
    note "job returned 0 but $output/_SUCCESS is missing"
    exit 1
fi
note "done ${job:-?} -> $output"
