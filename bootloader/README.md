# Spectra UART bootloader

Update the OpenEIT firmware over the board's USB serial port, with no J-Link and no buttons. It works the same on Spectra V3 and V4.

You install the bootloader once with a J-Link. After that, the dashboard (or one command) sends `u`, the running firmware hands over to the bootloader, and the new firmware goes down the same USB cable the data comes up.

## How it works

```
Flash (ADuCM350, 2 KB pages)
0x00000 ┌───────────────────────────┐
        │ bootloader  (16 KB)       │  page 0 = vector table only, 0x7F8/0x7FC erased
0x04000 ├───────────────────────────┤
        │ app  (up to 232 KB)       │  vector table at 0x4000
0x3E000 ├───────────────────────────┤
        │ flash-0 parity area       │  never written
0x40000 ├───────────────────────────┤
        │ flash 1                   │  never written; 0x5FFE8 holds the SWD-disable key
0x60000 └───────────────────────────┘
```

- **After any reset** the bootloader listens on the UART for half a second. If nothing asks for it, it starts the app.
- **If the app is missing or half-written** (for example the cable came out mid-update), the bootloader stays put and waits for the host. A failed update never bricks the board.
- **From the running app**, the serial command `u` makes the firmware reply `#BOOTLOADER` and jump into the bootloader, which then waits 30 seconds for the host.
- The host tool (`spectra_flash.py`) erases the app area, writes the new image (the vector-table page last), reads back a CRC-32 of the whole image, and resets the board.

The bootloader only ever erases or writes 0x4000–0x3DFFF. It never touches itself, the parity area, flash 1, or the SWD-disable word, so the J-Link always keeps working. It only kicks the watchdog and never reconfigures it, so the app can still switch the watchdog off as it does today.

## What you need

- The GCC toolchain from [../gcc/README.md](../gcc/README.md). You only need this to build images.
- Python 3 with pyserial: `pip install pyserial`
- Nothing to look up for the port: the tool finds the board's USB-serial chip (FTDI) by itself. If more than one FTDI port is plugged in, it lists them and asks you to name one (`PORT=COM3` for make, or `COM3` before the image name).

> **Windows:** Python is usually `python` rather than `python3`, so add `PYTHON=python` to the `make` commands below. For example, `make BOOTLOADER=1 upload PYTHON=python`.

Close the dashboard, or any other program using the port, before running the commands below. Only one program can open a COM port at a time.

## One-time install (J-Link)

Do this once per board, V3 or V4. It programs the bootloader and a matching app together:

```bash
cd bootloader
make flash-full                 # Windows: make flash-full JLINK="/c/Program Files/SEGGER/JLink_V998/JLink.exe" PYTHON=python
```

This builds the app for the bootloader (`make BOOTLOADER=1` in `gcc/`), merges it with the bootloader into `build/spectra_full.hex`, and flashes it. Unplug the board's USB while the J-Link is connected, as you do for normal flashing.

Check the result: open the dashboard or a terminal and send `v`. You should see the usual `#OpenEIT ...` status line.

## Updating the firmware over USB

From `gcc/`:

```bash
make BOOTLOADER=1 upload            # finds the port; or PORT=COM3
```

Typical output:

```
using COM3
waiting for the bootloader ...
  SPECTRA-BL     100
erasing 0x04000-0x10000 (24 pages) ...
  writing 47104/47104 bytes  100%
verifying ...
  CRC32 0x........ OK
done - the app starts in about half a second.
```

Or run the tool directly with any image built by `make BOOTLOADER=1`:

```bash
python spectra_flash.py flash ../gcc/build_app/openeit.hex
```

> **Build with `BOOTLOADER=1`.** A normal `make` links the app at 0x0, over the bootloader. The tool refuses those images. `make BOOTLOADER=1` puts its output in `gcc/build_app/`, separate from the J-Link build in `gcc/build/`.

> **`make flash` (J-Link, standalone) removes the bootloader.** To put it back, run `make flash-full` from `bootloader/`.

## Recovery

| Situation | What to do |
|---|---|
| The update stopped part-way (cable, crash, closed window) | Run the same command again with `--no-enter`: `python spectra_flash.py flash --no-enter ../gcc/build_app/openeit.hex`. The board is already sitting in the bootloader. |
| The new app starts but doesn't answer `u` (hangs, crashes at boot) | **V4:** use the ROM loader (next section). **V3:** reflash with the J-Link (`make flash-full`). If the board is powered from its battery so the USB-serial chip stays connected, you can also start the tool and then power-cycle the board: the tool catches the half-second window after reset. |
| Not sure what's on the board | `python spectra_flash.py info` prints which loader answers, then resets the board. |

## Spectra V4: the ROM loader

The ADuCM350 also has a serial loader in ROM (Analog Devices AN-1262). V4 has BOOT and RESET buttons to reach it:

1. Hold **BOOT**, tap **RESET**, release **BOOT**.
2. From `bootloader/`, run:
   ```bash
   make upload-rom
   ```

This mass-erases the chip, writes the bootloader and app together (`build/spectra_full.hex`), and resets. It then catches the new bootloader's half-second window to read back a CRC, because the ROM loader can't do that itself. You can send a standalone image (a normal `make`) the same way: `python spectra_flash.py flash --rom ../gcc/build/openeit.hex`.

> **Not yet tested on hardware.** The ROM path follows AN-1262. The V4 schematic has R412/R413 (not fitted) to route the FTDI to P3.6/P3.7, in case the ROM loader turns out not to use P0.6/P0.7. If `info --rom` gets no answer with BOOT held, that is the first thing to check.

V3 has no BOOT button: its BOOT ball (N2) isn't connected. That's why the bootloader exists.

## For the dashboard

The `u` command uses the same two-byte format as the other commands: send `u\n`. Send only those two bytes, then wait for the reply. The app's UART driver has a 2-byte receive buffer that it reads only between measurement frames, and in firmware built before this bootloader, a third byte arriving before then locked it up (`while(1)` in the SDK's `uart.c`). The current `sdk/src/uart.c` drops extra bytes instead, but the flash tool stays careful so it also works with older firmware. The firmware replies `#BOOTLOADER` before handing over. On a board without the bootloader, or a standalone build, it replies `#ERR no bootloader ...` and keeps running.

The flashing code can be imported and given the port the dashboard already has open:

```python
import serial
from spectra_flash import Image, flash_app, find_port, FlashError

ser = serial.Serial(find_port(), 115200, timeout=0.05)   # or the dashboard's own port
try:
    flash_app(ser, Image.load('openeit.hex'),
              log=print,                                   # status lines
              progress=lambda done, total: ...)            # bytes written so far
except FlashError as e:
    ...                                                     # safe to retry
```

`flash_app` sends `u` itself (pass `enter_from_app=False` if the board is already in the bootloader). It returns once the board has reset into the new app. After that, wait about a second, then send `v` to confirm the new `fw=` version.

## Protocol

Packets use the AN-1262 format, so one host tool speaks to both loaders. Settings: 115200 baud, 8N1. The host sends `0x08` to sync. The loader replies with a 24-byte ID: `SPECTRA-BL     100` from this bootloader, or `ADuCM350...` from the ROM.

```
0x07 0x0E  N  CMD  V[31:24] V[23:16] V[15:8] V[7:0]  DATA[N-5]  CS
CS = -(N + CMD + V bytes + DATA) mod 256.   Reply: ACK 0x06 or BEL 0x07
```

| Cmd | Data | Bootloader | ROM loader |
|---|---|---|---|
| `E` | 1 byte: page count | Erases pages from address V. Only allowed inside the app area. 0 pages erases the whole app area. | 0 pages with V = 0 erases the whole chip. |
| `W` | 1–250 bytes | Writes them at V. The address must be 4-byte aligned, inside the app area, and onto erased flash. The bootloader reads the data back to check it. | Writes them at V. |
| `C` | 4 bytes: length | Replies ACK and then the CRC-32 (zlib) of V..V+length, big-endian. | — |
| `R` | — | Resets. The app starts after the half-second window. | Resets. |
| `V` | — | BEL (not implemented) | Checks a page signature |

## Files

| File | What it is |
|---|---|
| `bootloader.c`, `bootloader.ld` | The bootloader itself (about 1.7 KB, bare metal, no SDK drivers) |
| `bl_shared.h` | Flash map, magic numbers and timeouts, shared with the app |
| `bl_entry.c`, `bl_entry.h` | App side: `bl_present()` / `bl_enter()`, used by the `u` command in `Source/Spectra.c` |
| `app_0x4000.ld` | Linker script for the app under the bootloader. `gcc/Makefile` uses it when `BOOTLOADER=1` |
| `spectra_flash.py` | Host tool: flash, info, check, merge |
| `flash_bl.jlink`, `flash_full.jlink` | J-Link scripts for `make flash` and `make flash-full` |
| `test_emulated.py` | Runs the built bootloader in an emulated Cortex-M3 and drives it with `spectra_flash.py`: updates, interruptions, refusals, ROM path. Needs `pip install unicorn`. |

## Make targets (run in `bootloader/`)

| Target | Does |
|---|---|
| `make` | Builds `build/spectra_bl.hex` (bootloader only, padded to 16 KB) |
| `make full` | Builds the app with `BOOTLOADER=1` and writes `build/spectra_full.hex` / `.bin` |
| `make flash` | J-Link: installs the bootloader only. The app area is left alone. |
| `make flash-full` | J-Link: installs the bootloader and the app |
| `make upload [PORT=COM3]` | Builds the app and sends it over serial |
| `make upload-rom [PORT=COM3]` | V4 ROM loader: sends bootloader and app |
