"""Quick probe of imaging settings on one image (fw 2.5.0+), no flashing.

For each 'm ...' setting: send it (with p=1), record a few frames, and report
the frame time, the '#PROF' phase times, any failed or zero values, and the
values against the first setting (median ratio and the spread across channels).
A probe, not a value check: use 'bench_frames.py interleave' for that.

    python tools/meas_probe.py "m" "m e=0" "m e=4" "m j=8" --frames 4
Every setting starts from the defaults ('m' args left out keep the board's
current value, so each one lists what it changes and the script resets the
rest first with --reset).
"""
import argparse
import os
import statistics
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bench_frames as bf  # noqa: E402

DEFAULT = 'm i=32 v=64 s=0 a=0 w=2 k=8 g=4 j=8 e=8 x=800 q=0 p=1'   # fw 2.13.0 defaults


def run(ser, setting, n_frames, timeout=30):
    bf.send_setting(ser, DEFAULT)
    if setting.strip() != 'm':
        bf.send_setting(ser, setting + ' p=1')
    ser.reset_input_buffer()
    frames, profs, bad, buf = [], [], 0, b''
    t_end = time.monotonic() + timeout
    while len(frames) < n_frames + 1 and time.monotonic() < t_end:
        chunk = ser.read(ser.in_waiting or 1)
        if not chunk:
            continue
        buf += chunk.replace(b'\r', b'\n')
        while b'\n' in buf:
            raw, buf = buf.split(b'\n', 1)
            line = raw.decode('ascii', 'replace').strip()
            if 'FAIL' in line.upper() or 'TIMEOUT' in line.upper():
                bad += 1
            if line.startswith('#PROF'):
                profs.append(line)
            vals = bf.parse_frame(line)
            if vals is not None:
                frames.append((time.monotonic(), vals))
    frames = frames[1:]
    return frames, profs[1:], bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('settings', nargs='+')
    ap.add_argument('--frames', type=int, default=4)
    ap.add_argument('--port')
    a = ap.parse_args()
    import serial
    port = a.port or bf.find_port()
    ser = serial.Serial(port, 115200, timeout=0.5)
    ref = None
    for st in a.settings:
        frames, profs, bad = run(ser, st, a.frames)
        if not frames:
            print(f'{st:28s} NO FRAMES  bad lines {bad}')
            continue
        n = len(frames[0][1])
        frames = [f for f in frames if len(f[1]) == n]
        dts = [frames[i][0] - frames[i - 1][0] for i in range(1, len(frames))]
        means = [statistics.mean(f[1][c] for f in frames) for c in range(n)]
        zeros = sum(1 for f in frames for v in f[1] if v == 0)
        if ref is None:
            ref = means
        r = sorted(m / q for m, q in zip(means, ref) if q > 0)
        med = r[len(r) // 2]
        p10, p90 = r[len(r) // 10], r[(9 * len(r)) // 10]
        prof = profs[-1].replace('#PROF ', '') if profs else ''
        # whole-run average: arrival gaps follow the USB driver's blocks, not frames
        ft = (frames[-1][0] - frames[0][0]) / (len(frames) - 1) if dts else float('nan')
        print(f'{st:28s} frame {ft:.3f} s  ratio {med:.4f} ({p10:.4f}-{p90:.4f})  '
              f'zeros {zeros}  bad {bad}  | {prof}')
    bf.send_setting(ser, DEFAULT.replace('p=1', 'p=0'))
    ser.close()


if __name__ == '__main__':
    main()
