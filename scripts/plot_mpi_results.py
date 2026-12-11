#!/usr/bin/env python3
"""Plot measured Phase 2 ping-pong and summary CSVs; no synthetic results."""
import argparse
import csv
from pathlib import Path

import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt


def read(path):
    with path.open(newline='', encoding='utf-8') as f:
        return list(csv.DictReader(f))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--results', type=Path)
    p.add_argument('--output-dir', type=Path)
    p.add_argument('--smoke', action='store_true')
    a = p.parse_args()
    results = a.results or Path('results/phase2/smoke' if a.smoke else 'results/phase2')
    output = a.output_dir or Path('plots/phase2/smoke' if a.smoke else 'plots/phase2')
    if a.smoke and output.resolve() == Path('plots/phase2').resolve():
        p.error('smoke plots must not use the formal directory')
    mode = 'smoke' if a.smoke else 'formal'
    output.mkdir(parents=True, exist_ok=True)
    plt.rcParams.update({'figure.figsize': (7, 4.5), 'axes.grid': True,
                         'grid.alpha': 0.25, 'font.size': 10})
    produced = []

    def save(fig, ax, name, title, xlabel, ylabel):
        ax.set(title=('SMOKE: ' if a.smoke else '') + title, xlabel=xlabel, ylabel=ylabel)
        fig.tight_layout()
        path = output / f'{name}.png'
        fig.savefig(path, dpi=160)
        plt.close(fig)
        produced.append(path)
        print(f'Wrote {path}')

    def pingplot(rows, key, name, title, ylabel):
        rows = sorted(rows, key=lambda r: int(r['message_bytes']))
        fig, ax = plt.subplots()
        ax.plot([int(r['message_bytes']) for r in rows], [float(r[key]) for r in rows], marker='o')
        ax.set_xscale('log', base=2)
        save(fig, ax, name, title, 'Message size (bytes, log scale)', ylabel)

    def scaling(rows, key, name, title, ylabel, ideal=False):
        rows = sorted(rows, key=lambda r: int(r['worker_count']))
        x = [int(r['worker_count']) for r in rows]
        y = [float(r[key]) for r in rows]
        fig, ax = plt.subplots()
        ax.plot(x, y, marker='o', label='Measured MPI')
        if ideal:
            ax.plot(x, x, '--', label='Ideal speedup (S = p)')
            ax.legend()
        ax.set_xticks(x)
        save(fig, ax, name, title, 'MPI ranks', ylabel)

    ping_path = results / 'pingpong.csv'
    if ping_path.exists():
        ping = read(ping_path)
        if not ping:
            raise ValueError(f'no measurements in {ping_path}')
        pingplot(ping, 'rtt_us', 'pingpong_rtt', 'Intra-node ping-pong round-trip time', 'Mean RTT (µs)')
        pingplot(ping, 'bandwidth_mb_s', 'pingpong_bandwidth', 'Intra-node ping-pong effective bandwidth', 'Bandwidth (MB/s)')
    else:
        print(f'Skipping ping-pong: missing {ping_path}')

    def load(name):
        path = results / f'summary_{name}.csv'
        if not path.exists():
            print(f'Skipping {name}: missing {path}')
            return []
        rows = read(path)
        if any(r['mode'] != mode for r in rows):
            raise ValueError(f'{path}: mode mismatch')
        return rows

    strong = load('strong')
    weak = load('weak')
    comparison = load('comparison')
    if strong:
        scaling(strong, 'median_end_to_end_ms', 'strong_runtime', 'Strong scaling: runtime', 'Median internal runtime (ms)')
        scaling(strong, 'strong_speedup', 'strong_speedup', 'Strong scaling: speedup', 'Speedup vs one-rank MPI', ideal=True)
        scaling(strong, 'strong_efficiency', 'strong_efficiency', 'Strong scaling: efficiency', 'Efficiency (fraction)')
        stages = [('init_ms', 'Initialization'), ('open_partition_ms', 'Open / partition'),
                  ('read_ms', 'Read'), ('parse_ms', 'Parse'), ('zone_range_ms', 'Zone range'),
                  ('aggregation_ms', 'Aggregation'), ('reduction_ms', 'Reduction'), ('writing_ms', 'Writing')]
        ordered = sorted(strong, key=lambda r: int(r['worker_count']))
        fig, ax = plt.subplots(figsize=(10, 5))
        width = 0.8 / len(stages)
        for i, (key, label) in enumerate(stages):
            ax.bar([j + (i - (len(stages) - 1) / 2) * width for j in range(len(ordered))],
                   [float(r[f'median_{key}']) for r in ordered], width, label=label)
        ax.set_xticks(range(len(ordered)), [r['worker_count'] for r in ordered])
        ax.legend(ncol=2, fontsize=8)
        save(fig, ax, 'mpi_stage_timings', 'Strong scaling: independent MPI stage maxima', 'MPI ranks', 'Median stage time (ms)')
    if weak:
        title = 'Weak scaling (same smoke dataset, not scaled)' if a.smoke else 'Weak scaling'
        scaling(weak, 'median_end_to_end_ms', 'weak_runtime', f'{title}: runtime', 'Median internal runtime (ms)')
        scaling(weak, 'weak_efficiency', 'weak_efficiency', f'{title}: efficiency', 'Efficiency vs one-rank weak baseline (fraction)')
    if comparison:
        fig, ax = plt.subplots()
        for impl, label in [('serial', 'Serial'), ('openmp', 'OpenMP'), ('mpi', 'MPI')]:
            rows = sorted((r for r in comparison if r['implementation'] == impl), key=lambda r: int(r['worker_count']))
            if rows:
                ax.plot([int(r['worker_count']) for r in rows], [float(r['median_end_to_end_ms']) for r in rows],
                        marker='o', label=label)
        ax.set_xticks(sorted({int(r['worker_count']) for r in comparison}))
        ax.legend()
        save(fig, ax, 'implementation_runtime', 'Full-dataset implementation comparison' if not a.smoke else 'Implementation comparison',
             'Workers (ranks or threads)', 'Median internal runtime (ms)')
    if not produced:
        raise SystemExit('No plots generated: no measurements found')


if __name__ == '__main__':
    main()
