#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

if [[ $# != 2 || $1 -ef $2 || -d $2 ]]; then
    echo "Usage: $0 INPUT_CSV OUTPUT_CSV (distinct files)" >&2
    exit 2
fi
core=$(cd "$(dirname "$0")" && pwd)
bin="$core/../../build/phase3"
tmp=$(mktemp -- "$2.XXXXXX")
trap 'rm -f -- "$tmp"' EXIT

"$bin/mapper" < "$1" | sort -S 128M -s -t $'\t' -k1,1 |
    "$bin/reducer" | bash "$core/normalize.sh" > "$tmp"
mv -f -- "$tmp" "$2"
