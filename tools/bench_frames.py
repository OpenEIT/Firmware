#!/usr/bin/env python3
"""Bench measurement for Spectra imaging firmware: frame rate and per-channel noise.

Record frames from the board (close the dashboard first):
    python bench_frames.py record --label fw2.0.0 --frames 20
        -> bench/fw2.0.0_<date>.csv, and a summary printed at the end

Compare two recordings of the same, untouched phantom:
    python bench_frames.py compare fw2.0.0 fw2.0.1
        (labels pick the newest bench/<label>_*.csv; full paths work too)

Compare two firmware images fairly (values drift between runs, so a single
A-then-B pair can mislead). This flashes each image in turn, in A B B A order,
and records after every flash, so linear drift cancels and every run starts
from a fresh boot:
    python bench_frames.py interleave fw2.0.0=bench/hex/fw2.0.0.hex fw2.0.1=bench/hex/fw2.0.1.hex --rounds 2 --frames 10
        (give the same image twice, e.g. a=x.hex b=x.hex, for a no-change control)

Per-run value ratios against the first file (drift check):
    python bench_frames.py ratios bench/a.csv bench/b.csv ...

Raw ADC capture (fw 2.1.0 or later, imaging mode c/d/e):
    python bench_frames.py raw --i 0 --ch v --n 2048 --w 0
        -> bench/raw/raw_i0_v_<date>.csv, and amplitude, settling and clipping printed

The board must be in an imaging mode (c, d or e); the tool only listens,
apart from one 'v' to read the firmware status line. Needs pyserial.
"""
import argparse
import csv
import datetime
import math
import os
import statistics as st
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'bootloader'))


def parse_frame(line):
    """'magnitudes: 1063.9375, 816.0000, ...' -> [floats], else None."""
    if ':' not in line or line.startswith('#'):
        return None
    vals = []
    for item in line.split(':', 1)[1].split(','):
        item = item.strip()
        if item:
            try:
                vals.append(float(item))
            except ValueError:
                return None
    return vals if len(vals) > 1 else None


def record(args):
    port = args.port or find_port()
    print(f'using {port}')
    path = capture(port, args.label, args.frames, args.out, args.timeout)
    summary(load(path))


def find_port():
    from spectra_flash import find_port as fp
    return fp()


def send_setting(ser, cmd, timeout=30):
    """Send an 'm ...' line (fw 2.3.0+) and wait for its #MEAS reply, which
    arrives after the frame in progress. Exits on '#ERR' or no reply."""
    ser.reset_input_buffer()
    ser.write(cmd.encode('ascii') + b'\n')
    buf, t_end = b'', time.monotonic() + timeout
    while time.monotonic() < t_end:
        buf += ser.read(ser.in_waiting or 1)
        for raw in buf.replace(b'\r', b'\n').split(b'\n')[:-1]:     # complete lines only
            line = raw.decode('ascii', 'replace').strip()
            if line.startswith('#MEAS'):
                print(line)
                return line
            if line.startswith('#ERR'):
                sys.exit(f'{cmd!r}: {line}')
        buf = buf[-200:]
    sys.exit(f'{cmd!r}: no #MEAS reply (needs fw 2.3.0 or later)')


def capture(port, label, n_frames, out, timeout, setting=None):
    """Record n_frames complete frames into <out>/<label>_<date>.csv; returns the path.
    setting: an optional 'm ...' line sent first (fw 2.3.0+)."""
    import serial
    ser = serial.Serial(port, 115200, timeout=0.5)
    if setting:
        setting = send_setting(ser, setting)
    ser.reset_input_buffer()
    ser.write(b'v\n')                       # exactly two bytes (see bootloader/README.md)

    status, frames, buf = '', [], b''
    t_end = time.monotonic() + timeout
    while len(frames) < n_frames + 1 and time.monotonic() < t_end:
        chunk = ser.read(ser.in_waiting or 1)
        if not chunk:
            continue
        buf += chunk.replace(b'\r', b'\n')
        while b'\n' in buf:
            raw, buf = buf.split(b'\n', 1)
            line = raw.decode('ascii', 'replace').strip()
            if line.startswith('#OpenEIT'):
                status = line
                print(line)
            vals = parse_frame(line)
            if vals is not None:
                frames.append((time.monotonic(), vals))
                if len(frames) > 1:
                    dt = frames[-1][0] - frames[-2][0]
                    print(f'  frame {len(frames) - 1}/{n_frames}: {len(vals)} values, {dt:.2f} s')
    ser.close()
    frames = frames[1:]                     # the first may be partial / mid-frame
    if not frames:
        sys.exit('no complete frames received: is the board in mode c, d or e?')
    n = len(frames[0][1])
    frames = [f for f in frames if len(f[1]) == n]

    os.makedirs(out, exist_ok=True)
    stamp = datetime.datetime.now().strftime('%Y%m%d_%H%M%S')
    path = os.path.join(out, f'{label}_{stamp}.csv')
    with open(path, 'w', newline='') as f:
        w = csv.writer(f)
        w.writerow([f'# {status}', f'label={label}', f'port={port}'] +
                   ([f'# {setting}'] if setting else []))
        w.writerow(['t_s'] + [f'v{i}' for i in range(n)])
        t0 = frames[0][0]
        for t, vals in frames:
            w.writerow([f'{t - t0:.4f}'] + vals)
    print(f'saved {path}')
    return path


def resolve(name):
    """A .csv path, or a label: the newest bench/<label>_*.csv."""
    if os.path.isfile(name):
        return name
    import glob
    exact = os.path.join(HERE, '..', 'bench', f'{name}.csv')
    if os.path.isfile(exact):
        return exact
    hits = sorted(glob.glob(os.path.join(HERE, '..', 'bench', f'{name}_*.csv')))
    if not hits:
        sys.exit(f'no recording found for {name!r} in bench/')
    return hits[-1]


def load(path):
    path = resolve(path)
    with open(path, newline='') as f:
        rows = list(csv.reader(f))
    header = rows[0]
    data = [[float(x) for x in r] for r in rows[2:] if r]
    return {'path': path, 'status': header[0].lstrip('# '),
            't': [r[0] for r in data], 'v': [r[1:] for r in data]}


def stats(rec):
    t, v = rec['t'], rec['v']
    # Frame time over the whole run, not the median gap: the USB serial driver
    # hands data to the PC in blocks of a few KB, so arrival gaps follow those
    # blocks (e.g. 0.69 s) rather than the frames (0.49 s) once frames are short.
    span = (t[-1] - t[0]) / (len(t) - 1) if len(t) > 1 else float('nan')
    cols = list(zip(*v))
    means = [st.fmean(c) for c in cols]
    sds = [st.stdev(c) if len(c) > 1 else 0.0 for c in cols]
    rel = [s / abs(m) for s, m in zip(sds, means) if m]
    return {'frames': len(v), 'n': len(cols), 'frame_s': span,
            'means': means, 'sds': sds, 'rel_noise': st.median(rel) if rel else float('nan')}


def summary(rec):
    s = stats(rec)
    print(f"{os.path.basename(rec['path'])}: {rec['status']}")
    print(f"  {s['frames']} frames of {s['n']} values")
    print(f"  frame time {s['frame_s']:.3f} s  ({1 / s['frame_s']:.2f} frames/s)")
    print(f"  median channel noise (std/mean) {100 * s['rel_noise']:.3f} %")


def compare(args):
    a, b = load(args.base), load(args.new)
    sa, sb = stats(a), stats(b)
    summary(a)
    summary(b)
    if sa['n'] != sb['n']:
        sys.exit('different frame lengths: not comparable')
    # per channel: change in mean, in units of its combined standard error
    z, pct = [], []
    for ma, mb, da, db in zip(sa['means'], sb['means'], sa['sds'], sb['sds']):
        se = math.sqrt(da ** 2 / sa['frames'] + db ** 2 / sb['frames']) or 1e-12
        z.append((mb - ma) / se)
        if ma:
            pct.append(100 * (mb - ma) / abs(ma))
    big = sum(1 for x in z if abs(x) > 3)
    print('\ncomparison')
    print(f"  frame time {sa['frame_s']:.3f} s -> {sb['frame_s']:.3f} s  "
          f"({sa['frame_s'] / sb['frame_s']:.2f}x faster)")
    print(f"  noise      {100 * sa['rel_noise']:.3f} % -> {100 * sb['rel_noise']:.3f} %")
    print(f"  channel means: median change {st.median(pct):+.3f} %, "
          f"largest {max(pct, key=abs):+.3f} %")
    print(f"  channels moved by more than 3 standard errors: {big} of {len(z)}")


def channel_ratio(means_new, means_ref):
    """Per-channel new/ref ratio as (median, 10th percentile, 90th percentile)."""
    r = sorted(b / a for a, b in zip(means_ref, means_new) if a)
    n = len(r)
    return st.median(r), r[n // 10], r[min(n - 1, 9 * n // 10)]


def ratios(args):
    recs = [load(p) for p in args.files]
    ref = stats(recs[0])['means']
    for rec in recs:
        s = stats(rec)
        med, lo, hi = channel_ratio(s['means'], ref)
        print(f"{os.path.basename(rec['path']):44s} ratio {med:.3f} ({lo:.3f}-{hi:.3f})  "
              f"frame {s['frame_s']:.2f} s  noise {100 * s['rel_noise']:.3f} %")


def abba(rounds):
    """A B B A A B ...: 2*rounds runs, alternating pairs so linear drift cancels."""
    order = []
    for k in range(rounds):
        order += ['a', 'b'] if k % 2 == 0 else ['b', 'a']
    return order


def interleave(args):
    images = {}
    for key, spec in (('a', args.a), ('b', args.b)):
        if '=' not in spec:
            sys.exit(f'{spec!r}: give label=path.hex, e.g. fw2.0.0=bench/hex/fw2.0.0.hex')
        label, hexpath = spec.split('=', 1)
        if hexpath.split(' ')[0] != 'm' and not os.path.isfile(hexpath):
            sys.exit(f'no such image: {hexpath}')
        images[key] = (label, hexpath)
    settings = [k for k in 'ab' if images[k][1].split(' ')[0] == 'm']
    if len(settings) == 1:
        sys.exit("give two images, or two 'm ...' settings for the image on the board")
    if images['a'][0] == images['b'][0]:
        sys.exit('give the two images different labels (a control run can use a=x.hex b=x.hex)')
    port = args.port or find_port()
    flasher = os.path.join(HERE, '..', 'bootloader', 'spectra_flash.py')
    order = abba(args.rounds)
    print(f'using {port}; order {" ".join(images[k][0] for k in order)}')
    if args.rounds % 2:
        print('note: an odd number of rounds does not fully cancel linear drift')

    runs = []                                   # (key, path)
    for i, key in enumerate(order, 1):
        label, hexpath = images[key]
        print(f'\n=== run {i}/{len(order)}: {label} ===')
        if settings:                            # same image: switch settings, no flashing
            runs.append((key, capture(port, label, args.frames, args.out, args.timeout,
                                      setting=hexpath)))
            continue
        res = subprocess.run([sys.executable, flasher, 'flash', port, hexpath],
                             capture_output=True, text=True)
        if res.returncode:
            print(res.stdout[-2000:], res.stderr[-2000:])
            sys.exit(f'flashing {hexpath} failed; runs so far: {[p for _, p in runs]}')
        crc = [l.strip() for l in res.stdout.splitlines() if 'CRC32' in l]
        print(f'flashed {hexpath}  {crc[-1] if crc else ""}')
        time.sleep(args.settle)
        runs.append((key, capture(port, label, args.frames, args.out, args.timeout)))
    interleave_report(runs, images)


def interleave_report(runs, images):
    recs = [(k, stats(load(p)), p) for k, p in runs]
    ref = recs[0][1]['means']
    print('\nruns (value ratio against run 1)')
    for i, (k, s, p) in enumerate(recs, 1):
        med, lo, hi = channel_ratio(s['means'], ref)
        print(f"  {i}. {images[k][0]:14s} {med:.3f} ({lo:.3f}-{hi:.3f})  frame {s['frame_s']:.2f} s  "
              f"noise {100 * s['rel_noise']:.3f} %   {os.path.basename(p)}")

    # run-to-run variation of the same image: the floor any A/B difference must beat
    floor = []
    for key in 'ab':
        mine = [s['means'] for k, s, _ in recs if k == key]
        for m in mine[1:]:
            floor.append(abs(channel_ratio(m, mine[0])[0] - 1))
    pooled = {}
    for key in 'ab':
        cols = list(zip(*[s['means'] for k, s, _ in recs if k == key]))
        pooled[key] = [st.fmean(c) for c in cols]
    med, lo, hi = channel_ratio(pooled['b'], pooled['a'])
    la, lb = images['a'][0], images['b'][0]
    fa = st.median([s['frame_s'] for k, s, _ in recs if k == 'a'])
    fb = st.median([s['frame_s'] for k, s, _ in recs if k == 'b'])
    print(f'\n{lb} / {la}, pooled over runs')
    print(f'  frame time {fa:.3f} s -> {fb:.3f} s  ({fa / fb:.2f}x faster)')
    print(f'  values     median ratio {med:.4f}  (10th-90th percentile {lo:.4f}-{hi:.4f})')
    if floor:
        worst = max(floor)
        print(f'  same-image run-to-run change: up to {100 * worst:.2f} %')
        verdict = ('larger than' if abs(med - 1) > 2 * worst else 'within')
        print(f'  the {lb} vs {la} difference ({100 * (med - 1):+.2f} %) is {verdict} '
              f'twice the run-to-run change')


def fw_tuple(status):
    """'#OpenEIT fw=2.1.0 ...' -> (2, 1, 0); () if unknown."""
    for tok in status.split():
        if tok.startswith('fw='):
            try:
                return tuple(int(x) for x in tok[3:].split('-')[0].split('.'))
            except ValueError:
                return ()
    return ()


def tone(x, fs, f):
    """Amplitude and phase (degrees) of frequency f in x (single-bin DFT)."""
    re = sum(v * math.cos(2 * math.pi * f * k / fs) for k, v in enumerate(x))
    im = -sum(v * math.sin(2 * math.pi * f * k / fs) for k, v in enumerate(x))
    return 2 * math.hypot(re, im) / len(x), math.degrees(math.atan2(im, re))


def raw_summary(hdr, x):
    fs, f = float(hdr.get('fs', 160000)), float(hdr.get('f', 25000))
    n = len(x)
    mean = st.fmean(x)
    print(f"  {n} samples  ch={hdr.get('ch')}  el={hdr.get('el')}  w={hdr.get('w')} us")
    print(f"  min {min(x)}  max {max(x)}  mean {mean:.1f}  (full scale is -32768..32767)")
    clip = sum(1 for v in x if v <= -32700 or v >= 32700)
    print(f"  samples within 68 codes of full scale: {clip}")
    # peak frequency near f: checks the sample rate as well as the excitation
    best = max(((tone(x, fs, f + d)[0], f + d) for d in range(-1500, 1501, 50)))
    amp, ph = tone(x, fs, f)
    print(f"  {f / 1000:g} kHz amplitude {amp:.1f} codes, phase {ph:.1f} deg; "
          f"strongest tone near it at {best[1] / 1000:.2f} kHz")
    # settling: amplitude over successive blocks of 32 samples (5 periods at 25 kHz)
    blk = int(round(fs / f * 5))
    amps = [tone(x[i:i + blk], fs, f)[0] for i in range(0, n - blk + 1, blk)]
    if len(amps) >= 3:
        final = st.fmean(amps[len(amps) // 2:])
        settled = next((i for i in range(len(amps)) if all(abs(a / final - 1) < 0.01 for a in amps[i:])),
                       None)
        t = '' if settled is None else f'{settled * blk / fs * 1e6:.0f} us'
        print(f"  block amplitudes ({blk} samples each): first {amps[0]:.1f}, final {final:.1f}; "
              f"within 1 % from {t or 'never'}")
    rms = math.sqrt(st.fmean((v - mean) ** 2 for v in x))
    print(f"  rms about the mean {rms:.1f} codes")


def raw(args):
    import serial
    port = args.port or find_port()
    ser = serial.Serial(port, 115200, timeout=0.5)
    ser.reset_input_buffer()
    ser.write(b'v\n')
    buf, status, hdr_line, data = b'', '', None, None
    cmd_sent = False
    t_end = time.monotonic() + args.timeout
    while data is None and time.monotonic() < t_end:
        chunk = ser.read(ser.in_waiting or 1)
        buf += chunk.replace(b'\r', b'\n')
        while b'\n' in buf:
            rawl, buf = buf.split(b'\n', 1)
            line = rawl.decode('ascii', 'replace').strip()
            if line.startswith('#OpenEIT') and not cmd_sent:
                status = line
                print(line)
                if fw_tuple(line) < (2, 1, 0):
                    sys.exit('raw capture needs firmware 2.1.0 or later (older firmware '
                             'only takes 2-byte commands)')
                cmd = f'r i={args.i} ch={args.ch} n={args.n} w={args.w}\n'
                ser.write(cmd.encode())
                cmd_sent = True
                print(f'sent {cmd.strip()!r}; waiting for the current frame to finish ...')
            elif line.startswith('#ERR'):
                sys.exit(line)
            elif line.startswith('#RAWDATA'):
                if hdr_line is not None:
                    data = [int(v) for v in line.split(None, 1)[1].split(',')]
            elif line.startswith('#RAW'):
                hdr_line = line
    ser.close()
    if data is None:
        sys.exit('no raw capture received (timed out)')
    hdr = dict(tok.split('=', 1) for tok in hdr_line.split()[1:] if '=' in tok)
    if len(data) != int(hdr.get('n', len(data))):
        print(f"warning: header says n={hdr.get('n')}, received {len(data)} samples")

    out = os.path.join(args.out, 'raw')
    os.makedirs(out, exist_ok=True)
    stamp = datetime.datetime.now().strftime('%Y%m%d_%H%M%S')
    label = args.label or f'raw_i{args.i}_{args.ch}'
    path = os.path.join(out, f'{label}_{stamp}.csv')
    with open(path, 'w', newline='') as f:
        w = csv.writer(f)
        w.writerow([f'# {hdr_line}'])
        w.writerow(['k', 'code'])
        for k, v in enumerate(data):
            w.writerow([k, v])
    print(hdr_line)
    print(f'saved {path}')
    raw_summary(hdr, data)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('record')
    r.add_argument('--label', required=True, help='e.g. fw2.0.0')
    r.add_argument('--frames', type=int, default=20)
    r.add_argument('--port', help='default: find the board automatically')
    r.add_argument('--out', default=os.path.join(HERE, '..', 'bench'))
    r.add_argument('--timeout', type=float, default=600, help='seconds')
    c = sub.add_parser('compare')
    c.add_argument('base', help='label (e.g. fw2.0.0) or .csv path')
    c.add_argument('new', help='label (e.g. fw2.0.1) or .csv path')
    i = sub.add_parser('interleave', help='flash two images in A B B A order and record each')
    i.add_argument('a', help='label=path.hex, the reference (e.g. fw2.0.0=bench/hex/fw2.0.0.hex); '
                   'or label="m ..." to compare two m settings on the image already on the board '
                   '(fw 2.3.0+, e.g. s500="m s=500")')
    i.add_argument('b', help='label=path.hex or label="m ...", the candidate')
    i.add_argument('--rounds', type=int, default=2, help='pairs of runs (default 2: A B B A)')
    i.add_argument('--frames', type=int, default=10, help='frames per run (default 10)')
    i.add_argument('--settle', type=float, default=2.0, help='seconds after flashing (default 2)')
    i.add_argument('--port', help='default: find the board automatically')
    i.add_argument('--out', default=os.path.join(HERE, '..', 'bench'))
    i.add_argument('--timeout', type=float, default=600, help='seconds per run')
    q = sub.add_parser('ratios', help='per-run value ratios against the first file')
    q.add_argument('files', nargs='+', help='labels or .csv paths; the first is the reference')
    w = sub.add_parser('raw', help="raw ADC capture with the 'r' command (fw 2.1.0+)")
    w.add_argument('--i', type=int, default=0, help='measurement index in the electrode table')
    w.add_argument('--ch', choices=['v', 'i', 'b'], default='v',
                   help='v: AN_A voltage, i: TIA current, b: one whole imaging measurement '
                        '(TIA then AN_A, fw 2.3.2+; --n and --w are ignored)')
    w.add_argument('--n', type=int, default=1024, help='samples at 160 kSPS, 1-2048')
    w.add_argument('--w', type=int, default=0, help='us from electrode switch to first sample')
    w.add_argument('--label', help='file name prefix (default raw_i<i>_<ch>)')
    w.add_argument('--port', help='default: find the board automatically')
    w.add_argument('--out', default=os.path.join(HERE, '..', 'bench'))
    w.add_argument('--timeout', type=float, default=30, help='seconds')
    a = ap.parse_args()
    {'record': record, 'compare': compare, 'interleave': interleave, 'ratios': ratios,
     'raw': raw}[a.cmd](a)


if __name__ == '__main__':
    main()
