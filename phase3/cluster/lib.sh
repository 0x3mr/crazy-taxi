# Shared helpers for the cluster scripts. Source from Bash, do not execute.
#
# HADOOP_EXEC, when set, prefixes every Hadoop client command. For the Docker
# cluster in this directory use
#   export HADOOP_EXEC="docker compose -f phase3/cluster/compose.yaml exec -T client"
# The client container mounts the repository at /repo and starts there, so
# relative paths from the repository root work on both sides.

cluster_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd "$cluster_dir/../.." && pwd)
work_dir="$repo_root/phase3/work/cluster"

# Run a Hadoop client command (hdfs, yarn, mapred, hadoop or a shell command).
hx() {
    if [[ -n ${HADOOP_EXEC:-} ]]; then
        # Word splitting of HADOOP_EXEC is intended.
        # shellcheck disable=SC2086
        $HADOOP_EXEC "$@"
    else
        "$@"
    fi
}

die() { echo "${0##*/}: $*" >&2; exit 1; }
note() { printf '%s %s\n' "$(date '+%H:%M:%S')" "$*" >&2; }
stamp() { date '+%Y-%m-%dT%H:%M:%S%z'; }

# Directory holding the Streaming executables. Prefer a static build because
# the worker image may ship an older glibc or libstdc++ than the build host.
stream_bin_dir() {
    if [[ -n ${BIN_DIR:-} ]]; then
        printf '%s\n' "$BIN_DIR"
    elif [[ -x build-static/phase3/mapper ]]; then
        printf '%s\n' build-static/phase3
    else
        printf '%s\n' build/phase3
    fi
}

# Print one line per block: block_id live_replicas host,host,...
# $1 is an fsck -files -blocks -locations listing, $2 a dfsadmin -report.
# Addresses are mapped to DataNode host names using the report.
block_table() {
    awk '
        FNR == NR {
            if ($1 == "Name:") { split($2, a, ":"); addr = a[1] }
            if ($1 == "Hostname:") host[addr] = $2
            next
        }
        /blk_[0-9]+/ {
            match($0, /blk_[0-9]+/); blk = substr($0, RSTART, RLENGTH)
            repl = "?"
            if (match($0, /[Ll]ive_repl=[0-9]+/) || match($0, /[Rr]epl=[0-9]+/)) {
                repl = substr($0, RSTART, RLENGTH); sub(/.*=/, "", repl)
            }
            hosts = ""; rest = $0
            while (match(rest, /DatanodeInfoWithStorage\[[^]:,]+:[0-9]+/)) {
                t = substr(rest, RSTART + 24, RLENGTH - 24)
                split(t, p, ":"); h = (p[1] in host) ? host[p[1]] : p[1]
                hosts = hosts (hosts == "" ? "" : ",") h
                rest = substr(rest, RSTART + RLENGTH)
            }
            print blk, repl, (hosts == "" ? "-" : hosts)
        }
    ' "$2" "$1"
}

# Capture fsck and the DataNode report for an HDFS path into PREFIX.fsck,
# PREFIX.report and a readable PREFIX.txt with the block table and summary.
snapshot_blocks() {
    local path=$1 prefix=$2
    hx hdfs fsck "$path" -files -blocks -locations > "$prefix.fsck" 2>&1 || true
    hx hdfs dfsadmin -report > "$prefix.report" 2>&1 || true
    {
        echo "# $(stamp) $path"
        echo "# block live_replicas datanodes"
        block_table "$prefix.fsck" "$prefix.report"
        grep -E 'Total blocks|Minimally replicated|Under-replicated|Mis-replicated|Missing blocks|Corrupt blocks|Default replication|Average block replication|Number of data-nodes|Status:' "$prefix.fsck" || true
        grep -E '^Live datanodes|^Dead datanodes' "$prefix.report" || true
    } > "$prefix.txt"
}
