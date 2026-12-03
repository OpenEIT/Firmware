EIT Firmware
============

Firmware for the Spectra / OpenEIT ADuCM350 board. It builds with free, open tools only: `arm-none-eabi-gcc` and `make`. IAR and Segger Embedded Studio aren't needed.

**Step-by-step setup, build and flash guide (Windows, macOS, Linux): [gcc/README.md](gcc/README.md).** In short:

```sh
cd gcc
make            # build/openeit.hex, .bin and .elf
make check      # checks the image against the ADuCM350 boot-kernel rules
make flash      # SEGGER J-Link. Unplug the board's USB first.
```

## Layout

- `Source/` is the application: `Spectra.c`, the measurement modes, and the electrode lookup tables.
- `sdk/` is the Analog Devices ADuCM350 SDK: drivers, headers and examples.
- `gcc/` holds the GCC build: linker script, Makefile, syscalls, the CMSIS subset, and the flash and check scripts.
- `Setup/ADuCM350BBCZ.icf` is the original IAR linker config. It's kept as a reference for the memory layout.
- `downloads/` contains ADI documentation (datasheet, UG-587, app notes) and the eval-kit software.
