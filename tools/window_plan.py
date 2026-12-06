"""Plan per-measurement voltage window lengths from recordings (item 3, fw 2.8.0).

Takes recordings of the same image at two or more uniform voltage windows
(label=v<samples>, e.g. bench/v288_*.csv and bench/v192_*.csv), fits each
channel's noise as  sigma^2 = A / nv + B  (A: noise that averages down with
the voltage window, B: what doesn't, such as the current block), and finds
the lengths that reach a noise target in the least time.

    python tools/window_plan.py bench/v288_2026*.csv bench/v192_2026*.csv
    python tools/window_plan.py ... --write bench/wtable.txt --target 0.15

Frame time model: 192 x (0.725 ms + nv x 6.25 us), the fw 2.7.1 dead time.
"""
import argparse
import math
import os
import re
import statistics as st
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bench_frames as bf  # noqa: E402

FIXED_MS = 0.725            # per measurement besides the voltage block
SAMPLE_MS = 0.00625
STEP, NV_MIN, NV_MAX = 32, 64, 576


def frame_s(nvs):
    return sum(FIXED_MS + n * SAMPLE_MS for n in nvs) / 1000.0


def per_channel(paths):
    """{nv: [rel noise per channel]} pooled over the files of each length."""
    out = {}
    for p in paths:
        m = re.search(r'v(\d+)_', os.path.basename(p))
        nv = int(m.group(1))
        rec = bf.load(p)
        cols = list(zip(*rec['v']))
        out.setdefault(nv, []).append([st.variance(c) / st.fmean(c) ** 2 for c in cols])
    # pool: mean variance over files
    return {nv: [st.fmean(x) for x in zip(*runs)] for nv, runs in out.items()}


def fit(var_by_nv):
    """Per channel A, B >= 0 from sigma^2 = A/nv + B (least squares in 1/nv)."""
    nvs = sorted(var_by_nv)
    n_ch = len(var_by_nv[nvs[0]])
    xs = [1.0 / n for n in nvs]
    xm = st.fmean(xs)
    res = []
    for c in range(n_ch):
        ys = [var_by_nv[n][c] for n in nvs]
        ym = st.fmean(ys)
        sxx = sum((x - xm) ** 2 for x in xs)
        a = sum((x - xm) * (y - ym) for x, y in zip(xs, ys)) / sxx
        b = ym - a * xm
        if a < 0:                       # noise didn't fall: all floor
            a, b = 0.0, ym
        if b < 0:                       # all averages down
            a, b = ym / xm, 0.0
        res.append((a, b))
    return res


def plan(ab, target):
    """Shortest nv per channel with sqrt(A/nv + B) <= target (relative)."""
    t2 = target * target
    nvs = []
    for a, b in ab:
        if a == 0 or b >= t2:
            n = NV_MAX if b >= t2 and a > 0 else NV_MIN
        else:
            n = a / (t2 - b)
        n = min(NV_MAX, max(NV_MIN, STEP * math.ceil(n / STEP)))
        nvs.append(n)
    return nvs


def plan_sqrt(ab, total_nv):
    """Least total variance for a given sum of nv: nv proportional to sqrt(A)."""
    r = [math.sqrt(a) for a, _ in ab]
    k = total_nv / sum(r)
    return [min(NV_MAX, max(NV_MIN, STEP * round(k * x / STEP))) for x in r]


def noise(ab, nvs):
    return [math.sqrt(a / n + b) for (a, b), n in zip(ab, nvs)]


def pct(v, q):
    s = sorted(v)
    return s[min(len(s) - 1, int(q * len(s)))]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('files', nargs='+')
    ap.add_argument('--target', type=float, help='relative noise target in %% for --write')
    ap.add_argument('--write', help='write the planned lengths, one per measurement')
    a = ap.parse_args()

    var = per_channel(a.files)
    ab = fit(var)
    nvs_have = sorted(var)
    for nv in nvs_have:
        sd = [math.sqrt(v) for v in var[nv]]
        print(f'measured  uniform v={nv:4d}: frame {frame_s([nv] * len(sd)):.3f} s  '
              f'noise median {100 * st.median(sd):.3f} %  90th {100 * pct(sd, 0.9):.3f} %  max {100 * max(sd):.3f} %')
    floor = [math.sqrt(b) for _, b in ab]
    print(f'floor (B) median {100 * st.median(floor):.3f} %  90th {100 * pct(floor, 0.9):.3f} %')
    print()
    print('uniform v (model)            adaptive, same 90th percentile')
    for nv in (128, 160, 192, 224, 256, 288, 352, 416):
        u = noise(ab, [nv] * len(ab))
        p90 = pct(u, 0.9)
        # adaptive: every channel at most this 90th-percentile value
        ad = plan(ab, p90)
        an = noise(ab, ad)
        print(f'  v={nv:3d}: {frame_s([nv] * len(ab)):.3f} s  med {100 * st.median(u):.3f}  p90 {100 * p90:.3f} %'
              f'   ->  {frame_s(ad):.3f} s  med {100 * st.median(an):.3f}  p90 {100 * pct(an, 0.9):.3f}  '
              f'max {100 * max(an):.3f} %  v {min(ad)}-{max(ad)}')
    print()
    print('same frame time as uniform v, time shared as sqrt(A) (least total variance)')
    for nv in (128, 160, 192, 224, 288):
        u = noise(ab, [nv] * len(ab))
        sq = plan_sqrt(ab, nv * len(ab))
        sn = noise(ab, sq)
        print(f'  v={nv:3d}: uniform {frame_s([nv] * len(ab)):.3f} s med {100 * st.median(u):.3f} p90 {100 * pct(u, 0.9):.3f} '
              f'max {100 * max(u):.3f} %  ->  {frame_s(sq):.3f} s med {100 * st.median(sn):.3f} '
              f'p90 {100 * pct(sn, 0.9):.3f} max {100 * max(sn):.3f} %')
    if a.write and a.target:
        nvs = plan(ab, a.target / 100.0)
        an = noise(ab, nvs)
        with open(a.write, 'w') as f:
            f.write(' '.join(str(n) for n in nvs) + '\n')
        print(f'\nwrote {a.write}: target {a.target} %, frame {frame_s(nvs):.3f} s, '
              f'noise median {100 * st.median(an):.3f} % max {100 * max(an):.3f} %')


if __name__ == '__main__':
    main()
