#!/usr/bin/env python3
import argparse
import csv
import math
import statistics as s
from collections import defaultdict
from pathlib import Path

p = argparse.ArgumentParser()
p.add_argument('run', type=Path)
a = p.parse_args()
groups = defaultdict(dict)
with (a.run / 'timings.csv').open() as f:
    for row in csv.DictReader(f):
        key = (row['dataset'], int(row['bytes']), row['model'], int(row['workers']))
        rep, ms = int(row['repetition']), float(row['wall_ms'])
        if rep in groups[key] or not math.isfinite(ms) or ms <= 0:
            raise ValueError(f'Invalid measurement: {row}')
        groups[key][rep] = ms
if not groups:
    raise ValueError('No measurements')
baselines = {(d,b): s.median(v.values()) for (d,b,m,w),v in groups.items() if m == 'serial'}
rows = []
for (d,b,m,w),v in sorted(groups.items(), key=lambda x: (x[0][1],x[0][2])):
    median = s.median(v.values())
    rows.append(dict(dataset=d, bytes=b, model=m, workers=w, runs=len(v), median_ms=median,
                     stdev_ms=s.stdev(v.values()) if len(v)>1 else '', speedup=baselines[d,b]/median))
with (a.run / 'summary.csv').open('w', newline='') as f:
    writer = csv.DictWriter(f, fieldnames=list(rows[0]))
    writer.writeheader(); writer.writerows(rows)
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
for metric, label in [('median_ms','Median wall time (ms)'),('speedup','Speedup vs serial')]:
    fig, ax = plt.subplots()
    for model in sorted({r['model'] for r in rows}):
        subset = [r for r in rows if r['model']==model]
        ax.plot([r['bytes']/2**20 for r in subset], [r[metric] for r in subset], marker='o', label=model)
    ax.set(xlabel='Input size (MiB)', ylabel=label); ax.legend(); fig.tight_layout()
    fig.savefig(a.run / f'{metric}.png', dpi=150); plt.close(fig)
