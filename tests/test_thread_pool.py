#!/usr/bin/env python3
"""Check that thread_pool matches serial output for 1, 2, 4 and 8 threads."""
import argparse, subprocess, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
from validate_results import compare

ap = argparse.ArgumentParser()
ap.add_argument('--serial', required=True); ap.add_argument('--thread-pool', required=True)
ap.add_argument('--input', required=True); ap.add_argument('--workdir', default='.')
a = ap.parse_args()
w = Path(a.workdir)
ref = w / 'tp_serial.csv'
subprocess.run([a.serial, '--input', a.input, '--output', str(ref)], check=True, capture_output=True)
for t in (1, 2, 4, 8):
    out = w / f'tp_{t}.csv'
    subprocess.run([a.thread_pool, '--input', a.input, '--output', str(out), '--threads', str(t)], check=True, capture_output=True)
    compare(ref, out)
    print(f'PASS: thread_pool with {t} threads matches serial')
