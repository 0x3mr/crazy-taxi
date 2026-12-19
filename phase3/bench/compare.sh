#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/../cluster/lib.sh"
cd "$repo_root"
[[ $# == 2 ]] || die 'Usage: compare.sh LOCAL_DIR HDFS_DIR (use - for local-only)'
local_dir=$1; hdfs_dir=$2
workers=${WORKERS:-4}; repeats=${REPEATS:-3}
[[ $workers =~ ^[1-9][0-9]*$ && $repeats =~ ^[1-9][0-9]*$ ]] || die 'Invalid worker or repetition count'
read -r -a mpi_args <<< "${MPI_ARGS:-}"
run=$(mktemp -d phase3/work/bench/run-XXXXXXXX)
export LOG_DIR="$repo_root/$run/logs"
mkdir -p "$LOG_DIR"
printf 'dataset,bytes,model,workers,repetition,wall_ms\n' > "$run/timings.csv"
{ uname -a; lscpu; free -h; git rev-parse HEAD; mpirun --version; } > "$run/environment.txt"
echo "Results: $run"
for size in ${SIZES:-100 250 full}; do
  input="$local_dir/$size.csv"
  test -s "$input" || die "Missing or empty input: $input"
  bytes=$(stat -c %s "$input")
  sha256sum "$input" >> "$run/input_hashes.txt"
  ref="$run/$size-reference.csv"
  build/serial --input "$input" --output "$ref" --strategy dense > "$LOG_DIR/$size-reference.log"
  if [[ $hdfs_dir != - ]]; then
    remote="$hdfs_dir/$size.csv"
    remote_hash=$(hx hdfs dfs -cat "$remote" | sha256sum | cut -d' ' -f1)
    [[ $remote_hash == $(sha256sum "$input" | cut -d' ' -f1) ]] || die "HDFS input differs: $size"
  fi
  models=(serial openmp mpi)
  [[ $hdfs_dir == - ]] || models+=(hadoop)
  for ((rep=0;rep<=repeats;rep++)); do
    for model in "${models[@]}"; do
      name="$size-$model-$rep"; out="$run/$name.csv"; n=$workers
      case $model in
        serial) n=1; cmd=(build/serial --input "$input" --output "$out" --strategy dense);;
        openmp) cmd=(build/openmp --input "$input" --output "$out" --threads "$workers" --schedule static --strategy local);;
        mpi) cmd=(mpirun "${mpi_args[@]}" -np "$workers" build/mpi_taxi --input "$input" --output "$out");;
        hadoop) n=${REDUCERS:-4}; job="$hdfs_dir/bench-$(basename "$run")-$name"; cmd=(bash phase3/cluster/submit.sh "$remote" "$job" off);;
      esac
      start=$(date +%s%N)
      "${cmd[@]}" > "$LOG_DIR/$name.stdout" 2>&1
      end=$(date +%s%N)
      if [[ $model == hadoop ]]; then
        hx hdfs dfs -cat "$job/part-*" | bash phase3/core/normalize.sh > "$out"
      fi
      bash phase3/bench/validate.sh "$ref" "$out"
      if (( rep == 0 )); then
        echo "$name: warm-up passed"
        continue
      fi
      ms=$(awk -v ns="$((end-start))" 'BEGIN {printf "%.3f",ns/1000000}')
      printf '%s,%s,%s,%s,%s,%s\n' "$size" "$bytes" "$model" "$n" "$rep" "$ms" >> "$run/timings.csv"
      echo "$name: $ms ms"
    done
  done
done
