#!/usr/bin/env python3

"""Draw the Phase 2 topology / data-flow diagram to plots/phase2/dataflow.png."""

import matplotlib

matplotlib.use('Agg')

import matplotlib.pyplot as plt

from matplotlib.patches import FancyBboxPatch



fig, ax = plt.subplots(figsize=(10, 6.2)); ax.set_xlim(0, 10); ax.set_ylim(0, 6.6); ax.axis('off')

def box(x, y, w, h, text, fc):

    ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle='round,pad=0.05', fc=fc, ec='#333'))

    ax.text(x + w/2, y + h/2, text, ha='center', va='center', fontsize=9)

def arrow(x1, y1, x2, y2, label='', dashed=False):

    ax.annotate('', (x2, y2), (x1, y1), arrowprops=dict(arrowstyle='->', lw=1.2, ls='--' if dashed else '-'))

    if label: ax.text((x1+x2)/2 + 0.08, (y1+y2)/2, label, fontsize=7.5, color='#444')

box(3.2, 5.7, 3.6, 0.7, 'taxi_2025_clean.csv (shared file)\n536 MB · 47.3 M trips', '#fde9c8')

ax.add_patch(FancyBboxPatch((0.2, 2.3), 9.6, 2.7, boxstyle='round,pad=0.05', fc='#f2f6fb', ec='#7a9cc6', ls='--'))

ax.text(0.35, 4.8, 'Single node: i7-7700HQ, 4 cores / 8 HW threads, Open MPI 5.0.11 (shared-memory transport)', fontsize=8, color='#33557a')

labels = ['Rank 0\nbytes [0, N/p)', 'Rank 1\nbytes [N/p, 2N/p)', 'Rank 2\n…', 'Rank p−1\nbytes […, N)']

xs = [0.6, 3.0, 5.4, 7.8]

for x, l in zip(xs, labels):

    box(x, 3.6, 1.8, 0.8, l, '#d7e8fb')

    box(x, 2.5, 1.8, 0.7, 'parse + local\n6,360-bin table', '#e6f4e3')

    arrow(5.0, 5.65, x + 0.9, 4.45)

    arrow(x + 0.9, 3.6, x + 0.9, 3.25)

    arrow(x + 0.9, 2.5, 5.0, 1.85)

ax.text(7.0, 5.75, 'MPI_File_read_at_all\n(newline-aligned ranges)', fontsize=7.5, color='#444')

for x0, x1 in zip(xs[:-1], xs[1:]):

    ax.annotate('', (x0 + 1.85, 4.0), (x1 - 0.05, 4.0), arrowprops=dict(arrowstyle='<->', ls=':', lw=1.1, color='#5a8a22'))

ax.text(0.3, 0.35, '<-> green dotted: MPI_Send / MPI_Recv\n      of partition bounds', fontsize=7.5, color='#5a8a22')

box(3.0, 1.15, 4.0, 0.7, 'MPI_Allreduce (min/max zone) →\nMPI_Reduce SUM counts[6360] + sums[6360] ≈ 100 KB/rank', '#f6dcdc')

arrow(5.0, 1.15, 5.0, 0.75)

box(3.0, 0.05, 4.0, 0.65, 'Rank 0 writes result CSV\n(identical to serial / OpenMP / thread-pool)', '#eee')

fig.tight_layout(); fig.savefig('plots/phase2/dataflow.png', dpi=160)

