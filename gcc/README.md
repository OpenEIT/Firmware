# GCC build (no IDE)

A plain `arm-none-eabi-gcc` and `make` build of the Spectra/OpenEIT ADuCM350 firmware. Segger Embedded Studio isn't needed (you can still use it, or VS Code with Cortex-Debug, to debug the ELF).

```sh
brew install --cask gcc-arm-embedded      # or: apt install gcc-arm-none-eabi libnewlib-arm-none-eabi
cd gcc
make            # build/openeit.elf, .hex, .bin and a .map file
make check      # checks the image against the ADuCM350 boot rules
make flash      # J-Link. Unplug the board's USB first (FTDI RTS/CTS share the SWD pins)
```

**Windows:** install the toolchain, make and Python with winget (`Arm.GnuArmEmbeddedToolchain`, `ezwinports.make`, `Python.Python.3.12`). Run the build from Git Bash or an MSYS2 shell, not PowerShell. Pass the J-Link and Python names explicitly:

```sh
make flash JLINK="/c/Program Files/SEGGER/JLink_V998/JLink.exe"
make check PYTHON=python
```

**Status:** flashed and confirmed working on a Spectra board on 3 Dec 2026. The board streamed frames to the OpenEIT dashboard.

## Why the SES port didn't boot

1. **The page-0 signature wasn't kept free.**
   After the user-mode kernel runs, the ADuCM350 boot kernel computes a CRC32 of flash page 0 and compares it with the word at `0x7FC`. If they don't match, it won't jump to user code. If the word is `0xFFFFFFFF`, it skips the check (AN-1263).
   The IAR `.icf` keeps page 0 for the vector table and leaves `0x7F8`/`0x7FC` erased. SES's generated `flash.ld` packs code straight after the vectors, so ordinary code bytes end up at `0x7FC`.
   `ADuCM350.ld` puts only the IVT in page 0, writes `0xFFFFFFFF` to both signature words, and starts code at `0x800`.
2. **There were two vector tables in `.vectors`.**
   SES's `Cortex_M_Startup.s` (`_vectors`, which goes `Reset_Handler` → `SystemInit` → `_start`) and ADI's `sdk/src/startup.c` (`__vector_table`, which goes `ResetISR`) were both linked. This build uses only ADI's `startup.c`, through its `__GNUC__` path.
3. **printf used semihosting.**
   `test_Fail`/`test_Pass` call `printf`. Built with SEMIHOST I/O, that runs `BKPT 0xAB`, which HardFaults when no debugger is attached. `syscalls.c` throws the output away instead. The data path (`test_print` → UART) isn't affected.
4. **The protected flash words are never written.**
   `0x5FFE8`–`0x5FFF7` (the SWD-disable key, flash keys and write protect) stay erased. `make check` will fail if anything lands there.

## Files

- `ADuCM350.ld` is the linker script. It mirrors `Setup/ADuCM350BBCZ.icf`.
- `syscalls.c` contains the newlib-nano stubs.
- `cmsis/` holds the CMSIS-Core headers and the 5 CMSIS-DSP sources the firmware uses (CMSIS 5.9.0, Apache-2.0).
- `check_image.py` checks the image against the boot rules. It uses only the Python standard library.
- `flash.jlink` is the J-Link command file.
