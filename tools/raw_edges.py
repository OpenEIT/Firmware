"""How close to the block edges the imaging windows can sit (fw 2.5.0 dead-time trim).

Reads captures from raw_repeat.py taken with every skip at zero, e.g.
    python tools/raw_repeat.py --setting "m i=64 v=448 s=50 a=0 k=0 g=32 j=0 e=8" --i 5 50 100 --reps 15 --label edges
so a capture is [TIA: 96 samples, the switch planned at 96][AN_A: 448].
For each candidate start it computes the 25 kHz amplitude with the firmware's
w=2 estimator (straight-line baseline removed, then periodic Hann) and reports
the mean change against a window placed well clear of the edges, with its
standard error over the captures.

    python tools/raw_edges.py bench/raw/edges_i5_*.csv [...] [--sw 96] [--ni 64] [--nv 416]
"""
import argparse
import csv
import math
import statistics

F_BIN = 25000 / 160000


def w2_amp(x):
    n = len(x)
    kc = (n - 1) / 2
    mean = sum(x) / n
    skk = sum((k - kc) ** 2 for k in range(n))
    b = sum((k - kc) * (v - mean) for k, v in enumerate(x)) / skk
    re = im = ws = 0.0
    for k, v in enumerate(x):
        w = 0.5 - 0.5 * math.cos(2 * math.pi * k / n)
        y = (v - mean - b * (k - kc)) * w
        ph = 2 * math.pi * F_BIN * k
        re += y * math.cos(ph)
        im += y * math.sin(ph)
        ws += w
    return math.hypot(re, im) / ws


def load(path):
    rows = []
    with open(path) as f:
        for r in csv.reader(f):
            if r and not r[0].startswith('#'):
                rows.append([int(v) for v in r[2:]])
    return rows


def report(name, caps, starts, ref, n):
    refs = [w2_amp(c[ref:ref + n]) for c in caps]
    print(f'  {name}: reference start {ref}, n={n}')
    for s in starts:
        d = [100 * (w2_amp(c[s:s + n]) / r - 1) for c, r in zip(caps, refs)]
        m = statistics.mean(d)
        se = statistics.stdev(d) / math.sqrt(len(d))
        flag = '  <--' if abs(m) > 3 * se and abs(m) > 0.02 else ''
        print(f'    start {s:4d}: {m:+.3f} % +- {se:.3f}{flag}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('files', nargs='+')
    ap.add_argument('--sw', type=int, default=96, help='planned switch sample')
    ap.add_argument('--ni', type=int, default=64)
    ap.add_argument('--nv', type=int, default=416)
    a = ap.parse_args()
    for p in a.files:
        caps = load(p)
        print(f'{p}: {len(caps)} captures')
        kref = a.sw - a.ni - 16
        report('TIA, k (start after ADC start)', caps,
               [k for k in (0, 2, 4, 8, 12, 16, 24, 32, 40) if k < kref] + [kref], kref, a.ni)
        report('TIA, g (end before the switch)', caps,
               [a.sw - a.ni - g for g in (0, 2, 4, 6, 8, 12)], a.sw - a.ni - 24, a.ni)
        report('AN_A, j (start after the switch)', caps,
               [a.sw + j for j in (0, 2, 4, 6, 8, 10, 12, 16)], a.sw + 32, a.nv)


if __name__ == '__main__':
    main()
