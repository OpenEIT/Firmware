# OpenEIT / Spectra firmware: notes for Claude Code

ADuCM350 (Cortex-M3) firmware for the Spectra EIT board, built with arm-none-eabi-gcc and make.
Jean works on Windows in PowerShell. Use `PYTHON=python`, and pass the J-Link path explicitly:
`JLINK="C:/Program Files/SEGGER/JLink_V998/JLink.exe"`.

## Current work
**Speeding up imaging acquisition.** The running log, status table and next steps are in
`docs/acquisition_log.md`. Read it first. After every step or measurement, update it:
add a dated entry at the top of the Log section, refresh the status table, and keep the to-do list current.

## Layout
- `Source/`: the app. `Spectra.c` holds the main loop and modes; `sequences.h` holds the AFE sequencer programs; `lookup.h` holds the electrode tables; `version.h` holds `FW_VERSION`.
- `gcc/`: Makefile and linker script. `make` builds a standalone image at 0x0 (J-Link). `make BOOTLOADER=1` builds `build_app/openeit.hex` at 0x4000, for the serial bootloader.
- `bootloader/`: the UART bootloader and `spectra_flash.py`. See `bootloader/README.md`.
- `tools/bench_frames.py`: records frames from the board and compares firmware versions (frame time, per-channel noise).
- `bench/`: recordings from `bench_frames.py`.
- `sdk/`: Analog Devices SDK. `sdk/src/uart.c` is patched to drop bytes on RX overflow instead of `while(1)`.

## Build, flash, measure
```
cd gcc; make BOOTLOADER=1 upload PYTHON=python; cd ..        # build + flash over USB (dashboard closed)
python tools\bench_frames.py record --label fw2.0.1 --frames 20
python tools\bench_frames.py compare fw2.0.0 fw2.0.1
python tools\bench_frames.py interleave fw2.0.0=bench\hex\fw2.0.0.hex fw2.0.1=bench\hex\fw2.0.1.hex --rounds 2 --frames 10
```
- Value checks: use `interleave` (A B B A flashing, pooled ratio against the same-image run-to-run change). Values step by up to 12 % between separate runs while the saline settles, so a single before/after `compare` can mislead. Copy each built `gcc/build_app/openeit.hex` into `bench/hex/<version>.hex`.
- fw 2.3.0+ imaging settings change at run time with `m` (block lengths and waits; see `meas_config` in `Spectra.c`). To compare two settings without reflashing: `interleave v640="m v=640" v320="m v=320"`. `m p=1` prints a `#PROF` line per frame with the time per phase. `python tools\meas_probe.py "m" "m e=8"` runs a few frames per setting and reports frame time, failures and value ratios.
- To build an older version for comparison, use `git stash`, then build and upload, then `git stash pop`.
- Bump `FW_VERSION` in `Source/version.h` for every firmware change that gets flashed and measured.
- The board boots into mode `d` (16 electrodes, 192 values per frame).

## Rules
- **Serial commands are exactly two bytes**, a letter plus `\n`. Wait for the reply before sending another. Older firmware freezes on a third byte.
- **Only one program can use COM3 at a time.** Close the dashboard before flashing or benching.
- **The J-Link and USB serial can't be used together** on V3. The USB serial shares pins with SWD. The J-Link needs the board powered from the battery, with USB unplugged.
- **Never write flash 0x5FFE8–0x5FFF7** (SWD-disable key, flash keys). Page 0 holds only the vector table, and 0x7F8/0x7FC stay 0xFFFFFFFF. The bootloader owns 0x0000–0x3FFF; the app runs 0x4000–0x3DFFF.
- **Value checks need a fixed load** (saline phantom or resistor network). Open-circuit recordings are good for timing only.
- **The stack is 2 KB.** `multiplex_adg732` already uses about 850 bytes. Check `-fstack-usage` when adding locals or buffers.
- **Files use CRLF line endings.** Keep them.
- **Commit or push only when Jean asks.**
- **This repository is public. Keep all hardware specifics out of it:** no part numbers, designators, nets, values, placement, change lists or hardware to-dos, and no references to the hardware repository's files. Hardware context is kept privately elsewhere. Firmware and firmware test results stay here.
- **Ideas from a private contributor's modified firmware informed this work.** Don't name that person in code, commits or docs.
