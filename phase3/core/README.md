# Taxi distance aggregation

The C++20 Streaming programs group cleaned taxi trips by pickup zone and hour.
Run these commands from the repository root on Linux with CMake, Bash, GNU
coreutils and Python 3.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
mkdir -p phase3/work/core
bash phase3/check.sh
bash phase3/core/local.sh data/sample/taxi_sample_10k.csv phase3/work/core/local.csv
bash phase3/check.sh phase3/work/core/local.csv
bash phase3/core/test.sh
```

## Stream contracts

- **Mapper** reads `pickup_zone_id,hour_of_day,trip_distance` CSV from stdin.
  It skips blank lines and exact headers anywhere, strips CR from CRLF and
  accepts headerless splits. It calls `taxi::parse_line` for each data row.
  Invalid input stops the task with a line number on stderr.
- **Shuffle** groups identical decimal keys. The mapper emits
  `zone,hour<TAB>1,distance` with a literal tab separating key and value.
- **Combiner** adds counts and sums for adjacent equal keys and emits
  `zone,hour<TAB>count,sum`. Intermediate doubles use round-trip precision.
  The combiner can run repeatedly or be omitted.
- **Reducer** uses the same grouped reader, holding only the current key,
  count, sum and input line. It flushes on key changes and at EOF, dividing
  the sum by the count once. Output is headerless
  `zone,hour,count,total_distance,average_distance` with ten decimal places.
  Invalid partial records and overflow fail the task.

The local script uses a stable C-locale key sort, runs the reducer without a
combiner and replaces the output only after successful normalization. Allow
temporary disk space for sorting large inputs. To normalize Hadoop part files
already copied locally, run

```bash
cat part-* | bash phase3/core/normalize.sh > phase3/work/core/merged.csv
```

Normalization strips trailing tabs, sorts numerically by zone and hour and
adds the serial header once. Duplicate keys remain visible to the validator.
The regression script compares direct and combined results against serial
using exact counts and the existing relative and absolute tolerances
(`1e-10` and `1e-9`). The sample contains 10,000 trips in 1,813 groups.
