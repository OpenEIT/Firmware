#!/usr/bin/env python3
"""Sanity-check an ADuCM350 Intel-HEX image against the boot-kernel rules.

Usage: python3 check_image.py build/openeit.hex

Checks:
  * initial SP is inside RAM0 (0x20000000-0x20004000)
  * reset vector is a Thumb address inside the image
  * 0x7F8 and 0x7FC (page-0 signatures) are 0xFFFFFFFF or unprogrammed,
    so the kernel skips the page-0 CRC (AN-1263)
  * nothing is programmed at 0x5FFE8-0x5FFF7 (JTAG-disable key, flash keys,
    write protect). A non-0xFF word at 0x5FFE8 locks out SWD.
Pure-stdlib; no intelhex package needed.
"""
import sys


def load_ihex(path):
    mem, base = {}, 0
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line.startswith(':'):
                continue
            raw = bytes.fromhex(line[1:])
            n, addr, rtype, data = raw[0], (raw[1] << 8) | raw[2], raw[3], raw[4:4 + raw[0]]
            if rtype == 0:
                for i, b in enumerate(data):
                    mem[base + addr + i] = b
            elif rtype == 2:
                base = int.from_bytes(data, 'big') << 4
            elif rtype == 4:
                base = int.from_bytes(data, 'big') << 16
    return mem


def word(mem, a):
    bs = [mem.get(a + i) for i in range(4)]
    if all(b is None for b in bs):
        return None
    return int.from_bytes(bytes(0xFF if b is None else b for b in bs), 'little')


def main(path):
    mem = load_ihex(path)
    ok = True

    def report(cond, msg):
        nonlocal ok
        print(('  OK   ' if cond else '  FAIL ') + msg)
        ok &= cond

    print(f'{path}: {len(mem)} bytes, 0x{min(mem):05X}-0x{max(mem):05X}')
    sp, rv = word(mem, 0), word(mem, 4)
    report(sp is not None and 0x20000000 < sp <= 0x20004000, f'initial SP = 0x{sp or 0:08X} (RAM0)')
    report(rv is not None and rv & 1 and (rv & ~1) in mem, f'reset vector = 0x{rv or 0:08X} (Thumb, in image)')
    for a, name in ((0x7F8, 'reverse signature'), (0x7FC, 'page-0 CRC signature')):
        w = word(mem, a)
        report(w in (None, 0xFFFFFFFF),
               f'0x{a:03X} {name} = ' + ('unprogrammed' if w is None else f'0x{w:08X}')
               + ('' if w in (None, 0xFFFFFFFF) else '  <- kernel will refuse to boot unless this is a valid CRC32'))
    used = [a for a in range(0x5FFE8, 0x5FFF8) if a in mem and mem[a] != 0xFF]
    report(not used, 'protection words 0x5FFE8-0x5FFF7 erased (SWD stays enabled)')
    page0_code = [a for a in range(0x134, 0x7F8) if a in mem and mem[a] != 0xFF]
    print(f'  info page 0 beyond IVT: {len(page0_code)} programmed bytes (IAR build: 0)')
    print('PASS' if ok else 'FAILED')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
