# Building and flashing the Spectra / OpenEIT firmware

This guide covers building the ADuCM350 firmware with free tools and programming it onto a Spectra board with a SEGGER J-Link. You don't need IAR or Segger Embedded Studio.

You only need to do the **one-time setup** once per computer. After that, building and flashing takes a few minutes.

---

## What you need

| Item | Why |
|---|---|
| **Arm GNU Toolchain** (`arm-none-eabi-gcc`) | Compiles the firmware |
| **GNU make** | Runs the build |
| **Git** | Downloads the code. On Windows it also gives you Git Bash, a terminal the build needs |
| **Python 3** | Runs the image check (`check_image.py`) |
| **SEGGER J-Link Software** | Programs the board |
| **J-Link probe** and the board's SWD cable | Hardware for programming |
| A **charged battery** for the board | The board must run on battery while flashing (see Step 4) |

---

## One-time setup

### Windows

1. Open **PowerShell** and run each of these lines:
   ```powershell
   winget install Git.Git
   winget install Arm.GnuArmEmbeddedToolchain
   winget install ezwinports.make
   winget install Python.Python.3.12
   ```
2. Install the **J-Link Software and Documentation Pack** from https://www.segger.com/downloads/jlink/. Accept the defaults.
3. **Close and reopen** any terminal windows so they pick up the new programs.
4. Open **Git Bash**. Press the Windows key, type `Git Bash`, and press Enter. Alternatively, right-click inside a folder and choose *Open Git Bash here*.
   Use Git Bash (or an MSYS2 terminal) for every step below, **not PowerShell**.
5. Check that everything is installed:
   ```bash
   arm-none-eabi-gcc --version
   make --version
   python --version
   ls -d /c/Program\ Files*/SEGGER/*/JLink.exe
   ```
   Each command should print a version number or a path.
   Write down the J-Link path the last command printed, for example `/c/Program Files/SEGGER/JLink_V998/JLink.exe`. You'll need it in Step 5.
   If `arm-none-eabi-gcc` isn't found, add the toolchain's `bin` folder to your PATH. It's usually `C:\Program Files (x86)\Arm GNU Toolchain arm-none-eabi\<version>\bin`.

### macOS

```bash
brew install --cask gcc-arm-embedded
brew install --cask segger-jlink
brew install git python make
```

### Linux (Ubuntu/Debian)

```bash
sudo apt install gcc-arm-none-eabi libnewlib-arm-none-eabi make git python3
```

Then install J-Link from https://www.segger.com/downloads/jlink/ (download the `.deb` package).

---

## Step 1: Get the code

The first time:
```bash
git clone https://github.com/OpenEIT/Firmware.git
cd Firmware/gcc
```

If you already have a copy:
```bash
cd Firmware
git pull
cd gcc
```

## Step 2: Build

```bash
make
```

The build prints a lot of warnings. They come from Analog Devices' SDK code and are harmless. It has worked if it ends with a memory table like this:

```
Memory region         Used Size  Region Size  %age Used
           PAGE0:         308 B       2040 B     15.10%
             SIG:           8 B          8 B    100.00%
           FLASH:       43448 B       246 KB     17.25%
            RAM0:         16 KB        16 KB    100.00%
```

The output goes in `build/`: `openeit.hex`, `openeit.bin`, `openeit.elf` and `openeit.map`. RAM0 shows 100% only because the stack is reserved at the top of RAM. That's expected.

## Step 3: Check the image

```bash
make check                  # macOS / Linux
make check PYTHON=python    # Windows
```

The output must end with **`PASS`**. This check stops you flashing an image that the chip's boot ROM would refuse to run, or one that would lock out the debugger.

## Step 4: Connect the hardware

1. Plug the J-Link into the computer and into the board's **SWD2** header.
2. **Unplug the board's micro-USB cable.** The USB-serial chip shares pins with SWD. While USB is plugged in, the J-Link can't connect.
3. Power the board from its **battery**, with the power switch **on**. If the J-Link reports a target voltage (VTref) of 0 V or about 2.6 V, the battery is flat. Charge it and try again.

## Step 5: Flash

macOS / Linux:
```bash
make flash
```

Windows (use the J-Link path you wrote down during setup, **in quotes**):
```bash
make flash JLINK="/c/Program Files/SEGGER/JLink_V998/JLink.exe"
```

If `make flash` fails on Windows with "The system cannot find the file specified", run J-Link directly instead:
```bash
"/c/Program Files/SEGGER/JLink_V998/JLink.exe" -device ADuCM350 -if SWD -speed 4000 -autoconnect 1 -CommandFile flash.jlink
```

**What success looks like:**
- `Found Cortex-M3 r2p1, Little endian.`
- `Flash download: ... O.K.`
- **`Verify successful.`**

## Step 6: Test

1. Plug the board's micro-USB back in.
2. Open the OpenEIT dashboard and select the board's serial port. The firmware uses 115200 baud.
3. Start a measurement. The default mode is `a`. Data frames should start arriving.

---

## Updating over USB instead (bootloader)

Once a board has the Spectra bootloader (one J-Link install, see [../bootloader/README.md](../bootloader/README.md)), you can update it over the USB serial cable:

```bash
make BOOTLOADER=1 upload PORT=COM5      # Windows; add PYTHON=python if python3 isn't found
```

`make BOOTLOADER=1` links the app at 0x4000 and builds into `build_app/`. A plain `make flash` puts a standalone image at 0x0 and removes the bootloader.

---

## Troubleshooting

| What you see | What to do |
|---|---|
| `command not found` for `arm-none-eabi-gcc`, `make` or `python` | Repeat the setup for that tool, then **reopen** the terminal |
| `make: *** No targets specified and no makefile found` | You're in the wrong folder. `cd` into `Firmware/gcc` |
| `pathspec ... did not match` after `git checkout` | Run `git fetch` first |
| J-Link: `Could not connect` or `swdreaddp ERROR` | Unplug the micro-USB, check the battery, and reseat the SWD cable |
| J-Link: VTref is 0 V or about 2.6 V | The battery is flat. Charge it |
| `make check` prints `FAIL` | Don't flash. Something has been placed in protected flash. See "Rules this build follows" below |
| Flash verifies, but the dashboard gets nothing | Unplug the USB, connect with J-Link (`JLink.exe -device ADuCM350 -if SWD -speed 4000 -autoconnect 1`), type `g`, wait 2 s, then type `h`. Compare the `PC =` value with `arm-none-eabi-nm -n build/openeit.elf \| grep -E ' (main\|HardFault_Handler\|test_Fail)$'` to see where the code is stuck |

To start from a clean build, run `make clean`, then `make`.

---

## Rules this build follows (and why)

The ADuCM350 has some flash rules that the old Segger project broke, which is why it never booted:

- **Page-0 signature at `0x7FC`.** At reset, the boot ROM computes a CRC of flash page 0 (`0x000`–`0x7F7`) and compares it with the word at `0x7FC`. If they don't match, it **won't run your code**. If the word is `0xFFFFFFFF`, it skips the check (see AN-1263). `ADuCM350.ld` puts only the vector table in page 0, sets `0x7F8` and `0x7FC` to `0xFFFFFFFF`, and starts code at `0x800`. This matches the original IAR layout.
- **Never write `0x5FFE8`–`0x5FFF7`.** These words are the SWD-disable key, the flash keys and write protect. A value in `0x5FFE8` **permanently locks out the debugger**. `make check` fails if anything lands here.
- **One vector table.** The build uses only ADI's `sdk/src/startup.c` (`ResetISR`).
- **No semihosting.** With semihosting, `printf` crashes the board when no debugger is attached. `syscalls.c` discards that output instead. Real data still goes out over the UART.

## Files in this folder

| File | Purpose |
|---|---|
| `Makefile` | The build. `make`, `make check`, `make flash`, `make clean` |
| `ADuCM350.ld` | Linker script (the memory layout and the rules above) |
| `syscalls.c` | Minimal C-library stubs |
| `cmsis/` | Arm CMSIS headers and the five DSP functions the firmware uses (Apache-2.0) |
| `check_image.py` | Checks the image against the boot rules before flashing |
| `flash.jlink` | J-Link command script used by `make flash` |
