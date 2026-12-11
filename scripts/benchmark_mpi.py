#!/usr/bin/env python3
"""Sequential Phase 2 benchmarks; one CSV row per measured repetition."""
import argparse
import csv
import math
import os
import shlex
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BASE_TIMES = ['read_ms', 'parse_ms', 'aggregation_ms', 'writing_ms', 'end_to_end_ms']
MPI_TIMES = ['init_ms', 'open_partition_ms', 'zone_range_ms', 'reduction_ms']
TIMES = ['init_ms', 'open_partition_ms', 'read_ms', 'parse_ms', 'loading_ms',
         'zone_range_ms', 'aggregation_ms', 'reduction_ms', 'writing_ms', 'end_to_end_ms']
FIELDS = ['mode', 'experiment', 'dataset', 'dataset_size_bytes', 'record_count',
          'groups', 'implementation', 'worker_count', 'repetition', 'wall_ms',
          *TIMES, 'cpu_placement', 'strategy', 'schedule']


def execute(command, env=None):
    start = time.perf_counter()
    result = subprocess.run(list(map(str, command)), env=env, capture_output=True, text=True)
    wall_ms = (time.perf_counter() - start) * 1000
    if result.returncode:
        raise RuntimeError(f'command failed ({result.returncode}): {shlex.join(map(str, command))}\n'
                           f'{result.stdout}\n{result.stderr}')
    return result, wall_ms


def parse_metrics(stdout, implementation):
    values = {}
    for line in stdout.splitlines():
        key, sep, value = line.partition('=')
        if sep:
            values[key.strip()] = value.strip()
    required = {'records', 'groups', *BASE_TIMES}
    if implementation == 'mpi':
        required.update(['processes', 'file_bytes', *MPI_TIMES])
    else:
        required.add('loading_ms')
        if implementation == 'openmp':
            required.update(['threads', 'schedule', 'strategy'])
    missing = required - values.keys()
    if missing:
        raise RuntimeError(f'{implementation}: missing fields {sorted(missing)}\n{stdout}')
    for key in TIMES:
        if key in values:
            n = float(values[key])
            if not math.isfinite(n) or n < 0 or (key == 'end_to_end_ms' and n == 0):
                raise ValueError(f'invalid {key}: {n}')
            values[key] = n
    for key in ('records', 'groups', 'processes', 'file_bytes', 'threads'):
        if key in values:
            values[key] = int(values[key])
            if values[key] < 0:
                raise ValueError(f'invalid {key}: {values[key]}')
    return values


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--experiments', default='strong,weak,comparison',
                   help='comma-separated strong, weak, comparison (comparison includes strong)')
    p.add_argument('--runs', type=int, default=5)
    p.add_argument('--serial', type=Path, default=Path('build/serial'))
    p.add_argument('--openmp', type=Path, default=Path('build/openmp'))
    p.add_argument('--mpi', type=Path, default=Path('build/mpi_taxi'))
    p.add_argument('--mpiexec', default='mpirun')
    p.add_argument('--mpi-launcher-args', help='replace default placement arguments for all ranks')
    p.add_argument('--mpi-launcher-args-8', help='replace placement arguments for 8 ranks only')
    p.add_argument('--output', type=Path)
    p.add_argument('--smoke', action='store_true')
    a = p.parse_args()
    selected = set(a.experiments.split(','))
    if not selected or not selected <= {'strong', 'weak', 'comparison'}:
        p.error('unknown experiment; use strong, weak, comparison')
    if a.runs < 1:
        p.error('--runs must be positive')
    if 'comparison' in selected:
        selected.add('strong')  # MPI comparison uses these exact rows.
    mode = 'smoke' if a.smoke else 'formal'
    workers = (1, 2) if a.smoke else (1, 2, 4, 8)
    runs = 1 if a.smoke else a.runs
    formal_output = Path('results/phase2/timings.csv')
    output = a.output or (Path('results/phase2/smoke/timings.csv') if a.smoke else formal_output)
    if a.smoke and output.resolve() == formal_output.resolve():
        p.error('smoke measurements must not use the formal output path')
    full = Path('data/sample/taxi_sample_10k.csv' if a.smoke else 'data/processed/taxi_2025_clean.csv')
    weak = {n: full if a.smoke else Path(f'data/samples/taxi_{32*n}mb.csv') for n in workers}
    configs = []
    if 'strong' in selected:
        configs.extend(('strong', full, 'mpi', n) for n in workers)
    if 'weak' in selected:
        configs.extend(('weak', weak[n], 'mpi', n) for n in workers)
    if 'comparison' in selected:
        configs.append(('comparison', full, 'serial', 1))
        configs.extend(('comparison', full, 'openmp', n) for n in workers)
    executables = {'serial': a.serial.resolve(), 'openmp': a.openmp.resolve(), 'mpi': a.mpi.resolve()}
    for path in {c[1] for c in configs}:
        if not path.is_file():
            raise FileNotFoundError(f'missing dataset: {path}')
    for impl in {'serial', *(c[2] for c in configs)}:
        if not executables[impl].is_file():
            raise FileNotFoundError(f'missing executable: {executables[impl]}')

    def run(path, impl, n, destination):
        args = [executables[impl], '--input', path, '--output', destination]
        env = os.environ.copy()
        if impl == 'mpi':
            default = '--map-by hwthread:HWTCPUS --bind-to hwthread' if n == 8 else '--map-by core --bind-to core'
            override = a.mpi_launcher_args_8 if n == 8 and a.mpi_launcher_args_8 is not None else a.mpi_launcher_args
            placement_args = shlex.split(default if override is None else override)
            args = [a.mpiexec, *placement_args, '-np', str(n), *args]
            placement = shlex.join(args[:len(placement_args) + 3])
        elif impl == 'openmp':
            # Remove inherited GNU/Intel affinity overrides; use standard OpenMP settings.
            for key in ('GOMP_CPU_AFFINITY', 'KMP_AFFINITY', 'KMP_HW_SUBSET', 'OMP_THREAD_LIMIT'):
                env.pop(key, None)
            settings = {'OMP_DYNAMIC': 'FALSE', 'OMP_NUM_THREADS': str(n),
                        'OMP_PLACES': 'cores' if n <= 4 else 'threads', 'OMP_PROC_BIND': 'spread'}
            env.update(settings)
            args.extend(['--threads', n, '--strategy', 'local', '--schedule', 'static'])
            placement = ' '.join(f'{k}={v}' for k, v in settings.items())
        else:
            args.extend(['--strategy', 'dense'])
            placement = 'OS default (one worker)'
        destination.unlink(missing_ok=True)
        result, wall_ms = execute(args, env)
        if result.stderr.strip():
            print(result.stderr.strip(), file=sys.stderr)
        m = parse_metrics(result.stdout, impl)
        if not destination.is_file():
            raise RuntimeError(f'{impl} did not create {destination}')
        if impl == 'mpi' and (m['processes'] != n or m['file_bytes'] != path.stat().st_size):
            raise RuntimeError('MPI reported unexpected ranks or dataset bytes')
        if impl == 'openmp' and (m['threads'] != n or m['schedule'] != 'static' or m['strategy'] != 'local'):
            raise RuntimeError('OpenMP reported unexpected configuration')
        return m, wall_ms, placement

    output.parent.mkdir(parents=True, exist_ok=True)
    # Exclusive creation protects previous results, including interrupted runs.
    with tempfile.TemporaryDirectory(prefix='crazy-taxi-mpi-') as directory, \
            output.open('x', newline='', encoding='utf-8') as f:
        tmp = Path(directory)
        writer = csv.DictWriter(f, fieldnames=FIELDS)
        writer.writeheader()
        f.flush()
        references = {}
        validated = set()
        for experiment, path, impl, n in configs:
            if path not in references:
                reference = tmp / f'reference_{len(references)}.csv'
                m, _, _ = run(path, 'serial', 1, reference)
                references[path] = (reference, m['records'])
            reference, records = references[path]
            candidate = tmp / 'candidate.csv'
            m, _, _ = run(path, impl, n, candidate)  # untimed warm-up (discard timings)
            if m['records'] != records:
                raise RuntimeError(f'{impl} warm-up record count differs from serial reference')
            key = (path, impl, n)
            if key not in validated:
                execute([sys.executable, ROOT / 'tests/validate_results.py', reference, candidate])
                validated.add(key)
            for repetition in range(1, runs + 1):
                m, wall_ms, placement = run(path, impl, n, candidate)
                if m['records'] != records:
                    raise RuntimeError(f'{impl} record count differs from serial reference')
                row = dict(mode=mode, experiment=experiment, dataset=path.name,
                           dataset_size_bytes=path.stat().st_size, record_count=m['records'],
                           groups=m['groups'], implementation=impl, worker_count=n,
                           repetition=repetition, wall_ms=wall_ms, cpu_placement=placement,
                           strategy=m.get('strategy', ''), schedule=m.get('schedule', ''),
                           **{k: m.get(k, '') for k in TIMES})
                writer.writerow(row)
                f.flush()
                print(f'{mode} {experiment} {impl} p={n} run={repetition}/{runs} '
                      f'internal={m["end_to_end_ms"]:.3f} ms wall={wall_ms:.3f} ms', flush=True)
    print(f'Wrote {output}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, RuntimeError, ValueError) as e:
        sys.exit(f'benchmark_mpi: {e}')
