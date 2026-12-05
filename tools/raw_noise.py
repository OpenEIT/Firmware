"""Compare 25 kHz amplitude estimators on repeated raw imaging measurements.

Reads files from tools/raw_repeat.py (one 'r ch=b' capture per row) and, for
each AN_A window length, estimates |V|/|I| per capture with:

    rect      plain single-bin DFT, as fw 2.3.2 does
    hann      periodic Hann taper
    bh4       4-term Blackman-Harris taper
    fit2      least-squares fit of DC + 25 kHz + the interfering tone
              (its frequency found once per file from the whole AN_A block)

|I| always uses the plain DFT over the TIA block. Reports, per estimator, the
capture-to-capture noise (standard deviation of the ratio, % of its mean)
and its successive-difference version (std of differences / sqrt 2), which
ignores slow drift such as the saline settling, and the mean against rect.
Pure Python (no numpy).

    python tools/raw_noise.py bench/raw/rep_i5_*.csv --n 320 640
"""
import argparse
import csv
import math
import statistics as st

FS, F0 = 160000.0, 25000.0


def load(path):
    rows = list(csv.reader(open(path)))
    hdr = dict(t.split('=', 1) for t in rows[0][0].split() if '=' in t)
    caps = [[int(v) for v in r[2:]] for r in rows[1:] if r and not r[0].startswith('#')]
    return hdr, caps


def window(kind, n):
    if kind == 'rect':
        return [1.0] * n
    if kind == 'hann':
        return [0.5 - 0.5 * math.cos(2 * math.pi * k / n) for k in range(n)]
    if kind == 'bh4':
        a = (0.35875, 0.48829, 0.14128, 0.01168)
        return [a[0] - a[1] * math.cos(2 * math.pi * k / n) + a[2] * math.cos(4 * math.pi * k / n)
                - a[3] * math.cos(6 * math.pi * k / n) for k in range(n)]
    raise ValueError(kind)


def dft_amp(x, f, w=None):
    """Amplitude of frequency f in x with taper w (scaled by the taper's sum)."""
    n = len(x)
    w = w or [1.0] * n
    m = sum(wi * xi for wi, xi in zip(w, x)) / sum(w)
    re = im = 0.0
    for k, (wi, xi) in enumerate(zip(w, x)):
        ph = 2 * math.pi * f * k / FS
        re += wi * (xi - m) * math.cos(ph)
        im -= wi * (xi - m) * math.sin(ph)
    return 2 * math.hypot(re, im) / sum(w)


def solve(a, b):
    """Gaussian elimination for a small dense system."""
    n = len(b)
    m = [row[:] + [bi] for row, bi in zip(a, b)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(m[r][c]))
        m[c], m[p] = m[p], m[c]
        for r in range(n):
            if r != c:
                f = m[r][c] / m[c][c]
                m[r] = [vr - f * vc for vr, vc in zip(m[r], m[c])]
    return [m[r][n] / m[r][r] for r in range(n)]


def fit2_amp(x, f1):
    """Least-squares DC + F0 + f1 sinusoids; returns the F0 amplitude."""
    n = len(x)
    cols = [[1.0] * n]
    for f in (F0, f1):
        cols.append([math.cos(2 * math.pi * f * k / FS) for k in range(n)])
        cols.append([math.sin(2 * math.pi * f * k / FS) for k in range(n)])
    ata = [[sum(ci * cj for ci, cj in zip(a, b)) for b in cols] for a in cols]
    aty = [sum(ci * xi for ci, xi in zip(a, x)) for a in cols]
    c = solve(ata, aty)
    return math.hypot(c[1], c[2])


def find_tone(blocks, lo=40000.0, hi=79000.0):
    """Strongest tone in [lo, hi] (Hann), coarse then fine grid."""
    w = window('hann', len(blocks[0]))

    def power(f):
        return sum(dft_amp(b, f, w) ** 2 for b in blocks)
    f = max((lo + 200 * k for k in range(int((hi - lo) / 200) + 1)), key=power)
    f = max((f - 200 + 5 * k for k in range(81)), key=power)
    return f, math.sqrt(power(f) / len(blocks))


def noise(vals):
    m = st.fmean(vals)
    sd = st.stdev(vals)
    dd = st.stdev([b - a for a, b in zip(vals, vals[1:])]) / math.sqrt(2)
    return m, 100 * sd / m, 100 * dd / m


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('files', nargs='+')
    ap.add_argument('--n', type=int, nargs='+', default=[320, 640], help='AN_A window lengths (samples)')
    a = ap.parse_args()

    for path in a.files:
        hdr, caps = load(path)
        i0, ni, v0, nv = (int(hdr[k]) for k in ('i0', 'ni', 'v0', 'nv'))
        cur = [dft_amp(c[i0:i0 + ni], F0) for c in caps]
        vfull = [c[v0:v0 + nv] for c in caps]
        f1, a1 = find_tone(vfull[:3])
        print(f'\n{path}\n  {len(caps)} captures  el={hdr.get("el")}  TIA {ni} samples, AN_A block {nv} samples')
        print(f'  AN_A 25 kHz amplitude {st.fmean(dft_amp(v, F0) for v in vfull[:3]):.1f} codes; '
              f'strongest other tone {f1 / 1000:.3f} kHz, {a1:.1f} codes')
        print(f'  TIA amplitude {st.fmean(cur):.1f} codes, noise {noise(cur)[1]:.3f} %')
        for n in a.n:
            if n > nv:
                continue
            print(f'  AN_A window {n} samples ({1000 * n / FS:.1f} ms): ratio noise %  (std / diff-based)   mean vs rect')
            ref = None
            for kind in ('rect', 'hann', 'bh4', 'fit2'):
                if kind == 'fit2':
                    amps = [fit2_amp(v[:n], f1) for v in vfull]
                else:
                    w = window(kind, n)
                    amps = [dft_amp(v[:n], F0, w) for v in vfull]
                ratio = [av / ai for av, ai in zip(amps, cur)]
                m, sd, dd = noise(ratio)
                ref = ref or m
                print(f'    {kind:5s} {sd:7.3f}  {dd:7.3f}   {100 * (m / ref - 1):+.3f} %')


if __name__ == '__main__':
    main()
