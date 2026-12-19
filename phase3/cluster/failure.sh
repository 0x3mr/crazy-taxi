#!/usr/bin/env bash
# Usage: failure.sh HDFS_INPUT HDFS_OUTPUT WORKER
# Controlled worker-loss test for an ISOLATED, disposable cluster only.
#  1. records block placement and node state,
#  2. starts a combiner-off job and waits until WORKER runs one of its containers,
#  3. kills WORKER (DataNode and NodeManager together),
#  4. records YARN and HDFS state until the job ends and HDFS repairs the
#     lost replicas (or REPAIR_WAIT expires),
#  5. restarts WORKER, waits for it to rejoin and records the final state.
# The worker is restarted even if the script fails or is interrupted.
#
# Environment (all optional):
#   WORKER_STOP    command that kills the worker, {} is replaced by WORKER
#                  default: docker compose -f phase3/cluster/compose.yaml kill {}
#   WORKER_START   command that restarts it
#                  default: docker compose -f phase3/cluster/compose.yaml start {}
#   HEALTHY_CSV    normalized output of a healthy run, compared with the recovered output
#   POLL           seconds between snapshots, default 5
#   START_WAIT     seconds to wait for a container on WORKER, default 300
#   REPAIR_WAIT    seconds to wait for HDFS repair after the job ends, default 600
#   OUT_DIR        local evidence folder, default phase3/work/cluster/failure-<time>
#   HADOOP_EXEC    client command prefix, see lib.sh
# REDUCERS, BIN_DIR and JOB_OPTS are passed through to submit.sh.
set -euo pipefail
source "$(dirname "$0")/lib.sh"

if [[ $# != 3 ]]; then
    echo "Usage: $0 HDFS_INPUT HDFS_OUTPUT WORKER" >&2
    exit 2
fi
input=$1 output=$2 worker=$3
cd "$repo_root"

case $worker in
    ''|*namenode*|*resourcemanager*|*historyserver*|*client*|*master*)
        die "refusing to stop '$worker': only a worker may be stopped" ;;
esac
[[ $worker =~ ^[A-Za-z0-9._-]+$ ]] || die "unexpected worker name '$worker'"

compose="docker compose -f $cluster_dir/compose.yaml"
stop_cmd=${WORKER_STOP:-"$compose kill {}"}
start_cmd=${WORKER_START:-"$compose start {}"}
stop_cmd=${stop_cmd//\{\}/$worker}
start_cmd=${start_cmd//\{\}/$worker}
poll=${POLL:-5}
start_wait=${START_WAIT:-300}
repair_wait=${REPAIR_WAIT:-600}

out=${OUT_DIR:-$work_dir/failure-$(date +%Y%m%d-%H%M%S)}
mkdir -p "$out"
timeline="$out/timeline.txt"
event() { printf '%s %s\n' "$(stamp)" "$*" | tee -a "$timeline" >&2; }

# --- verify the target before touching anything --------------------------
hx yarn node -list -all > "$out/nodes-before.txt" 2>&1
hx hdfs dfsadmin -report > "$out/report-before.txt" 2>&1
# The node ID (host:port) of the running NodeManager. YARN keeps LOST entries
# from earlier runs under the same host name, so later checks use this ID.
nm_id=$(grep -Eo "^[[:space:]]*$worker(\.[^:]*)?:[0-9]+[[:space:]]+RUNNING" "$out/nodes-before.txt" |
    awk '{print $1}' | head -n 1)
[[ -n $nm_id ]] || die "$worker is not a RUNNING NodeManager (see $out/nodes-before.txt)"
grep -Eq "^Hostname: $worker(\.|$)" "$out/report-before.txt" ||
    die "$worker is not a live DataNode (see $out/report-before.txt)"
live=$(sed -n 's/^Live datanodes (\([0-9]*\)).*/\1/p' "$out/report-before.txt" | head -n 1)
(( ${live:-0} >= 2 )) || die "need at least two live DataNodes, found ${live:-0}"
hx hdfs dfs -test -e "$input" || die "input $input does not exist"

snapshot_blocks "$input" "$out/before"
if ! awk -v w="$worker" '{ n = split($3, h, ","); for (i = 1; i <= n; i++) if (h[i] == w || index(h[i], w ".") == 1) f = 1 } END { exit !f }' \
        <(grep '^blk_' "$out/before.txt"); then
    event "warning: $worker holds no replica of $input"
fi
event "target $worker verified: NodeManager RUNNING, DataNode live, $live live DataNodes"
event "stop command: $stop_cmd"
event "start command: $start_cmd"

stopped=0
restore() {
    local rc=$?
    if (( stopped )); then
        event "restoring $worker"
        eval "$start_cmd" >> "$out/restore-cmd.log" 2>&1 || event "restart command failed (see restore-cmd.log)"
        stopped=0
    fi
    [[ -n ${job_pid:-} ]] && kill -0 "$job_pid" 2>/dev/null && wait "$job_pid" 2>/dev/null || true
    exit "$rc"
}
trap restore EXIT
trap 'exit 130' INT TERM

# --- start the job -------------------------------------------------------
LOG_DIR="$out" bash "$cluster_dir/submit.sh" "$input" "$output" off > "$out/submit.out" 2>&1 &
job_pid=$!
event "job started (pid $job_pid) -> $output"

app=
for (( t = 0; t < start_wait; t += 2 )); do
    app=$(grep -o 'application_[0-9]*_[0-9]*' "$out/$(basename "$output").log" 2>/dev/null | head -n 1 || true)
    [[ -n $app ]] && break
    kill -0 "$job_pid" 2>/dev/null || die "job ended before an application id appeared (see $out/submit.out)"
    sleep 2
done
[[ -n $app ]] || die "no application id after ${start_wait}s"
event "application $app"

containers() {
    local attempt
    attempt=$(hx yarn applicationattempt -list "$app" 2>/dev/null | grep -o 'appattempt_[0-9_]*' | tail -n 1 || true)
    [[ -n $attempt ]] && hx yarn container -list "$attempt" 2>/dev/null | grep -o 'container_[0-9e_]*[[:space:]].*' || true
}

hit=
for (( t = 0; t < start_wait; t += 2 )); do
    kill -0 "$job_pid" 2>/dev/null || die "job finished before $worker ran a container; use a larger input, fewer slots or more splits"
    listing=$(containers)
    # Prefer a task container; container ..._000001 is the ApplicationMaster.
    hit=$(grep -E "[[:space:]]$worker(\.[^:]*)?:[0-9]+" <<< "$listing" | grep -v '_000001[[:space:]]' | head -n 1 || true)
    [[ -n $hit ]] && break
    sleep 2
done
[[ -n $hit ]] || die "no task container reached $worker within ${start_wait}s"
printf '%s\n' "$listing" > "$out/containers-before-stop.txt"
event "task container on $worker: $(awk '{print $1}' <<< "$hit")"
grep -E "[[:space:]]$worker(\.[^:]*)?:[0-9]+" <<< "$listing" | grep -q '_000001[[:space:]]' &&
    event "note: the ApplicationMaster also runs on $worker"

# --- inject the failure ----------------------------------------------------
event "stopping $worker"
stopped=1
eval "$stop_cmd" > "$out/stop-cmd.log" 2>&1 || die "stop command failed (see stop-cmd.log)"
event "$worker stopped"

nm_lost= dn_dead= repaired= job_done= n=0
offline="$out/offline.txt"
: > "$offline"
deadline=0
while :; do
    n=$((n + 1))
    nodes=$(hx yarn node -list -all 2>&1 || true)
    report=$(hx hdfs dfsadmin -report 2>&1 || true)
    {
        echo "=== snapshot $n $(stamp)"
        grep -E "$worker" <<< "$nodes" || echo "(no YARN entry for $worker)"
        grep -E '^Live datanodes|^Dead datanodes' <<< "$report" || true
        containers
    } >> "$offline"

    nm_state=$(awk -v id="$nm_id" '$1 == id {print $2; exit}' <<< "$nodes")
    if [[ -z $nm_lost ]] && [[ $nm_state =~ ^(LOST|UNHEALTHY|SHUTDOWN)$ ]]; then
        nm_lost=1; event "YARN marks $worker $nm_state"
    fi
    if [[ -z $dn_dead ]] && awk -v w="$worker" '/^Dead datanodes/{d=1} d && $1=="Hostname:" && index($2,w)==1 {f=1} END{exit !f}' <<< "$report"; then
        dn_dead=1; event "NameNode lists $worker as a dead DataNode"
        snapshot_blocks "$input" "$out/during"
        event "fsck after detection: $(grep -E 'Under-replicated' "$out/during.txt" | tr -s '[:space:]' ' ')"
    fi
    if [[ -n $dn_dead && -z $repaired ]]; then
        hx hdfs fsck "$input" > "$out/fsck-poll.txt" 2>&1 || true
        if grep -Eq 'Under-replicated blocks:[[:space:]]+0[[:space:]]' "$out/fsck-poll.txt" &&
           grep -Eq 'Missing blocks:[[:space:]]+0' "$out/fsck-poll.txt"; then
            repaired=1; event "HDFS repair complete: no under-replicated or missing blocks"
            snapshot_blocks "$input" "$out/repaired"
        fi
    fi
    if [[ -z $job_done ]] && ! kill -0 "$job_pid" 2>/dev/null; then
        set +e; wait "$job_pid"; job_status=$?; set -e
        job_done=1; event "job ended with status $job_status"
        deadline=$((SECONDS + repair_wait))
    fi
    if [[ -n $job_done ]]; then
        [[ -n $repaired ]] && break
        if (( SECONDS >= deadline )); then
            event "stopped waiting for HDFS repair after ${repair_wait}s (dead=${dn_dead:-no})"
            break
        fi
    fi
    sleep "$poll"
done

# --- job history ------------------------------------------------------------
job=$(sed -n 's/^job=//p' "$out/$(basename "$output").id" 2>/dev/null || true)
if [[ -n $job && $job != unknown ]]; then
    # The JobHistory server picks up a finished job's files after a short delay.
    for (( t = 0; ; t += poll )); do
        hx mapred job -history all "$job" > "$out/history.txt" 2>&1 && break
        # Hadoop 3.4.1's history viewer can stop with StringIndexOutOfBoundsException
        # (HostUtil.convertTrackerNameToHostName) while it lists killed attempts,
        # after it has printed the job summary; keep that partial output.
        grep -q '^Status:' "$out/history.txt" && break
        if (( t >= 120 )); then
            event "job history unavailable (is the JobHistory server running?)"
            break
        fi
        sleep "$poll"
    done
    grep -E 'attempt_|FAILED|KILLED' "$out/history.txt" > "$out/attempts.txt" 2>/dev/null || true
fi
hx yarn application -status "$app" > "$out/application.txt" 2>&1 || true

# --- restore the worker -----------------------------------------------------
event "restarting $worker"
eval "$start_cmd" > "$out/start-cmd.log" 2>&1 || die "start command failed (see start-cmd.log)"
stopped=0
for (( t = 0; t < 300; t += poll )); do
    nodes=$(hx yarn node -list -all 2>&1 || true)
    report=$(hx hdfs dfsadmin -report 2>&1 || true)
    if grep -Eq "^[[:space:]]*$worker(\.[^:]*)?:[0-9]+[[:space:]]+RUNNING" <<< "$nodes" &&
       awk -v w="$worker" '/^Live datanodes/{l=1} /^Dead datanodes/{l=0} l && $1=="Hostname:" && index($2,w)==1 {f=1} END{exit !f}' <<< "$report"; then
        event "$worker rejoined YARN and HDFS"
        break
    fi
    sleep "$poll"
done
hx yarn node -list -all > "$out/nodes-after.txt" 2>&1 || true
snapshot_blocks "$input" "$out/restored"
cp "$out/restored.txt" "$work_dir/restored.txt" 2>/dev/null || true
cp "$offline" "$work_dir/offline.txt" 2>/dev/null || true

# --- compare results ----------------------------------------------------------
if [[ ${job_status:-1} == 0 ]]; then
    hx hdfs dfs -cat "$output/part-*" | bash "$repo_root/phase3/core/normalize.sh" > "$out/recovered.csv"
    if [[ -n ${HEALTHY_CSV:-} ]]; then
        if python3 tests/validate_results.py "$HEALTHY_CSV" "$out/recovered.csv" > "$out/validation.txt" 2>&1; then
            event "recovered output matches $HEALTHY_CSV"
        else
            event "recovered output differs from $HEALTHY_CSV (see validation.txt)"
        fi
        cp "$out/validation.txt" "$work_dir/validation.txt"
    fi
fi
event "evidence in $out"
exit "${job_status:-1}"
