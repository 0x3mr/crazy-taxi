#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

echo 'pickup_zone_id,hour_of_day,trip_count,total_distance,average_distance'
sed -E 's/\t*\r?$//' | sort -t, -k1,1n -k2,2n
