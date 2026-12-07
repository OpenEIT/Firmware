"""Front-end checks without a scope (fw 2.7.4+).

    python tools/front_end_tests.py linearity   # clipping: values against drive level
    python tools/front_end_tests.py history     # do readings depend on the previous electrodes?
    python tools/front_end_tests.py tone        # where does the ~61 kHz tone on AN_A come from?

linearity  Frames at x=800, 100, 200, 400, 800 mV (v=576 for low noise). The
           value is |V|/|I|, so with a linear front end it doesn't depend on
           the drive level. Channels whose value moves with x are clipping or
           otherwise nonlinear.
history    One measurement (r ch=b) right after the muxes held other electrodes
           for 2 ms (r pre=... pw=2000). With nothing floating or charging, the
           reading doesn't depend on what came before.
tone       Raw AN_A with both in-amp inputs on the driven A+ electrode (no
           difference signal) and on a normal pair, at x=800 and x=50, and the
           ADC alone: 25 kHz and the strongest 55-66 kHz component.
"""
import argparse
import cmath
import glob
import math
import os
import re
import statistics as st
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', 'bootloader'))
import bench_frames as bf  # noqa: E402
from noise_source import capture  # noqa: E402
from same_el import phasor  # noqa: E402

OUT = os.path.join(HERE, '..', 'bench')
DEFAULTS = 'm x=800 i=32 v=64'
FS = 160000


def electrode_table():
    """The 16-electrode table from lookup.h: index -> (A+, A-, V+, V-)."""
    src = open(os.path.join(HERE, '..', 'Source', 'lookup.h')).read()
    body = re.search(r'electrode_configuration_16_opposition\[\d*\]\s*=\s*\{(.*?)\};', src, re.S)
    if not body:
        return None
    return [tuple(int(v) for v in m) for m in re.findall(r'\{\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+)\s*\}', body.group(1))]


# ---------------------------------------------------------------- linearity
def linearity(a):
    port = bf.find_port()
    order = [800, 100, 200, 400, 800]
    runs = []
    for x in order:
        path = bf.capture(port, f'lin_x{x}', a.frames, OUT, 600, f'm x={x} v=576')
        runs.append((x, bf.load(path)))
    import serial
    with serial.Serial(port, 115200, timeout=0.5) as ser:
        bf.send_setting(ser, DEFAULTS)

    def col_stats(rec):
        cols = list(zip(*rec['v']))
        return [(st.fmean(c), st.stdev(c) / math.sqrt(len(c))) for c in cols]

    stats = {i: col_stats(r) for i, (x, r) in enumerate(runs)}
    n = len(stats[0])
    ref = [(stats[0][c][0] + stats[4][c][0]) / 2 for c in range(n)]
    tab = electrode_table()
    print()
    drift = [stats[4][c][0] / stats[0][c][0] for c in range(n)]
    print(f'x=800 first vs last run (drift): median {st.median(drift):.4f}, '
          f'10th-90th {sorted(drift)[n // 10]:.4f}-{sorted(drift)[9 * n // 10]:.4f}')
    for i, (x, _) in enumerate(runs[1:4], start=1):
        r = [stats[i][c][0] / ref[c] for c in range(n)]
        z = [(stats[i][c][0] - ref[c]) / math.hypot(stats[i][c][1], stats[0][c][1]) for c in range(n)]
        out = [c for c in range(n) if abs(z[c]) > 4 and abs(r[c] - 1) > 0.01]
        srt = sorted(r)
        print(f'x={x:3d} / x=800: median {st.median(r):.4f}, 10th-90th {srt[n // 10]:.4f}-{srt[9 * n // 10]:.4f}, '
              f'min {srt[0]:.4f} max {srt[-1]:.4f}; {len(out)} channels off by >1 % and >4 SE')
        for c in sorted(out, key=lambda c: -abs(r[c] - 1))[:8]:
            el = tab[c] if tab and c < len(tab) else '?'
            print(f'      ch {c:3d} el {el}: ratio {r[c]:.4f}  value at 800 {ref[c]:.0f}')


# ---------------------------------------------------------------- history
def history(a):
    import serial
    from spectra_flash import find_port
    targets = ['0,16,8,6', '0,16,14,12']
    pres = ['SAME', '0,16,0,0', '0,16,16,16', '0,16,24,22', '4,20,8,6', '16,0,8,6']
    with serial.Serial(find_port(), 115200, timeout=0.5) as ser:
        bf.send_setting(ser, DEFAULTS)
        res = {}
        for rep in range(a.reps):
            for t in targets:
                for pre in pres:
                    pe = t if pre == 'SAME' else pre
                    hdr, x = capture(ser, f'r el={t} ch=b pre={pe} pw=2000')
                    g = {k: int(v) for k, v in re.findall(r'\b(i0|ni|v0|nv)=(\d+)', hdr)}
                    zi = phasor(x[g['i0']:g['i0'] + g['ni']], g['i0'])
                    zv = phasor(x[g['v0']:g['v0'] + g['nv']], g['v0'])
                    res.setdefault((t, pre), []).append((abs(zi), abs(zv) / abs(zi)))
    print()
    for t in targets:
        base_i = st.fmean(v[0] for v in res[(t, 'SAME')])
        base_r = st.fmean(v[1] for v in res[(t, 'SAME')])
        sd_r = st.stdev(v[1] for v in res[(t, 'SAME')]) / base_r * 100
        print(f'target el={t}: I {base_i:.0f} codes, V/I {base_r:.4f} (repeat sd {sd_r:.2f} %) after the same electrodes')
        for pre in pres[1:]:
            i_ = st.fmean(v[0] for v in res[(t, pre)])
            r_ = st.fmean(v[1] for v in res[(t, pre)])
            print(f'   after pre={pre:11s}: I {100 * (i_ / base_i - 1):+6.2f} %   V/I {100 * (r_ / base_r - 1):+6.2f} %')


# ---------------------------------------------------------------- tone
def peak(x, lo, hi, step=25):
    n = len(x)
    m = sum(x) / n
    w = [0.5 - 0.5 * math.cos(2 * math.pi * k / n) for k in range(n)]
    xs = [(v - m) * wk for v, wk in zip(x, w)]
    sw = sum(w)
    best = (0.0, 0.0)
    f = lo
    while f <= hi:
        a = 2 * math.pi * f / FS
        z = sum(v * cmath.exp(-1j * a * k) for k, v in enumerate(xs))
        amp = 2 * abs(z) / sw
        if amp > best[0]:
            best = (amp, f)
        f += step
    return best


def tone(a):
    import serial
    from spectra_flash import find_port
    cases = [
        ('inputs on A+, x=800', 'm x=800', 'r el=0,16,0,0 n=2048 w=1000'),
        ('inputs on A+, x=50', 'm x=50', 'r el=0,16,0,0 n=2048 w=1000'),
        ('pair 8,6, x=800', 'm x=800', 'r el=0,16,8,6 n=2048 w=1000'),
        ('pair 8,6, x=50', 'm x=50', 'r el=0,16,8,6 n=2048 w=1000'),
        ('same 8, x=800', 'm x=800', 'r el=0,16,8,8 n=2048 w=1000'),
        ('ADC alone', 'm x=800', 'r adc=0x21C n=2048 w=1000'),
    ]
    with serial.Serial(find_port(), 115200, timeout=0.5) as ser:
        cur = None
        print()
        for label, setting, cmd in cases:
            if setting != cur:
                bf.send_setting(ser, setting)
                cur = setting
                time.sleep(1.0)
            r25, rt, ft = [], [], []
            for _ in range(a.reps):
                _, x = capture(ser, cmd)
                r25.append(peak(x, 25000, 25000)[0])
                amp, f = peak(x, 55000, 66000)
                rt.append(amp)
                ft.append(f)
            print(f'{label:22s} 25 kHz {st.fmean(r25):7.1f}   tone {st.fmean(rt):6.1f} codes at '
                  f'{min(ft) / 1000:.2f}-{max(ft) / 1000:.2f} kHz', flush=True)
        bf.send_setting(ser, DEFAULTS)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('test', choices=['linearity', 'history', 'tone'])
    ap.add_argument('--frames', type=int, default=15, help='linearity: frames per drive level')
    ap.add_argument('--reps', type=int, default=4, help='history, tone: repeats per case')
    a = ap.parse_args()
    {'linearity': linearity, 'history': history, 'tone': tone}[a.test](a)


if __name__ == '__main__':
    main()
