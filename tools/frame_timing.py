"""Frame period on the host clock against the board's own clock (fw 2.6.0+).

For each 'm ...' setting (sent with p=1), times the '#PROF' lines as they
arrive and reads the board's 'period=' (start to start, from its cycle
counter). With q=1 in the setting, frames print no values, so the serial
line carries only the '#PROF' lines.

    python tools/frame_timing.py "m v=416" "m v=288" "m v=288 q=1" --frames 6
"""
import argparse
import os
import re
import statistics
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bench_frames as bf  # noqa: E402

RESET = 'm i=64 v=288 s=0 a=0 w=2 k=8 g=4 j=8 e=8 x=800 q=0 p=1'   # fw 2.6.1 defaults


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('settings', nargs='+')
    ap.add_argument('--frames', type=int, default=6)
    a = ap.parse_args()
    import serial
    ser = serial.Serial(bf.find_port(), 115200, timeout=0.5)
    for st in a.settings:
        bf.send_setting(ser, RESET)
        bf.send_setting(ser, st + ' p=1')
        ser.reset_input_buffer()
        host, board, buf = [], [], b''
        t_end = time.monotonic() + 30
        while len(host) < a.frames + 2 and time.monotonic() < t_end:
            c = ser.read(ser.in_waiting or 1)
            if not c:
                continue
            buf += c.replace(b'\r', b'\n')
            while b'\n' in buf:
                raw, buf = buf.split(b'\n', 1)
                line = raw.decode('ascii', 'replace')
                if line.startswith('#PROF'):
                    host.append(time.monotonic())
                    m = re.search(r'period=(\d+)', line)
                    board.append(int(m.group(1)) / 1e6 if m else float('nan'))
        dts = [host[k] - host[k - 1] for k in range(2, len(host))]
        if not dts:
            print(f'{st:28s} no #PROF lines')
            continue
        # whole-run average: arrival gaps follow the USB driver's blocks, not frames
        h = (host[-1] - host[2]) / (len(host) - 3) if len(host) > 3 else statistics.median(dts)
        b = statistics.median(board[2:])
        print(f'{st:28s} host {h:.3f} s  board {b:.3f} s  host/board {h / b:.3f}')
    bf.send_setting(ser, RESET.replace('p=1', 'p=0'))
    ser.close()


if __name__ == '__main__':
    main()
