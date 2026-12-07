# OpenEIT Firmware

Firmware for **Spectra**, the OpenEIT 32-electrode impedance device. Spectra can do electrical impedance tomography (EIT), bioimpedance spectroscopy and time-series impedance measurements.

If you want to know how the impedance measurements are made, how to get magnitude and phase out of the device, or how to try different electrode stimulation patterns, this is the place.

The firmware builds with free, open tools: `arm-none-eabi-gcc` and `make`. You don't need IAR or Segger Embedded Studio.

> **To build and flash the firmware, follow the step-by-step guide in [gcc/README.md](gcc/README.md)** (Windows, macOS and Linux).
>
> In short: `cd gcc`, then `make`, then `make check`, then `make flash`.
>
> **To update over the USB serial port instead of a J-Link** (Spectra V3 and V4), see [bootloader/README.md](bootloader/README.md).

---

## Hardware

Spectra measures 2" square and is built around the Analog Devices **ADuCM350**, a Cortex-M3 microcontroller with a precision impedance-analyser front end. Multiplexers route the current drive and voltage sense to any of 32 electrodes.

<p align="center">
	<img src="images/PCB.jpeg" height="200">
</p>

---

## Using the firmware

Connect to the board's USB serial port at **115200 baud**, with the OpenEIT dashboard or any serial terminal such as CoolTerm, RealTerm or PuTTY.

After a reset, the board prints `OpenEIT` and starts in **16-electrode imaging** (mode `d`). To change mode, send the mode's letter followed by a newline (for example `a` then Enter). The mode keeps running until you choose another one or reset the board.

| Send | Mode | What it outputs |
|---|---|---|
| `a` | **Time series** | Impedance magnitude between one electrode set, continuously, at the excitation frequency |
| `b` | **Bioimpedance spectroscopy** | Impedance magnitude at 15 frequencies, then repeats |
| `c` | **8-electrode imaging** (tetrapolar) | 32 measurements per frame |
| `d` | **16-electrode imaging** (tetrapolar). *This is the default* | 192 measurements per frame |
| `e` | **32-electrode imaging** (tetrapolar) | 896 measurements per frame |
| `f` | Bipolar imaging (16 electrodes) | Two-wire measurements |
| `g` | Bipolar time series | Two-wire time series |
| `h` | **Raw capture** (fw 2.8.0) | Nothing on its own. Each `r` command captures one measurement at once and prints its raw ADC samples; the electrodes and the excitation stay on afterwards (for a scope). `r f=<Hz>` (fw 2.9.2) sets the excitation frequency, 100 to 79000 Hz, until the next `f=` or until another mode is chosen. The dashboard's Raw tab uses it |
| `v` | *Status query* | Prints the status line (below) without changing mode |
| `u` | *Firmware update* | Replies `#BOOTLOADER` and hands over to the serial bootloader. See [bootloader/README.md](bootloader/README.md) |

### Status line

At boot, after every mode change, and when you send `v`, the board prints a status line:

```
#OpenEIT fw=2.0.0 git=5eff0ee mode=d n=192
```

| Field | Meaning |
|---|---|
| `fw` | Firmware version (`FW_VERSION` in `Source/version.h`). Bump it when the data format changes |
| `git` | The git commit the firmware was built from. It ends in `-dirty` if there were uncommitted changes |
| `mode` | The current mode letter |
| `n` | The number of values in each data line in this mode: `a` 1, `b` 2 (frequency and magnitude), `c` 32, `d` 192, `e` 896, `f` 192, `g` 1, `h` 0 |

The OpenEIT dashboard asks for this line when it connects, and drops any frame whose length doesn't match `n`. The line contains no `:`, so older dashboards ignore it.

The excitation frequency for imaging and time series is set by `FREQ` in `Source/modes.h`. It is currently 25 kHz.

### Time series (`a`)

This mode measures the impedance between one set of electrodes over and over, so you can watch it change over time. It uses a 4-wire (tetrapolar) measurement. Connect the electrodes in this order: **A+, V+, V−, A−**. A+ and A− carry the current, and V+ and V− sense the voltage.

Since fw 2.9.0 it measures the same way imaging does: raw ADC samples of the drive current and then of the voltage, reduced on the processor, with the `m` settings. The electrode multiplexers are set to one fixed setting (measurement 0 of the 16-electrode table), so they are in the same state every time. The board prints a steady 25 lines a second (`TS_RATE_HZ` in `Source/Spectra.c`), each the mean of the measurements made in its 40 ms.

<p align="center">
	<img src="images/timeseriesexample.png" height="300">
</p>

### Bioimpedance spectroscopy (`b`)

This mode measures impedance magnitude at each of these frequencies in turn, then starts the cycle again:

`200, 500, 800, 1000, 2000, 5000, 8000, 10000, 15000, 20000, 30000, 40000, 50000, 65000, 70000` Hz

The list is `multifrequency[]` in `Source/modes.h`.

Since fw 2.9.0 each frequency is measured the way imaging measures 25 kHz: 12.5 ms of raw ADC samples of the drive current, then of the voltage, each through a Hann-windowed DFT at that frequency on the processor. The multiplexers are on the same fixed setting as the time series. A sweep takes about 0.8-1.0 s. Before fw 2.9.1 the list had 60 kHz in place of 65 kHz. On the current boards an internal tone close to 60 kHz on the voltage input made that point vary by tens of percent between sweeps, so it moved to 65 kHz. The tone stays near 60 kHz whatever the excitation frequency, but at times the 40-50 kHz points also spread by a few percent; the cause is not yet known.

<p align="center">
	<img src="images/spectrums.png" height="400">
</p>

### Electrical impedance tomography (`c`, `d`, `e`)

You can image with 8, 16 or 32 electrodes. More electrodes give finer resolution but a slower frame rate.

The electrode sequences are in `Source/lookup.h`. They were generated with [pyEIT](https://github.com/liubenyuan/pyEIT):

| Electrodes | pyEIT call | Measurements per frame |
|---|---|---|
| 8 | `eit_scan_lines(ne=8, dist=4)`, step 1 | 32 |
| 16 | `eit_scan_lines(ne=16, dist=8)`, step 8 | 192 |
| 32 | `eit_scan_lines(ne=32, dist=16)`, step 16 | 896 |

Each row of a table in `lookup.h` is **A, B, M, N**:
- **A** is the current-driving electrode (A+)
- **B** is the current sink (A−)
- **M** and **N** are the voltage-sensing electrodes, where `v_diff = v_N − v_M`

The firmware uses an **opposition** pattern, where current is driven between electrodes on opposite sides, instead of the more common adjacent pattern. These papers report better contrast with opposition patterns:

1. A. Adler, P. O. Gaggero and Y. Maimaitijiang, "Adjacent stimulation and measurement patterns considered harmful," *Physiol. Meas.*, vol. 32, no. 7, pp. 731–744, 2011.
2. F. M. Yu, C. N. Huang, F. M. Hsu and H. Y. Chung, "Pseudo electrodes driven patterns for Electrical Impedance Tomography," *Proc. SICE Annu. Conf.*, pp. 2890–2894, 2007.

Other patterns may work better still. A 32-electrode adjacent table (`electrode_configuration_32_adjacent`) is also included in `lookup.h` if you want to experiment.

<p align="center">
	<img src="images/picturegrid.png" height="500">
</p>

This image of a thorax was taken with this firmware. The hardest part was placing the electrodes.

<p align="center">
	<img src="images/LungscomparedtoCTScan.png" height="300">
</p>

### How the measurements are made

For each measurement, the ADuCM350's analog front end drives a sine wave between the current electrodes and runs a hardware DFT on the voltage and current. It calibrates the result against an on-board reference resistor (`RCAL`, 1 kΩ). The arithmetic is fixed point, using CMSIS-DSP. The firmware reports zero magnitude and phase when it measures an open circuit. The excitation voltage, `RCAL` and `RTIA` values are set with macros in `Source/modes.h`. The code doesn't check that these values are within the hardware's admissible range, so take care when you change them.

---

## Experimenting with the firmware

| To change… | Edit |
|---|---|
| Excitation frequency, voltage, `RCAL` or `RTIA` | `Source/modes.h` |
| Spectroscopy frequencies | `multifrequency[]` in `Source/modes.h` |
| Electrode stimulation and measurement patterns | `Source/lookup.h` |
| Mode commands, start-up mode, output format | `main()` in `Source/Spectra.c` |

Then rebuild and flash (see [gcc/README.md](gcc/README.md)).

The Analog Devices ADuCM350 documentation and application notes are in `downloads/`. UG-587 (the hardware reference) and AN-1302 (4-wire bio-isolated measurements) are the most useful.

---

## Programming tips

- Use a **SEGGER J-Link** with an SWD cable. The non-commercial **J-Link EDU** works, and you don't need to be at a school to buy one.
- Plug it into the **SWD header closest to the USB connector**.
- **Check the cable orientation.** The red stripe goes to pin 1. A reversed cable is the usual cause of a "hardware reset" error when connecting.
- **Unplug the board's USB while flashing.** The USB-serial chip shares pins with SWD.
- **Make sure the battery is charged and the power switch is on.** If it still won't connect, try flipping the power switch to the other position and connecting again.

---

## Repository layout

| Folder | Contents |
|---|---|
| `Source/` | The application: `Spectra.c`, the measurement modes (`modes.h`), electrode sequences (`lookup.h`) and AFE sequences (`sequences.h`) |
| `sdk/` | The Analog Devices ADuCM350 SDK: drivers, headers and examples |
| `gcc/` | The build: Makefile, linker script, CMSIS subset, and the flash and check scripts. **Start here to build.** |
| `bootloader/` | Serial bootloader and `spectra_flash.py`: firmware updates over USB, no J-Link |
| `Setup/ADuCM350BBCZ.icf` | The original IAR linker config, kept as a reference for the memory layout |
| `downloads/` | ADI datasheet, hardware reference, application notes and eval-kit software |
| `images/` | Images used in this README |

The earlier IAR-based firmware is in the archived OpenEIT firmware repo, which is kept for reference.

---

## License

The OpenEIT code additions are licensed under the [Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International License](http://creativecommons.org/licenses/by-nc-sa/4.0/). The Analog Devices SDK in `sdk/` is under ADI's own license. The CMSIS files in `gcc/cmsis/` are under Apache-2.0.

<a rel="license" href="http://creativecommons.org/licenses/by-nc-sa/4.0/"><img alt="Creative Commons License" style="border-width:0" src="https://i.creativecommons.org/l/by-nc-sa/4.0/88x31.png" /></a>

If you'd like to make a commercial derivative of this project, please get in touch with Mindseye Biomedical LLC. A contribution helps fund the time to maintain OpenEIT and build new open projects.
