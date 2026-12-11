#!/usr/bin/env python3
"""Build the ~2-minute Phase 2 demo video: slides (matplotlib) + Windows TTS narration + ffmpeg.

Needs: matplotlib, imageio-ffmpeg (pip), Windows PowerShell (System.Speech) for narration.
Output: phase2_demo.mp4 in the repository root.
"""
import subprocess
import tempfile
from pathlib import Path

import imageio_ffmpeg
import matplotlib
matplotlib.use('Agg')
import matplotlib.image as mpimg
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parents[1]
P = ROOT / 'plots' / 'phase2'

SLIDES = [
    dict(title='Crazy Taxi – Phase 2: Scaling Across Nodes with MPI',
         text='SW 401 Parallel and Distributed Systems\n\nAmr Abdelfattah · Momen Sanad · Khalid Mohamed · Abdelrahman Abdelrassoul\n\n'
              '47.3 M NYC taxi trips (536 MB) → trips and average distance per pickup zone and hour',
         say='Crazy Taxi, Phase 2. We moved our taxi zone and hour analytics from OpenMP threads to M P I processes, '
             'and added a C plus plus thread pool as our fourth programming model.'),
    dict(title='Decomposition and data flow', img=P / 'dataflow.png',
         say='Each rank reads its own newline aligned slice of the 536 megabyte file with M P I I O. '
             'Partition bounds travel by point to point send and receive. Every rank fills the same 6360 bin table, '
             'and a single M P I reduce of about 100 kilobytes combines the results on rank zero.'),
    dict(title='Correctness', text='CTest mpi_synthetic: 1, 2, 4, 8 ranks on uneven synthetic input → identical to serial\n\n'
                                   'Full dataset: every configuration validated against the serial reference\n\n'
                                   'thread_pool: identical output for 1, 2, 4, 8 threads and on all 47.3 M trips',
         say='The output is identical to serial and OpenMP. Our tests check this for one, two, four and eight ranks, '
             'and the full dataset is validated against the serial reference.'),
    dict(title='Strong scaling (full dataset)', img=P / 'strong_speedup.png',
         say='Parsing scales three and a half times on four cores, but end to end speedup is only 1.66, '
             'because M P I init takes more than a second. Eight ranks only add hyper threads, so they are slower.'),
    dict(title='Weak scaling (~32 MB per rank)', img=P / 'weak_efficiency.png',
         say='In weak scaling, four times the data costs only 26 percent more time, with 80 percent efficiency. '
             'At eight ranks, shared cores and memory bandwidth drop efficiency to 58 percent.'),
    dict(title='Latency vs bandwidth (ping-pong)', img=P / 'pingpong_rtt.png',
         say='Small messages take under one microsecond for a round trip. Bandwidth peaks near 15 gigabytes per second. '
             'Our 100 kilobyte reduction costs about 17 microseconds, so communication is not the bottleneck.'),
    dict(title='MPI vs OpenMP vs Sequential', img=P / 'implementation_runtime.png',
         say='On one node OpenMP wins, about 2.9 times faster than serial against 1.1 for M P I. '
             'The computation is comparable, the difference is process start up. '
             'Overlap with I send and I receive hid nothing measurable, because shared memory transfers only progress inside wait.'),
    dict(title='Challenges and next steps',
         text='• Newline-safe partitioning without lost or duplicated records\n• Identical bins on every rank (global min/max zone)\n'
              '• Only one node available → no inter-node network results\n• MPI_Init dominates short jobs\n\n'
              'Next: multi-node hostfile run, hybrid MPI + OpenMP, Hadoop in Phase 3',
         say='Our main challenges were safe partitioning, consistent bins across ranks, and having only a single node. '
             'Next we will run across machines and move to Hadoop in phase three. Thank you.'),
]


def render(slide, path):
    fig = plt.figure(figsize=(12.8, 7.2), dpi=100)
    fig.patch.set_facecolor('white')
    fig.text(0.5, 0.93, slide['title'], ha='center', va='center', fontsize=26, weight='bold', color='#1d3557')
    if 'img' in slide:
        ax = fig.add_axes((0.08, 0.04, 0.84, 0.82)); ax.axis('off')
        ax.imshow(mpimg.imread(slide['img']))
    else:
        fig.text(0.5, 0.5, slide['text'], ha='center', va='center', fontsize=19, color='#222', linespacing=1.6, wrap=True)
    fig.savefig(path); plt.close(fig)


def speak(text, wav):
    ps = ("Add-Type -AssemblyName System.Speech; $s = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
          f"$s.Rate = 2; $s.SetOutputToWaveFile('{wav}'); $s.Speak(@'\n{text}\n'@); $s.Dispose()")
    subprocess.run(['powershell', '-NoProfile', '-Command', ps], check=True)


def main():
    ff = imageio_ffmpeg.get_ffmpeg_exe()
    out = ROOT / 'phase2_demo.mp4'
    with tempfile.TemporaryDirectory() as d:
        d = Path(d); parts = []
        for i, s in enumerate(SLIDES):
            png, wav, mp4 = d / f'{i}.png', d / f'{i}.wav', d / f'{i}.mp4'
            render(s, png); speak(s['say'], wav)
            subprocess.run([ff, '-y', '-loglevel', 'error', '-loop', '1', '-i', str(png), '-i', str(wav),
                            '-c:v', 'libx264', '-tune', 'stillimage', '-pix_fmt', 'yuv420p', '-r', '25',
                            '-c:a', 'aac', '-b:a', '128k', '-af', 'apad=pad_dur=0.6', '-shortest', str(mp4)], check=True)
            parts.append(mp4)
        lst = d / 'list.txt'
        lst.write_text(''.join(f"file '{p.as_posix()}'\n" for p in parts))
        subprocess.run([ff, '-y', '-loglevel', 'error', '-f', 'concat', '-safe', '0', '-i', str(lst), '-c', 'copy', str(out)], check=True)
    print(f'Wrote {out}')


if __name__ == '__main__':
    main()
