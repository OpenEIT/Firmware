"""Repeat 'r ch=b' raw captures of whole imaging measurements (fw 2.3.2+).

Each capture is one measurement exactly as imaging runs it (TIA block, then
AN_A block, current 'm' settings). Repeating it lets window shapes and
estimators be compared offline on the same data (tools/raw_noise.py).

    python tools/raw_repeat.py --i 5 50 100 --reps 20 --label rep

Writes bench/raw/<label>_i<i>_<date>.csv: a '# #RAW ...' header row from the
first capture, then one row per capture: rep, t_s, sample0, sample1, ...
"""
import argparse
import csv
import datetime
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'bootloader'))


def capture(ser, i, timeout=30):
    """One 'r i=<i> ch=b' capture: returns (header line, list of codes)."""
    ser.reset_input_buffer()
    ser.write(f'r i={i} ch=b\n'.encode('ascii'))
    buf, hdr, t_end = b'', None, time.monotonic() + timeout
    while time.monotonic() < t_end:
        buf += ser.read(ser.in_waiting or 1)
        while b'\n' in buf:
            raw, buf = buf.split(b'\n', 1)
            line = raw.decode('ascii', 'replace').strip()
            if line.startswith('#ERR'):
                sys.exit(line)
            if line.startswith('#RAW '):
                hdr = line
            elif line.startswith('#RAWDATA') and hdr:
                return hdr, [int(v) for v in line.split(None, 1)[1].split(',')]
    sys.exit(f'no raw reply for i={i}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--i', type=int, nargs='+', default=[5], help='measurement indices')
    ap.add_argument('--reps', type=int, default=20)
    ap.add_argument('--label', default='rep')
    ap.add_argument('--port')
    ap.add_argument('--setting', help="an 'm ...' line sent first (fw 2.3.0+), e.g. 'm k=0 j=0'")
    ap.add_argument('--out', default=os.path.join(HERE, '..', 'bench', 'raw'))
    a = ap.parse_args()

    import serial
    from spectra_flash import find_port
    ser = serial.Serial(a.port or find_port(), 115200, timeout=0.5)
    if a.setting:
        sys.path.insert(0, HERE)
        from bench_frames import send_setting
        send_setting(ser, a.setting)
    os.makedirs(a.out, exist_ok=True)
    stamp = datetime.datetime.now().strftime('%Y%m%d_%H%M%S')
    for i in a.i:
        path = os.path.join(a.out, f'{a.label}_i{i}_{stamp}.csv')
        t0, rows, hdr0 = time.monotonic(), [], None
        for r in range(a.reps):
            hdr, x = capture(ser, i)
            hdr0 = hdr0 or hdr
            rows.append([r, f'{time.monotonic() - t0:.3f}'] + x)
            print(f'  i={i} capture {r + 1}/{a.reps}: {len(x)} samples', flush=True)
        with open(path, 'w', newline='') as f:
            w = csv.writer(f)
            w.writerow([f'# {hdr0}'] + ([f'# {a.setting}'] if a.setting else []))
            w.writerows(rows)
        print(f'saved {path}')
    ser.close()


if __name__ == '__main__':
    main()
