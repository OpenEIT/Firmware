#!/usr/bin/env python3
"""Runs the real bootloader binary in an emulated Cortex-M3 (Unicorn) with a
model of the ADuCM350 UART / flash controller, and drives it with
spectra_flash.py. No hardware needed.

    pip install unicorn pyserial
    python test_emulated.py            (after `make full`)

The model is simple: SysTick follows wall-clock time, flash
erase/write complete instantly, writes must target erased words with WREN
set, and anything below 0x4000 or in the protection page must stay
untouched. It checks the bootloader logic and the protocol, not timing.
"""
import os
import sys
import time
import zlib

from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_MEM_WRITE, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_PC, UC_CPU_ARM_CORTEX_M3

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import spectra_flash as sf  # noqa: E402

UART, WDT, PWR, SYSCLK, GPIO0, DMA = 0x40005000, 0x40002580, 0x40002400, 0x40028000, 0x40020000, 0x40010000
FEE0, FEE1 = 0x40018000, 0x40018100
REQ = 0x20043FF0


class Board:
    def __init__(self, flash):
        self.flash = bytearray(flash)          # persists across resets
        self.req = [0, 0]                      # RAM1 request words (persist, like retained SRAM)
        self.rx, self.tx = bytearray(), bytearray()
        self.errors = []
        self.state = 'off'

    # ---- one power-up / reset ------------------------------------------
    def start(self, from_app=False):
        uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
        uc.mem_map(0, 0x60000)
        uc.mem_write(0, bytes(self.flash))
        uc.mem_map(0x20000000, 0x4000)
        uc.mem_map(0x20040000, 0x4000)
        if from_app:
            self.req = [0xB007104D, (~0xB007104D) & 0xFFFFFFFF]
        uc.mem_write(REQ, self.req[0].to_bytes(4, 'little') + self.req[1].to_bytes(4, 'little'))
        uc.mmio_map(0x40000000, 0x100000, self._rd, None, self._wr, None)
        uc.mmio_map(0xE000E000, 0x1000, self._scs_rd, None, self._scs_wr, None)
        uc.hook_add(UC_HOOK_MEM_WRITE, self._flash_write, begin=0, end=0x5FFFF)
        self.uc = uc
        self.fee = {FEE0: dict(con0=0, sta=0, adr=0, keys=[]), FEE1: dict(con0=0, sta=0, adr=0, keys=[])}
        self.state = 'running'
        self.t_ms = time.monotonic()
        sp = int.from_bytes(self.flash[0:4], 'little')
        pc = int.from_bytes(self.flash[4:8], 'little')
        uc.reg_write(UC_ARM_REG_SP, sp)
        self.pc = pc
        self.app_entry = int.from_bytes(self.flash[0x4004:0x4008], 'little')
        if self.app_entry != 0xFFFFFFFF:                       # stop at the app's first instruction
            e = self.app_entry & ~1
            uc.hook_add(UC_HOOK_CODE, lambda uc, *a: uc.emu_stop(), begin=e, end=e)

    def run(self, n=400000):
        if self.state != 'running':
            return
        try:
            self.uc.emu_start(self.pc | 1, 0xFFFFFFFF, count=n)
            self.pc = self.uc.reg_read(UC_ARM_REG_PC)
        except UcError as e:
            self.pc = self.uc.reg_read(UC_ARM_REG_PC)
            self.state = 'crashed'
            self.errors.append(f'crash {e} at 0x{self.pc:08X}')
            return
        if (self.pc & ~1) == (self.app_entry & ~1) and self.app_entry != 0xFFFFFFFF:
            self.state = 'app'
        self.req = [int.from_bytes(self.uc.mem_read(REQ + 4 * i, 4), 'little') for i in range(2)]
        self.flash = bytearray(self.uc.mem_read(0, 0x60000))

    # ---- peripherals ------------------------------------------------------
    def _rd(self, uc, off, size, _):
        a = 0x40000000 + off
        if a == UART:
            return self.rx.pop(0) if self.rx else 0
        if a == UART + 0x14:                                   # COMLSR
            return 0x60 | (1 if self.rx else 0)
        if a == PWR + 0x10:                                    # OSCCTRL: HFOSCOK
            return 1 << 9
        for base in (FEE0, FEE1):
            if a == base:                                      # FEESTA, clear on read
                s = self.fee[base]['sta']
                self.fee[base]['sta'] = 0
                return s
        return 0

    def _wr(self, uc, off, size, val, _):
        a = 0x40000000 + off
        if a == UART:
            self.tx.append(val & 0xFF)
        elif a == WDT + 0x08 and val != 0:                     # T3CON
            self.errors.append('bootloader wrote the watchdog T3CON')
        for base in (FEE0, FEE1):
            f = self.fee[base]
            if a == base + 0x04:
                f['con0'] = val
            elif a == base + 0x10:
                f['adr'] = (f['adr'] & 0xFFFF0000) | val
            elif a == base + 0x14:
                f['adr'] = (f['adr'] & 0xFFFF) | (val << 16)
            elif a == base + 0x20:
                f['keys'].append(val)
            elif a == base + 0x08 and val:
                ok = f['keys'][-2:] == [0xF456, 0xF123]
                f['keys'] = []
                if val != 1 or not ok:
                    self.errors.append(f'flash command {val} keys={ok}')
                    f['sta'] = 0x04 | 0x10
                    continue
                page = (f['adr'] & ~0x7FF) + (0 if base == FEE0 else 0x40000)
                if page < 0x4000 or page >= 0x3E000:
                    self.errors.append(f'erased protected page 0x{page:05X}')
                uc.mem_write(page, b'\xff' * 0x800)
                f['sta'] = 0x04

    def _flash_write(self, uc, access, addr, size, val, _):
        base = FEE0 if addr < 0x40000 else FEE1
        if not self.fee[base]['con0'] & 0x4:
            self.errors.append(f'flash write at 0x{addr:05X} without WREN')
        if addr < 0x4000 or addr >= 0x3E000:
            self.errors.append(f'write to protected flash 0x{addr:05X}')
        old = int.from_bytes(uc.mem_read(addr, size), 'little')
        if old != (1 << (8 * size)) - 1:
            self.errors.append(f'write to non-erased flash 0x{addr:05X}')
        self.fee[base]['sta'] = 0x08                            # WRDONE

    def _scs_rd(self, uc, off, size, _):
        if off == 0x10:                                        # SysTick CTRL: COUNTFLAG once per real ms
            now = time.monotonic()
            if now - self.t_ms >= 0.001:
                self.t_ms = now
                return 1 << 16
        return 0

    def _scs_wr(self, uc, off, size, val, _):
        if off == 0xD0C and (val & 0x4):                       # AIRCR SYSRESETREQ
            self.state = 'reset'
            self.uc.emu_stop()


class FakeSerial:
    """Enough of serial.Serial for spectra_flash, backed by the emulator."""

    def __init__(self, board):
        self.b = board

    def write(self, data):
        if data == b'u\n':                     # stands in for the app's reply
            self.b.tx += b'#BOOTLOADER\r\n'
            return
        self.b.rx += data

    def _pump(self):
        if self.b.state == 'running' and not self.b.tx:
            self.b.run()

    @property
    def in_waiting(self):
        self._pump()
        return len(self.b.tx)

    def read(self, n=1):
        self._pump()
        out = bytes(self.b.tx[:n])
        del self.b.tx[:n]
        if not out:
            time.sleep(0.001)
        return out

    def reset_input_buffer(self):
        self.b.tx.clear()


class FakeRom:
    """Python model of the ADuCM350 ROM loader (AN-1262): ID, mass erase,
    write, reset. After 'R' the port is handed to the emulated board, which
    boots whatever was written."""

    def __init__(self):
        self.flash = bytearray(b'\xff' * 0x60000)
        self.inbuf, self.out = bytearray(), bytearray()
        self.board = None
        self.log = []

    def write(self, data):
        if self.board:
            self.board.rx += data
            return
        self.inbuf += data
        while True:
            if self.inbuf[:1] == b'\x08':
                del self.inbuf[:1]
                self.out += b'ADuCM350       384C30    \r\n'[:22] + b'\r\n'
                continue
            i = self.inbuf.find(b'\x07\x0e')
            if i < 0 or len(self.inbuf) < i + 3:
                return
            n = self.inbuf[i + 2]
            if len(self.inbuf) < i + 4 + n:
                return
            body = self.inbuf[i + 2:i + 4 + n]
            del self.inbuf[:i + 4 + n]
            if sum(body) & 0xFF:
                self.out += b'\x07'
                continue
            cmd, val, data = chr(body[1]), int.from_bytes(body[2:6], 'big'), body[6:-1]
            self.log.append((cmd, val, len(data)))
            if cmd == 'E':
                self.flash[:] = b'\xff' * 0x60000
            elif cmd == 'W':
                for k, v in enumerate(data):
                    self.flash[val + k] &= v
            self.out += b'\x06'
            if cmd == 'R':
                self.board = Board(self.flash)
                self.board.start()
                self.ser = FakeSerial(self.board)

    @property
    def in_waiting(self):
        return len(self.out) or (self.ser.in_waiting if self.board else 0)

    def read(self, n=1):
        if self.out:
            o = bytes(self.out[:n])
            del self.out[:n]
            return o
        return self.ser.read(n) if self.board else b''

    def reset_input_buffer(self):
        self.out.clear()
        if self.board:
            self.ser.reset_input_buffer()


def run_until(board, states, steps=200):
    for _ in range(steps):
        if board.state in states:
            return
        board.run()


def main():
    bl = sf.Image.load(os.path.join(HERE, 'build', 'spectra_bl.hex'))
    app = sf.Image.load(os.path.join(HERE, '..', 'gcc', 'build_app', 'openeit.hex'))
    blank = bytearray(b'\xff' * 0x60000)
    for a, v in bl.mem.items():
        blank[a] = v
    quiet = lambda *a, **k: None  # noqa: E731
    results = []

    def check(name, cond, board=None):
        errs = board.errors if board else []
        ok = cond and not errs
        results.append(ok)
        print(('PASS ' if ok else 'FAIL ') + name + ('' if not errs else f'  {errs}'))

    # 1. Fresh board (bootloader only): stays in the loader, gets flashed, boots the app.
    b = Board(blank)
    b.start()
    run_until(b, {'app', 'reset', 'crashed'}, steps=20)
    check('no app: bootloader waits instead of jumping', b.state == 'running', b)
    sf.flash_app(FakeSerial(b), app, log=quiet, progress=lambda d, t: None)
    check('flash_app over the bootloader, CRC verified, reset requested', b.state == 'reset', b)
    want = app.span(sf.APP_BASE, app.hi)
    check('flash contents match the app image', bytes(b.flash[sf.APP_BASE:app.hi]) == want, b)
    check('bootloader area untouched', bytes(b.flash[:0x4000]) == bytes(blank[:0x4000]), b)
    b.start()
    run_until(b, {'app', 'reset', 'crashed'})
    check('after reset: window times out and jumps to the app reset handler', b.state == 'app', b)

    # 2. 'u' from the running app: request words set, valid app present.
    b.start(from_app=True)
    sf.flash_app(FakeSerial(b), app, log=quiet, progress=lambda d, t: None)
    check("re-flash entered via the app's 'u' request", b.state == 'reset' and b.req == [0, 0], b)

    # 3. Interrupted upload: erase + part of the image, then power loss.
    b2 = Board(b.flash)
    b2.start(from_app=True)
    ser = FakeSerial(b2)
    ld = sf.Loader(ser, quiet)
    ld.sync(5.0)
    ld.erase(sf.APP_BASE, 4)
    ld.write(sf.APP_BASE + 0x800, app.span(sf.APP_BASE + 0x800, sf.APP_BASE + 0x800 + 248))
    b2.start()                                                   # power cycle
    run_until(b2, {'app', 'reset', 'crashed'}, steps=20)
    check('half-written app: stays in the loader after power-up', b2.state == 'running', b2)
    sf.flash_app(ser, app, log=quiet, progress=lambda d, t: None, enter_from_app=False)
    check('recovered with --no-enter', b2.state == 'reset', b2)

    # 4. Refusals.
    b3 = Board(b2.flash)
    b3.start(from_app=True)
    ld = sf.Loader(FakeSerial(b3), quiet)
    ld.sync(5.0)
    refused = []
    for what, fn in (('erase page 0', lambda: ld.erase(0, 1)),
                     ('erase parity area', lambda: ld.erase(0x3E000, 1)),
                     ('write bootloader', lambda: ld.write(0x800, b'\0' * 8)),
                     ('write unaligned', lambda: ld.write(0x4002, b'\0' * 4)),
                     ('write over data', lambda: ld.write(0x4000, b'\0' * 4)),
                     ('ROM verify', lambda: ld.command('V', 0x80000000, b'\0' * 4))):
        try:
            fn()
            refused.append((what, False))
        except sf.FlashError:
            refused.append((what, True))
    for what, ok in refused:
        check(f'refuses: {what}', ok, b3)
    ser = FakeSerial(b3)
    ser.write(b'\x07\x0e\x05R\x00\x00\x00\x01\x00')               # bad checksum
    r = b''
    for _ in range(50):
        r += ser.read(1)
        if r:
            break
    check('bad checksum gets BEL', r == b'\x07', b3)
    crc_all = ld.crc(0, 0x4000)
    check('C command matches zlib over the bootloader', crc_all == zlib.crc32(bytes(b3.flash[:0x4000])), b3)

    # 5. Image checks.
    check('check_app rejects a standalone (0x0) image',
          bool(sf.check_app(sf.Image.load(os.path.join(HERE, '..', 'gcc', 'build', 'openeit.hex')))))
    full = sf.Image.load(os.path.join(HERE, 'build', 'spectra_full.hex'))
    check('check_full accepts bootloader+app', not sf.check_full(full))
    bad = sf.Image(dict(full.mem))
    bad.mem[0x5FFE8] = 0
    check('check_full refuses the SWD-disable word', bool(sf.check_full(bad)))

    # 6. V4 ROM loader path with the full image, verified through the new bootloader.
    rom = FakeRom()
    sf.flash_rom(rom, full, log=quiet, progress=lambda d, t: None)
    wrote = [v for c, v, _ in rom.log if c == 'W']
    check('ROM path: mass erase first, page 0 written last',
          rom.log[0][:2] == ('E', 0) and wrote[-1] < 0x800 and min(wrote[:-1]) >= 0 and
          all(v >= 0x800 for v in wrote[:len(wrote) - sum(1 for v in wrote if v < 0x800)]))
    check('ROM path: CRC read back through the bootloader, then reset',
          rom.board is not None and rom.board.state == 'reset', rom.board)
    check('ROM path: flash matches the full image',
          bytes(rom.flash[:full.hi]) == full.span(0, full.hi))

    print(f'\n{sum(results)}/{len(results)} passed')
    return 0 if all(results) else 1


if __name__ == '__main__':
    sys.exit(main())
