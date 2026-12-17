#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
cd "$(dirname "$0")/../.."
bin=build/phase3
core=phase3/core
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
header=pickup_zone_id,hour_of_day,trip_distance
result=pickup_zone_id,hour_of_day,trip_count,total_distance,average_distance

for stage in mapper combiner reducer; do
    "$bin/$stage" </dev/null > "$tmp/out"
    test ! -s "$tmp/out"
done
printf '%s\r\n\r\n%s\n' "$header" "$header" > "$tmp/headers"
bash "$core/local.sh" "$tmp/headers" "$tmp/out"
diff -u <(echo "$result") "$tmp/out"

# A split starts with data and ends without a newline.
printf '02,03,1.25\r\n%s\r\n2,3,2.5' "$header" | "$bin/mapper" > "$tmp/map"
diff -u <(printf '2,3\t1,1.25\n2,3\t1,2.5\n') "$tmp/map"
"$bin/reducer" < "$tmp/map" > "$tmp/out"
diff -u <(echo '2,3,2,3.7500000000,1.8750000000') "$tmp/out"

for bad in 'broken' '1,24,1' '1,0,nan' '1,0,0' "$header "; do
    printf '1,0,1\n%s\n' "$bad" > "$tmp/bad"
    if bash "$core/local.sh" "$tmp/bad" "$tmp/out" 2>"$tmp/error"; then
        echo "Accepted malformed input: $bad" >&2
        exit 1
    fi
    grep -q 'mapper: line 2:' "$tmp/error"
    grep -qxF '2,3,2,3.7500000000,1.8750000000' "$tmp/out"
done
for stage in combiner reducer; do
    if printf '2,3\t0,1\n' | "$bin/$stage" > "$tmp/out" 2>"$tmp/error"; then
        echo "$stage accepted zero count" >&2
        exit 1
    fi
    grep -q "$stage: line 1:" "$tmp/error"
done

printf '10,1,1,3,3\t\n2,11,1,1,1\n2,2,1,2,2\t\r\n2,2,1,2,2\n' |
    bash "$core/normalize.sh" > "$tmp/out"
printf '%s\n' "$result" 2,2,1,2,2 2,2,1,2,2 2,11,1,1,1 10,1,1,3,3 > "$tmp/expected"
diff -u "$tmp/expected" "$tmp/out"

# Keep enough digits even before reduction rounds the final CSV.
printf '2,3,1.2345678901234567\n' | "$bin/mapper" | "$bin/combiner" > "$tmp/out"
diff -u <(printf '2,3\t1,1.2345678901234567\n') "$tmp/out"

check_pipeline() {
    local input=$1 parts
    parts=$(mktemp -d "$tmp/parts.XXXXXX")
    build/serial --input "$input" --output "$tmp/ref" | sed -n '1,2p'
    bash "$core/local.sh" "$input" "$tmp/direct"
    python3 tests/validate_results.py "$tmp/ref" "$tmp/direct"

    # Combine separate partitions so a key can have unequal partial counts.
    "$bin/mapper" < "$input" | split -l 3000 - "$parts/part-"
    for part in "$parts"/part-*; do
        sort "$part" | "$bin/combiner"
    done | sort > "$tmp/once"
    "$bin/combiner" < "$tmp/once" > "$tmp/twice"
    for mode in once twice; do
        "$bin/reducer" < "$tmp/$mode" | bash "$core/normalize.sh" > "$tmp/out"
        python3 tests/validate_results.py "$tmp/ref" "$tmp/out"
    done
}

printf '%s\n' "$header" 10,2,0.123456789012345 2,0,4 10,2,1.345678912345 10,2,3 > "$tmp/small"
check_pipeline "$tmp/small"
check_pipeline data/sample/taxi_sample_10k.csv
awk -F, 'NR>1 { trips += $3 } END { exit !(NR == 1814 && trips == 10000) }' "$tmp/direct"
echo "All streaming checks passed"
