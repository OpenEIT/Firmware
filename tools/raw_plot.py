#!/usr/bin/env python3
"""Plot raw ADC captures (bench/raw/*.csv from 'bench_frames.py raw') as one HTML page.

    python tools/raw_plot.py bench/raw/a.csv [b.csv ...] [--out bench/raw/plot.html] [--skip-us 1000]

For each capture: the waveform, the 25 kHz amplitude in 5-period blocks against
time (settling after the electrode switch), and the spectrum. Then a table that
simulates shorter DFT windows on the same data: for each window length (whole
numbers of 25 kHz periods), the mean 25 kHz amplitude and its spread across
all windows (after --skip-us) of all the captures of one channel and index.
No third-party packages: the page is plain HTML + SVG with a hover readout.
"""
import argparse
import cmath
import csv
import html
import math
import os
import statistics as st

WINDOWS_MS = [12.8, 6.4, 3.2, 2.0, 1.0]


def load(path):
    with open(path, newline='') as f:
        rows = list(csv.reader(f))
    hdr_line = rows[0][0].lstrip('# ').strip()
    hdr = dict(t.split('=', 1) for t in hdr_line.split()[1:] if '=' in t)
    x = [int(r[1]) for r in rows[2:] if r]
    return {'path': path, 'hdr_line': hdr_line, 'hdr': hdr, 'x': x,
            'fs': float(hdr.get('fs', 160000)), 'f': float(hdr.get('f', 25000))}


def tone(x, fs, f):
    re = sum(v * math.cos(2 * math.pi * f * k / fs) for k, v in enumerate(x))
    im = -sum(v * math.sin(2 * math.pi * f * k / fs) for k, v in enumerate(x))
    return 2 * math.hypot(re, im) / len(x)


def fft(a):
    n = len(a)
    if n == 1:
        return a
    e, o = fft(a[0::2]), fft(a[1::2])
    t = [cmath.exp(-2j * math.pi * k / n) * o[k] for k in range(n // 2)]
    return [e[k] + t[k] for k in range(n // 2)] + [e[k] - t[k] for k in range(n // 2)]


def spectrum(x, fs):
    n = 1 << (len(x).bit_length() - 1)          # largest power of two <= len
    x = x[:n]
    m = st.fmean(x)
    w = [0.5 - 0.5 * math.cos(2 * math.pi * k / (n - 1)) for k in range(n)]   # Hann
    X = fft([complex((v - m) * w[k]) for k, v in enumerate(x)])
    g = sum(w) / 2
    return [(k * fs / n, abs(X[k]) / g) for k in range(1, n // 2 + 1)]


def blocks(x, fs, f):
    blk = int(round(fs / f * 5))                # 5 periods: 32 samples at 160 kSPS / 25 kHz
    return [((i + blk / 2) / fs * 1e3, tone(x[i:i + blk], fs, f)) for i in range(0, len(x) - blk + 1, blk)]


def nice_ticks(lo, hi, n=5):
    span = hi - lo or 1
    step = 10 ** math.floor(math.log10(span / n))
    for m in (1, 2, 2.5, 5, 10):
        if span / (step * m) <= n:
            step *= m
            break
    t = math.ceil(lo / step) * step
    out = []
    while t <= hi + step * 1e-9:
        out.append(round(t, 10))
        t += step
    return out


def line_chart(cid, pts, xlabel, ylabel, unit_x, unit_y, logy=False, w=880, h=240):
    """One series, one axis. pts = [(x, y)]. Returns SVG + data for the hover script."""
    ml, mr, mt, mb = 64, 16, 12, 40
    xs = [p[0] for p in pts]
    ys = [(20 * math.log10(max(p[1], 1e-3))) if logy else p[1] for p in pts]
    x0, x1 = min(xs), max(xs)
    y0, y1 = min(ys), max(ys)
    pad = (y1 - y0) * 0.06 or 1
    y0, y1 = (y0 - pad, y1 + pad) if not logy else (max(y0, y1 - 80), y1 + pad)
    sx = lambda v: ml + (v - x0) / (x1 - x0 or 1) * (w - ml - mr)
    sy = lambda v: mt + (1 - (min(max(v, y0), y1) - y0) / (y1 - y0 or 1)) * (h - mt - mb)
    g = [f'<svg viewBox="0 0 {w} {h}" class="chart" id="{cid}" role="img" '
         f'aria-label="{html.escape(ylabel)} against {html.escape(xlabel)}">']
    for t in nice_ticks(y0, y1):
        g.append(f'<line class="grid" x1="{ml}" x2="{w - mr}" y1="{sy(t):.1f}" y2="{sy(t):.1f}"/>')
        g.append(f'<text class="tick" x="{ml - 6}" y="{sy(t) + 4:.1f}" text-anchor="end">{t:g}</text>')
    for t in nice_ticks(x0, x1, 8):
        g.append(f'<text class="tick" x="{sx(t):.1f}" y="{h - mb + 16}" text-anchor="middle">{t:g}</text>')
    g.append(f'<line class="axis" x1="{ml}" x2="{w - mr}" y1="{h - mb}" y2="{h - mb}"/>')
    g.append(f'<text class="lab" x="{(ml + w - mr) / 2}" y="{h - 6}" text-anchor="middle">{html.escape(xlabel)}</text>')
    g.append(f'<text class="lab" transform="translate(14 {(mt + h - mb) / 2}) rotate(-90)" '
             f'text-anchor="middle">{html.escape(ylabel)}</text>')
    d = ' '.join(f'{"M" if i == 0 else "L"}{sx(a):.1f},{sy(b):.1f}' for i, (a, b) in enumerate(zip(xs, ys)))
    g.append(f'<path class="series" d="{d}"/>')
    g.append(f'<line class="cross" x1="0" x2="0" y1="{mt}" y2="{h - mb}" visibility="hidden"/>')
    g.append(f'<circle class="dot" r="4" visibility="hidden"/>')
    g.append(f'<rect class="hit" x="{ml}" y="{mt}" width="{w - ml - mr}" height="{h - mt - mb}"/>')
    g.append('</svg>')
    data = {'id': cid, 'px': [round(sx(a), 1) for a in xs], 'py': [round(sy(b), 1) for b in ys],
            'x': [round(a, 4) for a in xs], 'y': [round(b, 2) for b in ys], 'ux': unit_x, 'uy': unit_y}
    return '\n'.join(g), data


def window_table(caps, skip_us):
    """Simulated DFT windows: per (channel, index) group, amplitude mean and spread."""
    groups = {}
    for c in caps:
        key = (c['hdr'].get('ch'), c['hdr'].get('i'), c['hdr'].get('el'))
        groups.setdefault(key, []).append(c)
    rows = []
    for (ch, i, el), cs in groups.items():
        for wms in WINDOWS_MS:
            amps = []
            for c in cs:
                fs, f = c['fs'], c['f']
                n = int(round(wms * 1e-3 * fs))
                start = int(round(max(0.0, skip_us - float(c['hdr'].get('w', 0))) * 1e-6 * fs))
                for s in range(start, len(c['x']) - n + 1, n):
                    amps.append(tone(c['x'][s:s + n], fs, f))
            if len(amps) >= 2:
                m = st.fmean(amps)
                rows.append((ch, i, el, wms, len(amps), m, 100 * st.stdev(amps) / m))
            elif amps:
                rows.append((ch, i, el, wms, 1, amps[0], float('nan')))
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('files', nargs='+')
    ap.add_argument('--out', default=os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                  '..', 'bench', 'raw', 'raw_plot.html'))
    ap.add_argument('--skip-us', type=float, default=1000,
                    help='settling time left out of the window table (default 1000 us)')
    a = ap.parse_args()
    caps = [load(p) for p in a.files]

    parts, datas = [], []
    for n, c in enumerate(caps):
        x, fs, f = c['x'], c['fs'], c['f']
        w_us = float(c['hdr'].get('w', 0))
        t0 = w_us / 1e3
        wave = [(t0 + k / fs * 1e3, v) for k, v in enumerate(x)]
        blk = [(t0 + t, v) for t, v in blocks(x, fs, f)]
        spec = [(fr / 1e3, v) for fr, v in spectrum(x, fs)]
        top = sorted(spec, key=lambda p: -p[1])[:3]
        s1, d1 = line_chart(f'w{n}', wave, 'time since the electrode switch (ms)', 'ADC code', 'ms', 'codes')
        s2, d2 = line_chart(f'b{n}', blk, 'time since the electrode switch (ms)',
                            f'{f / 1e3:g} kHz amplitude (codes)', 'ms', 'codes')
        s3, d3 = line_chart(f's{n}', spec, 'frequency (kHz)', 'amplitude (dB re 1 code)', 'kHz', 'dB', logy=True)
        datas += [d1, d2, d3]
        h = c['hdr']
        title = (f"Capture {n + 1}: {h.get('ch')}, measurement {h.get('i')} "
                 f"(A+,A-,V+,V- = {h.get('el')}), {len(x)} samples = {len(x) / fs * 1e3:.1f} ms")
        peaks = ', '.join(f'{fr:.2f} kHz ({v:.0f} codes)' for fr, v in top)
        parts.append(f'<section><h2>{html.escape(title)}</h2>'
                     f'<p class="meta">{html.escape(os.path.basename(c["path"]))} · strongest tones: {peaks}</p>'
                     f'<h3>Waveform</h3>{s1}<h3>{f / 1e3:g} kHz amplitude in 5-period blocks (settling)</h3>{s2}'
                     f'<h3>Spectrum (Hann window)</h3>{s3}</section>')

    rows = window_table(caps, a.skip_us)
    tr = ''.join(f'<tr><td>{ch}</td><td>{i}</td><td>{wms:g} ms</td><td>{int(round(wms * 25))}</td>'
                 f'<td>{cnt}</td><td>{m:.1f}</td><td>{"&ndash;" if sd != sd else f"{sd:.3f} %"}</td></tr>'
                 for ch, i, el, wms, cnt, m, sd in rows)
    table = (f'<section><h2>Shorter DFT windows, simulated on the raw data</h2>'
             f'<p class="meta">25 kHz amplitude over consecutive windows of each length, '
             f'starting {a.skip_us:g} µs after the electrode switch. The spread is the '
             f'standard deviation across windows as a percentage of the mean: the noise '
             f'a measurement with that window would have from the voltage (or current) side alone.</p>'
             f'<table><thead><tr><th>Channel</th><th>Index</th><th>Window</th><th>Periods</th>'
             f'<th>Windows</th><th>Mean amplitude (codes)</th><th>Spread</th></tr></thead>'
             f'<tbody>{tr}</tbody></table></section>')

    import json
    page = f'''<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>Spectra raw ADC captures</title>
<style>
:root {{ --surface:#ffffff; --text:#191919; --text2:#666666; --grid:#e6e6e6; --series:#257de0; }}
@media (prefers-color-scheme: dark) {{
  :root {{ --surface:#191919; --text:#efefef; --text2:#9c9c9c; --grid:#333333; --series:#338ced; }} }}
body {{ background:var(--surface); color:var(--text); font:14px/1.45 system-ui, sans-serif;
       max-width:920px; margin:24px auto; padding:0 16px; }}
h1 {{ font-size:20px; }} h2 {{ font-size:16px; margin-top:32px; }}
h3 {{ font-size:13px; font-weight:600; color:var(--text2); margin:16px 0 4px; }}
.meta {{ color:var(--text2); font-size:12px; }}
.chart {{ width:100%; height:auto; display:block; }}
.grid {{ stroke:var(--grid); stroke-width:1; }} .axis {{ stroke:var(--text2); stroke-width:1; }}
.tick {{ fill:var(--text2); font-size:11px; }} .lab {{ fill:var(--text2); font-size:12px; }}
.series {{ fill:none; stroke:var(--series); stroke-width:1.5; stroke-linejoin:round; }}
.cross {{ stroke:var(--text2); stroke-width:1; stroke-dasharray:3 3; }}
.dot {{ fill:var(--series); stroke:var(--surface); stroke-width:2; }}
.hit {{ fill:transparent; cursor:crosshair; }}
#tip {{ position:fixed; pointer-events:none; background:var(--surface); color:var(--text);
        border:1px solid var(--grid); border-radius:6px; padding:4px 8px; font-size:12px;
        box-shadow:0 2px 8px rgba(0,0,0,.15); display:none; }}
table {{ border-collapse:collapse; font-size:13px; }}
th, td {{ padding:4px 12px; text-align:right; border-bottom:1px solid var(--grid); }}
th:first-child, td:first-child {{ text-align:left; }}
</style></head><body>
<h1>Spectra raw ADC captures</h1>
<p class="meta">{len(caps)} capture(s). Codes are raw ADC values minus 0x8000; full scale is ±32768.
Hover a chart for values.</p>
{table}
{''.join(parts)}
<div id="tip"></div>
<script>
const D = {json.dumps(datas)};
const tip = document.getElementById('tip');
for (const d of D) {{
  const svg = document.getElementById(d.id);
  const hit = svg.querySelector('.hit'), cross = svg.querySelector('.cross'), dot = svg.querySelector('.dot');
  hit.addEventListener('mousemove', ev => {{
    const pt = svg.createSVGPoint(); pt.x = ev.clientX; pt.y = ev.clientY;
    const p = pt.matrixTransform(svg.getScreenCTM().inverse());
    let lo = 0, hi = d.px.length - 1;
    while (hi - lo > 1) {{ const m = (lo + hi) >> 1; if (d.px[m] < p.x) lo = m; else hi = m; }}
    const i = (p.x - d.px[lo] < d.px[hi] - p.x) ? lo : hi;
    cross.setAttribute('x1', d.px[i]); cross.setAttribute('x2', d.px[i]); cross.setAttribute('visibility', 'visible');
    dot.setAttribute('cx', d.px[i]); dot.setAttribute('cy', d.py[i]); dot.setAttribute('visibility', 'visible');
    tip.style.display = 'block'; tip.style.left = (ev.clientX + 12) + 'px'; tip.style.top = (ev.clientY + 12) + 'px';
    tip.textContent = d.x[i] + ' ' + d.ux + ' · ' + d.y[i] + ' ' + d.uy;
  }});
  hit.addEventListener('mouseleave', () => {{
    tip.style.display = 'none'; cross.setAttribute('visibility', 'hidden'); dot.setAttribute('visibility', 'hidden');
  }});
}}
</script>
</body></html>
'''
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8', newline='\r\n') as f:
        f.write(page)
    print(f'wrote {os.path.abspath(a.out)}')
    print('\nsimulated DFT windows (25 kHz amplitude spread across windows):')
    for ch, i, el, wms, cnt, m, sd in rows:
        print(f'  {ch:4s} i={i:3s} {wms:5.1f} ms  {cnt:3d} windows  mean {m:8.1f}  spread {sd:.3f} %')


if __name__ == '__main__':
    main()
