#!/usr/bin/env bash
# Usage: hdfs.sh CSV HDFS_INPUT
# Stages a separate copy of a local CSV in HDFS and records where its blocks
# live. Refuses to overwrite. Change replication afterwards with
#   hdfs dfs -setrep -w 2 HDFS_INPUT
# and run this script's snapshot again with SNAPSHOT_ONLY=1.
#
# Environment (all optional):
#   REPLICATION    replicas requested at upload, default 1
#   BLOCK_SIZE     HDFS block size in bytes for this file (default: cluster setting)
#   SNAPSHOT_ONLY  1 to skip the upload and only record the current placement
#   OUT_PREFIX     local prefix for the listings, default phase3/work/cluster/<name>-<time>
#   HADOOP_EXEC    client command prefix, see lib.sh
set -euo pipefail
source "$(dirname "$0")/lib.sh"

if [[ $# != 2 ]]; then
    echo "Usage: $0 CSV HDFS_INPUT" >&2
    exit 2
fi
csv=$1 target=$2
cd "$repo_root"
mkdir -p "$work_dir"
prefix=${OUT_PREFIX:-$work_dir/$(basename "$target" .csv)-$(date +%H%M%S)}

if [[ ${SNAPSHOT_ONLY:-0} != 1 ]]; then
    replication=${REPLICATION:-1}
    [[ -f $csv ]] || die "$csv is not a local file"
    if hx hdfs dfs -test -e "$target"; then
        die "$target already exists; choose a fresh path"
    fi
    live=$(hx hdfs dfsadmin -report 2>/dev/null | sed -n 's/^Live datanodes (\([0-9]*\)).*/\1/p' | head -n 1)
    if [[ -n $live ]] && (( replication > live )); then
        die "REPLICATION=$replication exceeds $live live DataNodes"
    fi
    opts=(-D "dfs.replication=$replication")
    [[ -n ${BLOCK_SIZE:-} ]] && opts+=(-D "dfs.blocksize=$BLOCK_SIZE")
    hx hdfs dfs -mkdir -p "$(dirname "$target")"
    note "uploading $csv ($(wc -c < "$csv") bytes) to $target with replication $replication"
    hx hdfs dfs "${opts[@]}" -put "$csv" "$target"
    local_bytes=$(wc -c < "$csv" | tr -d ' ')
    remote_bytes=$(hx hdfs dfs -stat %b "$target" | tr -d '\r')
    [[ $local_bytes == "$remote_bytes" ]] || die "size mismatch: local $local_bytes, HDFS $remote_bytes"
fi

hx hdfs dfs -ls "$target" > "$prefix.ls"
# %r requested replication, %o block size, %b bytes
hx hdfs dfs -stat 'replication=%r blocksize=%o bytes=%b' "$target" | tee "$prefix.stat"
snapshot_blocks "$target" "$prefix"
cat "$prefix.txt"
note "listings saved as $prefix.{ls,stat,fsck,report,txt}"
