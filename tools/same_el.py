"""Chase the 25 kHz signal seen with both in-amp inputs on one electrode (fw 2.7.2+).

Runs 'r el=... ch=b' (one imaging measurement with the given electrodes: TIA
block, then AN_A block, one time base) and reports the AN_A 25 kHz phasor
against the drive current's: amplitude (codes), ratio to the TIA amplitude,
and phase relative to the current. Optional 'm' settings first (e.g. x=50).

    python tools/same_el.py
"""
import argparse
import cmath
import math
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', 'bootloader'))
from noise_source import capture, floor  # noqa: E402

FS, F = 160000, 25000

CASES = [
    # (label, m setting or None, electrodes A+,A-,V+,V-)
    ('pair 14,12', None, '0,16,14,12'),
    ('same 8', None, '0,16,8,8'),
    ('same 14', None, '0,16,14,14'),
    ('same 8, drive reversed', None, '16,0,8,8'),
    ('same 8, drive 4,20', None, '4,20,8,8'),
    ('same 0 (drive electrode)', None, '0,16,0,0'),
    ('same 16 (drive electrode)', None, '0,16,16,16'),
    ('same 8, x=400', 'm x=400', '0,16,8,8'),
    ('same 8, x=50', 'm x=50', '0,16,8,8'),
    ('pair 14,12, x=50', 'm x=50', '0,16,14,12'),
]


def phasor(x, k0):
    """25 kHz phasor of block x whose first sample is buffer index k0."""
    n = len(x)
    m = sum(x) / n
    a = 2 * math.pi * F / FS
    z = sum((v - m) * cmath.exp(-1j * a * (k0 + k)) for k, v in enumerate(x))
    return 2 * z / n


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--reps', type=int, default=3)
    ap.add_argument('--port')
    a = ap.parse_args()

    import serial
    from spectra_flash import find_port
    from bench_frames import send_setting
    ser = serial.Serial(a.port or find_port(), 115200, timeout=0.5)
    cur = None
    try:
        for label, setting, el in CASES:
            want = setting or 'm x=800'
            if want != cur:
                send_setting(ser, want)
                cur = want
                time.sleep(1.0)            # one frame, so the new amplitude is latched
            res = []
            for _ in range(a.reps):
                hdr, x = capture(ser, f'r el={el} ch=b')
                g = {k: int(v) for k, v in re.findall(r'\b(i0|ni|v0|nv)=(\d+)', hdr)}
                zi = phasor(x[g['i0']:g['i0'] + g['ni']], g['i0'])
                zv = phasor(x[g['v0']:g['v0'] + g['nv']], g['v0'])
                res.append((zi, zv, floor(x[g['v0']:g['v0'] + g['nv']])))
            zi = sum(r[0] for r in res) / len(res)
            zv = sum(r[1] for r in res) / len(res)
            ph = math.degrees(cmath.phase(zv / zi))
            print(f'{label:28s} el={el:12s} I {abs(zi):6.0f}  V {abs(zv):6.0f}  V/I {abs(zv) / abs(zi):6.3f}  '
                  f'phase V-I {ph:7.1f} deg  V floor {sum(r[2] for r in res) / len(res):5.2f}', flush=True)
    finally:
        send_setting(ser, 'm x=800')
        ser.close()


if __name__ == '__main__':
    main()
