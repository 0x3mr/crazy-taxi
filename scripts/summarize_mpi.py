#!/usr/bin/env python3
"""Summarize MPI performance using distinct experiment baselines."""
import argparse
import csv
import math
import statistics
from collections import defaultdict
from pathlib import Path

from benchmark_mpi import TIMES

META = ['mode', 'experiment', 'dataset', 'dataset_size_bytes', 'record_count',
        'implementation', 'worker_count', 'cpu_placement', 'strategy', 'schedule']
FIELDS = [*META, 'source_experiment', 'runs', 'median_wall_ms', 'stdev_wall_ms',
          'min_wall_ms', 'max_wall_ms', 'stdev_end_to_end_ms',
          'min_end_to_end_ms', 'max_end_to_end_ms', *[f'median_{k}' for k in TIMES],
          'strong_speedup', 'strong_efficiency', 'weak_efficiency',
          'serial_speedup', 'init_fraction', 'reduction_fraction']


def numbers(rows, key):
    raw = [r[key] for r in rows]
    if not any(raw):
        return []
    if not all(raw):
        raise ValueError(f'inconsistent availability of {key}')
    values = [float(x) for x in raw]
    if any(not math.isfinite(x) or x < 0 for x in values):
        raise ValueError(f'invalid {key}')
    return values


def summary(rows):
    result = {key: rows[0][key] for key in META}
    if any(any(r[key] != result[key] for key in META) for r in rows):
        raise ValueError(f'mixed configurations: {result}')
    result['worker_count'] = int(result['worker_count'])
    result['source_experiment'] = result['experiment']
    result['runs'] = len(rows)
    repetitions = [int(r['repetition']) for r in rows]
    if len(set(repetitions)) != len(rows):
        raise ValueError(f'duplicate repetitions: {result}')
    for key in ('wall_ms', *TIMES):
        vals = numbers(rows, key)
        result[f'median_{key}'] = statistics.median(vals) if vals else ''
        if key in ('wall_ms', 'end_to_end_ms'):
            if not vals or min(vals) <= 0:
                raise ValueError(f'missing or nonpositive {key}')
            result[f'stdev_{key}'] = statistics.stdev(vals) if len(vals) > 1 else ''
            result[f'min_{key}'] = min(vals)
            result[f'max_{key}'] = max(vals)
    if result['implementation'] == 'mpi':
        for stage in ('init', 'reduction'):
            result[f'{stage}_fraction'] = result[f'median_{stage}_ms'] / result['median_end_to_end_ms']
    return result


def analyze(rows):
    if not rows:
        raise ValueError('no completed measurements')
    modes = {r['mode'] for r in rows}
    if len(modes) != 1 or not modes <= {'smoke', 'formal'}:
        raise ValueError('do not mix smoke and formal measurements')
    groups = defaultdict(list)
    for r in rows:
        groups[(r['experiment'], r['implementation'], int(r['worker_count']), r['dataset'])].append(r)
    tables = {name: [] for name in ('strong', 'weak', 'comparison')}
    for group in groups.values():
        s = summary(group)
        tables[s['experiment']].append(s)
    strong, weak, comparison = (tables[x] for x in ('strong', 'weak', 'comparison'))

    def baseline(table, implementation):
        matches = [r for r in table if r['implementation'] == implementation and r['worker_count'] == 1]
        if len(matches) != 1:
            raise ValueError(f'expected one {implementation} baseline, found {len(matches)}')
        return matches[0]

    def same_dataset(a, b):
        if any(a[k] != b[k] for k in ('dataset', 'dataset_size_bytes', 'record_count')):
            raise ValueError('incompatible full-dataset measurements')

    if strong:
        base = baseline(strong, 'mpi')
        for r in strong:
            same_dataset(base, r)
            r['strong_speedup'] = base['median_end_to_end_ms'] / r['median_end_to_end_ms']
            r['strong_efficiency'] = r['strong_speedup'] / r['worker_count']
    if weak:
        base = baseline(weak, 'mpi')
        for r in weak:
            r['weak_efficiency'] = base['median_end_to_end_ms'] / r['median_end_to_end_ms']
    if comparison:
        base = baseline(comparison, 'serial')
        # Reuse measured strong-scaling rows, not additional MPI executions.
        for r in strong:
            copy = dict(r, experiment='comparison')
            copy.pop('strong_speedup', None)
            copy.pop('strong_efficiency', None)
            comparison.append(copy)
        for r in comparison:
            same_dataset(base, r)
            r['serial_speedup'] = base['median_end_to_end_ms'] / r['median_end_to_end_ms']
    for table in tables.values():
        table.sort(key=lambda r: (r['implementation'], r['worker_count']))
    return tables


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--input', type=Path)
    p.add_argument('--output-dir', type=Path)
    p.add_argument('--smoke', action='store_true')
    a = p.parse_args()
    default = Path('results/phase2/smoke' if a.smoke else 'results/phase2')
    with (a.input or default / 'timings.csv').open(newline='', encoding='utf-8') as f:
        rows = list(csv.DictReader(f))
    mode = 'smoke' if a.smoke else 'formal'
    if any(r['mode'] != mode for r in rows):
        p.error('input mode mismatch; use --smoke for smoke measurements')
    tables = analyze(rows)
    output = a.output_dir or default
    if a.smoke and output.resolve() == Path('results/phase2').resolve():
        p.error('smoke summaries must not use the formal directory')
    output.mkdir(parents=True, exist_ok=True)
    for name, table in tables.items():
        path = output / f'summary_{name}.csv'
        with path.open('w', newline='', encoding='utf-8') as f:
            w = csv.DictWriter(f, fieldnames=FIELDS)
            w.writeheader()
            w.writerows(table)
        print(f'Wrote {len(table)} rows to {path}')


if __name__ == '__main__':
    main()
