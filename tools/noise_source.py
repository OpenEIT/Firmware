"""Where does the voltage-channel noise come from? (fw 2.7.2+, step 8)

Captures raw ADC blocks from inputs that add one stage at a time and compares
their white-noise floor (codes rms per sample, from the median power in bands
clear of 25 kHz, its harmonics and the ~61 kHz tone):

    adc       'r adc=0x21C': the AUX path's offset-calibration input (shorted
              inside the chip): the ADC alone, same gain/offset path as AN_A
    inamp     'r el=0,16,14,14': drive on, both in-amp inputs on one electrode,
              so no difference signal: in-amp + ADC
    weak      'r i=50': a normal weak measurement
    strong    'r i=5': a normal strong measurement

If 'adc' is about as noisy as the rest, the ADC sets the floor and more in-amp
gain lowers the noise in the values. If 'inamp' is much noisier than 'adc',
the in-amp (or what reaches its inputs) does, and gain won't help much.

    python tools/noise_source.py --reps 5
"""
import argparse
import csv
import datetime
import math
import os
import statistics as st
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'bootloader'))

CASES = [
    ('adc', 'r adc=0x21C n=2048 w=1000'),
    ('inamp', 'r el=0,16,14,14 n=2048 w=1000'),
    ('inamp_near', 'r el=0,16,1,1 n=2048 w=1000'),
    ('weak', 'r i=50 n=2048 w=1000'),
    ('strong', 'r i=5 n=2048 w=1000'),
]
FS = 160000
BANDS = list(range(4000, 18001, 1000)) + list(range(32000, 44001, 1000)) + list(range(66000, 72001, 1000))


def capture(ser, cmd, timeout=30):
    ser.reset_input_buffer()
    ser.write((cmd + '\n').encode('ascii'))
    buf, hdr, t_end = b'', None, time.monotonic() + timeout
    while time.monotonic() < t_end:
        buf += ser.read(ser.in_waiting or 1)
        while b'\n' in buf:
            raw, buf = buf.split(b'\n', 1)
            line = raw.decode('ascii', 'replace').strip()
            if line.startswith('#ERR'):
                sys.exit(f'{cmd}: {line}')
            if line.startswith('#RAW '):
                hdr = line
            elif line.startswith('#RAWDATA') and hdr:
                return hdr, [int(v) for v in line.split(None, 1)[1].split(',')]
    sys.exit(f'no raw reply to {cmd}')


def tone(x, f):
    n = len(x)
    m = sum(x) / n
    a = 2 * math.pi * f / FS
    c = sum((v - m) * math.cos(a * k) for k, v in enumerate(x))
    s = sum((v - m) * math.sin(a * k) for k, v in enumerate(x))
    return 2 * math.hypot(c, s) / n


def floor(x):
    """White-noise rms per sample: median Hann-windowed band power."""
    n = len(x)
    w = [0.5 - 0.5 * math.cos(2 * math.pi * k / n) for k in range(n)]
    w2 = sum(v * v for v in w)
    m = sum(x) / n
    xs = [(v - m) * wk for v, wk in zip(x, w)]
    ps = []
    for f in BANDS:
        a = 2 * math.pi * f / FS
        c = sum(v * math.cos(a * k) for k, v in enumerate(xs))
        s = sum(v * math.sin(a * k) for k, v in enumerate(xs))
        ps.append((c * c + s * s) / w2)
    return math.sqrt(st.median(ps))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--reps', type=int, default=5)
    ap.add_argument('--label', default='nsrc')
    ap.add_argument('--port')
    ap.add_argument('--out', default=os.path.join(HERE, '..', 'bench', 'raw'))
    a = ap.parse_args()

    import serial
    from spectra_flash import find_port
    ser = serial.Serial(a.port or find_port(), 115200, timeout=0.5)
    os.makedirs(a.out, exist_ok=True)
    stamp = datetime.datetime.now().strftime('%Y%m%d_%H%M%S')
    res = {}
    for name, cmd in CASES:
        rows, hdr0 = [], None
        for r in range(a.reps):
            hdr, x = capture(ser, cmd)
            hdr0 = hdr0 or hdr
            rows.append(x)
        path = os.path.join(a.out, f'{a.label}_{name}_{stamp}.csv')
        with open(path, 'w', newline='') as f:
            w = csv.writer(f)
            w.writerow([f'# {hdr0}', f'# {cmd}'])
            for r, x in enumerate(rows):
                w.writerow([r, 0] + x)
        fl = [floor(x) for x in rows]
        res[name] = (st.fmean(fl), st.fmean(st.fmean(x) for x in rows),
                     st.fmean(tone(x, 25000) for x in rows), st.fmean(st.pstdev(x) for x in rows))
        print(f'{name:11s} floor {res[name][0]:5.2f} codes rms  (spread {min(fl):.2f}-{max(fl):.2f})  '
              f'DC {res[name][1]:7.0f}  25 kHz {res[name][2]:6.1f}  total sd {res[name][3]:6.1f}   {path}', flush=True)
    ser.close()
    if 'adc' in res:
        print()
        for name in res:
            r = res[name][0] / res['adc'][0]
            extra = math.sqrt(max(0.0, res[name][0] ** 2 - res['adc'][0] ** 2))
            print(f'{name:11s} {r:4.2f}x the ADC floor; noise beyond the ADC {extra:5.2f} codes rms')


if __name__ == '__main__':
    main()
