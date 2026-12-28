# OpenEIT Firmware

[![Buy Spectra: open-source EIT and bioimpedance system](https://img.shields.io/badge/Buy-Spectra%20EIT%20%26%20bioimpedance%20system-2ea44f?style=for-the-badge)](https://mindseyelabs.org/products/spectra-eit-kit?utm_source=github&utm_medium=referral&utm_campaign=firmware)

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

After a reset, the board prints its status line (below) and starts in **16-electrode imaging** (mode `d`). To change mode, send the mode's letter on its own followed by a newline (for example `a` then Enter). The mode keeps running until you choose another one or reset the board. The other commands (`m`, `r`, `v`, `u`) are described under [Commands](#commands).

| Send | Mode | What it outputs |
|---|---|---|
| `a` | **Time series** | Impedance magnitude between one electrode set, continuously, at the excitation frequency |
| `b` | **Bioimpedance spectroscopy** | Impedance magnitude at 15 frequencies, then repeats |
| `c` | **8-electrode imaging** (tetrapolar) | 32 measurements per frame |
| `d` | **16-electrode imaging** (tetrapolar). *This is the default* | 192 measurements per frame |
| `e` | **32-electrode imaging** (tetrapolar) | 896 measurements per frame |
| `f` | Bipolar imaging (16 electrodes) | Two-wire measurements |
| `g` | Bipolar time series | Two-wire time series |
| `h` | **Raw capture** (fw 2.8.0) | Nothing on its own. Each `r` command captures one measurement at once and prints its raw ADC samples; the electrodes and the excitation stay on afterwards (for a scope). The dashboard's Raw tab uses it. See [`r`](#r-raw-adc-capture) |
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
| `rate` | Mode `a` only (fw 2.15.0): time series lines a second, the sample rate (`m t=`). The line is printed again when `m t=` changes it |

The OpenEIT dashboard asks for this line when it connects, and drops any frame whose length doesn't match `n`. The line contains no `:`, so older dashboards ignore it.

The excitation frequency for imaging and time series starts at 25 kHz (`FREQ` in `Source/modes.h`). Since fw 2.10.0 the command `m f=<Hz>` changes it while the board runs: 5000 to 35000 Hz in steps of 5000, from the next frame. Values at different frequencies are not directly comparable (on the saline phantom, 15 kHz reads about 13 % lower than 25 kHz), so take a new reference after changing it.

### Commands

Send one command per line, ending with Enter (newline; a carriage return before it is fine). A mode letter, `v` and `u` must be on their own. `m` and `r` take options after a space, as `name=value` pairs separated by spaces, in any order. Anything else, including the letter of the mode already running, is ignored.

| Command | Works in | What it does |
|---|---|---|
| `a` … `h` | any mode | Changes mode (see the table above) once the current frame or sweep has finished. Prints a line such as `mode 4: 16 electrode imaging` and the status line |
| `v` | any mode | Prints the status line |
| `m` | any mode | Shows or changes the measurement settings (below). Used by imaging, time series, spectroscopy's drive amplitude and `r ch=b` |
| `r` | `c`, `d`, `e`, `h` | Raw ADC capture (below) |
| `u` | any mode | Firmware update: replies `#BOOTLOADER` and starts the serial bootloader ([bootloader/README.md](bootloader/README.md)) |

Settings changed with `m` (and `r f=`) last until the board is reset; the power-up values are the defaults below. Bench tests in [docs/acquisition_log.md](docs/acquisition_log.md) use the defaults unless they say otherwise.

#### `m`: measurement settings

```
m [f=<Hz>] [x=<mV>] [i=<samples>] [v=<samples>] [w=0|1|2] [s=<us>] [a=<us>]
  [k=<samples>] [g=<samples>] [j=<samples>] [e=<samples>] [p=0|1] [q=0|1] [t=<per s>]
```

A bare `m` prints the current settings. After a change it prints them again; an error prints one `#ERR m ...` line and changes nothing. New values apply from the next frame.

| Option | Default | Range | Meaning |
|---|---|---|---|
| `f` | 25000 | 5000–35000, steps of 5000 | Excitation frequency in Hz (fw 2.10.0) |
| `x` | 800 | 50–800 | Excitation amplitude, mV peak. The drive current scales with it |
| `i` | 32 | multiple of 32 | Drive current samples per measurement (32 = 0.2 ms at 160 kSPS) |
| `v` | 64 | multiple of 32 | Voltage samples per measurement (64 = 0.4 ms). Longer is less noisy and slower |
| `w` | 2 | 0, 1, 2 | DFT window: 0 none, 1 Hann, 2 Hann after removing each block's straight-line baseline |
| `s` | 0 | 0–100000 | Microseconds from the electrode switch to the first sample |
| `a` | 0 | 0–1000 | Extra microseconds of settling after the switch from the current to the voltage input |
| `k` | 8 | 0–256 | Samples dropped after the ADC starts |
| `g` | 4 | 0–256 | Current samples converted after the current block, before the input switch |
| `j` | 8 | 0–256 | Samples dropped after the input switch |
| `e` | 8 | 4–256 | Spare samples converted after the voltage block |
| `p` | 0 | 0, 1 | 1: after each frame print a `#PROF` line with the time spent in each part of the frame |
| `q` | 0 | 0, 1 | 1: frames print no values (for timing tests with `p=1`) |
| `t` | 100 | 1–500 | Time series (mode `a`) lines a second, the sample rate (fw 2.15.0; fixed at 25 before) |

All samples of one measurement, `k + i + g + j + v` plus `a` (at 0.16 samples per µs), must fit in 2048. At the defaults a 16-electrode frame takes 0.164 s (about 6 a second) with 0.32 % frame-to-frame noise on a saline phantom. Before fw 2.13.0 the defaults were `i=64 v=192`: 0.36 s and 0.18 %; send `m i=64 v=192` for the quieter, slower frames. Other settings, measured on saline at 16 electrodes:

| Setting | Frame | Noise (median channel) |
|---|---|---|
| `i=64 v=192` | 0.36 s | 0.18 % |
| `i=64 v=64` | 0.21 s | 0.29 % |
| `i=32 v=64` (default) | 0.164 s | 0.32 % |
| `i=32 v=32` | 0.13 s | 0.43 % |

The voltage block sets the noise, so shorten `i` before `v`. Below about 0.11 s per frame the serial link is the limit.

Since fw 2.14.0 the board sends each imaging frame in one burst when the frame is done (a 32-electrode frame in 1.5 KB pieces), so the line goes quiet between frames and a USB serial driver passes each frame on as soon as it ends. Before, the values went out one by one while measuring, the output never paused, and on Windows the FTDI driver passed it on in 4 KB blocks: three 16-electrode frames at a time. 8-electrode frames still come too close together for that pause (28 ms apart); on Windows, setting the newline as the port's event character (`DCB.EvtChar` and `SetCommMask(EV_RXFLAG)`, as the dashboard does) delivers each one. Example:

```
m v=96
#MEAS i=64 v=96 s=0 a=0 w=2 p=0 q=0 k=8 g=4 j=8 e=8 x=800 f=25000 t=100 fs=160000
```

#### `r`: raw ADC capture

```
r [el=A+,A-,V+,V-] [i=<index>] [ch=v|i|b|cal] [n=<samples>] [w=<us>] [f=<Hz>]
  [adc=<input>] [pre=A+,A-,V+,V-] [pw=<us>]
```

Captures raw ADC samples of one electrode setting. In the imaging modes (`c`, `d`, `e`) it runs after the current frame and imaging carries on. In mode `h` it answers at once, and afterwards the electrodes stay on that setting with the excitation running, so a scope can look at it for as long as needed.

| Option | Default | Range | Meaning |
|---|---|---|---|
| `el` | entry `i` | four electrodes 0–31 | Electrodes A+, A− (drive) and V+, V− (sense). For example `el=0,16,14,14` puts both sense inputs on one electrode. Before fw 2.16.0 the four went to the wrong multiplexers (see *Electrical impedance tomography*) |
| `i` | 0 | an index into the mode's electrode table | Electrode setting to use when `el` isn't given. In `h` it indexes the 32-electrode table |
| `ch` | `v` | `v`, `i`, `b`, `cal` | `v` the voltage, `i` the drive current, `b` one imaging measurement exactly as a frame makes it (current block then voltage block, with the `m` settings), `cal` the drive-current calibration (fw 2.11.0, below; takes only `f=`) |
| `n` | 1024 | 1–2048 | Samples at 160 kSPS (not with `ch=b`, which takes the `m` block lengths) |
| `w` | 0 | 0–1000000 | Microseconds from the electrode switch to the first sample. 0 shows the settling after the switch |
| `f` | imaging frequency | 100–79000 | Mode `h` only (fw 2.9.2): excitation frequency in Hz. It stays until the next `f=` or until another mode is chosen. Not with `ch=b` |
| `adc` | — | ADC input code, decimal or `0x` hex | Capture another ADC input instead of `ch` (fw 2.7.2). `0x21C` is the ADC with its input shorted (its own noise); `0x208` is the voltage input |
| `pre` | — | four electrodes 0–31 | Hold these electrodes for `pw` µs just before switching to the capture's own (fw 2.7.4), to test whether a reading depends on the previous setting |
| `pw` | 2000 | 0–1000000 | Microseconds to hold `pre` |

It prints two lines, a header and the samples (raw ADC code minus 0x8000):

```
r el=0,16,4,2 ch=v n=8
#RAW fw=2.10.1 mode=h i=0 el=0,16,4,2 ch=AN_A fs=160000 f=25000 n=8 w=0 gain=1.494
#RAWDATA 569,654,440,329,640,222,472,577
```

With `ch=i` the header gives `rtia=` instead of `gain=`; with `ch=b` it also gives where each block starts and its length (`i0= ni= v0= nv=`). Since fw 2.11.0 both also give `i_ua=`, the drive current in microamperes (peak), calibrated as below. Errors print one `#ERR raw ...` line.

**Drive current in amperes (fw 2.11.0).** The current input reads in ADC codes, and its scale changes with frequency, so the codes alone don't give amperes. `r ch=cal` drives a small known voltage (9.38 mV peak) through the board's 1 kΩ calibration resistor, away from the electrodes, and reads the current input the same way: 9.38 µA gives a known number of codes. Any later current reading at the same frequency converts to amperes by that ratio, without needing the current resistor's value or the ADC's volts per code. `ch=i` and `ch=b` run this calibration by themselves the first time at each frequency (it takes about 20 ms) and print `i_ua=`; the dashboard's Raw tab shows it. `ch=cal` prints the calibration and its 2000 samples:

```
r ch=cal
#RAW fw=2.11.0 mode=h i=0 el=-1,-1,-1,-1 ch=RCAL fs=160000 f=25000 n=2000 w=2000 rcal=1000 vcal_mv=9.377 tia=5811 peak=10466 i_ua=9.377 ua_per_kcode=1.614
#RAWDATA ...                     (2000 samples)
```

`tia=` is the amplitude in codes, `peak=` the largest sample (including the input's offset; above 30000 the calibration is refused as saturated), and `ua_per_kcode=` the microamperes per 1000 codes of amplitude at that frequency. The accuracy rests on the calibration resistor and the generator's small-signal amplitude, probably within a few percent. On the saline phantom at the defaults (25 kHz, 800 mV), the drive current is about 4.4 µA peak (3.1 µA rms).

#### What the board prints

| Line | When |
|---|---|
| `#OpenEIT fw=... git=... mode=d n=192` | At reset, after a mode change, and on `v` (see [Status line](#status-line)) |
| `mode 4: 16 electrode imaging` | After a mode change |
| `magnitudes: 382.3,223.3,741.3,...` | One imaging frame (modes `c`, `d`, `e`), `n` values. Since fw 2.10.1 with one decimal and no padding |
| `     397.6875 ` | One time series value (mode `a`), 100 lines a second by default (`m t=`; 25 before fw 2.15.0) |
| `magnitudes:200;      84.0625 ` | One spectroscopy frequency and its value (mode `b`), 15 lines per sweep |
| `#MEAS ...` | The `m` settings |
| `#RAW ...` then `#RAWDATA ...` | One raw capture |
| `#BISCAL rcal=1000 vcal_mv_x1000=9377 200=8456 ...` | Spectroscopy (fw 2.12.0): the current input's response table, after the first sweep |
| `#PROF n=192 ... period=363455 us` | Frame timing, after each frame with `m p=1` |
| `#ERR ...` | A command that was refused, and why |
| `#BOOTLOADER` | Reply to `u` |

Programs that read frames skip lines starting with `#` (the dashboard and `tools/bench_frames.py` both do). The values are |V| / |I| scaled by the current-measurement resistor and the voltage amplifier's gain: about 1.5 times the transfer impedance in ohms.

### Time series (`a`)

This mode measures the impedance between one set of electrodes over and over, so you can watch it change over time. It uses a 4-wire (tetrapolar) measurement. Connect the electrodes in this order: **A+, V+, V−, A−**. A+ and A− carry the current, and V+ and V− sense the voltage.

Since fw 2.9.0 it measures the same way imaging does: raw ADC samples of the drive current and then of the voltage, reduced on the processor, with the `m` settings. The electrode multiplexers are set to one fixed setting (measurement 0 of the 16-electrode table), so they are in the same state every time. The board prints a steady 100 lines a second by default, each the mean of the measurements made in its 10 ms (about 11 at the default `m` settings). `m t=<lines a second>` (1 to 500, fw 2.15.0) changes the rate, and the status line's `rate=` gives it, so a program knows the sample rate Fs. Before fw 2.15.0 it was fixed at 25 lines a second.

A faster rate does not add noise once the values are filtered to the same bandwidth: on the saline phantom 100 lines a second give 0.44-0.48 % per value against 0.22 % at 25, and 0.19-0.26 % against 0.19 % after a 10 Hz low pass. 100 a second follows the shape of a heartbeat (about 1-3 Hz, with harmonics to about 10 Hz).

<p align="center">
	<img src="images/timeseriesexample.png" height="300">
</p>

### Bioimpedance spectroscopy (`b`)

This mode measures impedance magnitude at each of these frequencies in turn, then starts the cycle again:

`200, 500, 800, 1000, 2000, 5000, 8000, 10000, 15000, 20000, 30000, 40000, 50000, 65000, 70000` Hz

The list is `multifrequency[]` in `Source/modes.h`.

Since fw 2.12.0 each spectroscopy value is corrected for the frequency response of the current input, measured as `r ch=cal` does (the drive through the 1 kΩ calibration resistor) at every frequency of the list: values are scaled to the response at 200 Hz, where it is flat. The current input reads about 900 codes per µA up to 2 kHz, 840 at 10 kHz, 700 at 20 kHz, 240 at 50 kHz and 82 at 70 kHz, so before 2.12.0 the values above about 10 kHz were too high (by 3.8x at 50 kHz and 11x at 70 kHz). The first spectroscopy sweep after the board starts measures the whole table (about 0.4 s more) and prints it once, as a `#BISCAL` line with the amplitude in codes for 9.38 µA at each frequency; after that one frequency is measured again per sweep, so the table is renewed every 15 sweeps. The voltage input is not corrected: whatever frequency dependence it has stays in the values.

Since fw 2.9.0 each frequency is measured the way imaging measures 25 kHz: 12.5 ms of raw ADC samples of the drive current, then of the voltage, each through a Hann-windowed DFT at that frequency on the processor. The multiplexers are on the same fixed setting as the time series. A sweep takes about 0.8-1.0 s. Before fw 2.9.1 the list had 60 kHz in place of 65 kHz. On the current boards an internal tone close to 60 kHz on the voltage input made that point vary by tens of percent between sweeps, so it moved to 65 kHz. The tone stays near 60 kHz whatever the excitation frequency, but at times the 40-50 kHz points also spread by a few percent; the cause is not yet known.

<p align="center">
	<img src="images/spectrums.png" height="400">
</p>

### Electrical impedance tomography (`c`, `d`, `e`)

You can image with 8, 16 or 32 electrodes. More electrodes give finer resolution but a slower frame rate.

Each frame is one line, `magnitudes:` followed by the values separated by commas. Since fw 2.10.1 each value has one decimal and no padding (`magnitudes: 382.3,223.3,741.3,...`); before, each was padded to 8 digits with 4 decimals (`      382.3125,`). A 16-electrode frame is now about 1.3 KB instead of 2.9 KB.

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

**Before fw 2.16.0 the four electrodes went to the wrong multiplexers.** Since the original firmware, a row A, B, M, N drove the current from B into N and measured between M and A. Each measurement still used its four electrodes, so difference images looked right, but single values (and spectroscopy and the time series, which use one fixed row) were not the measurement the row describes, and putting both sense inputs on one electrode read a large false signal. fw 2.16.0 sends each electrode to its multiplexer as the table says. Every imaging value changes from fw 2.15.0 (by a factor of 0.2 to 6), so don't mix recordings or reference frames from the two; the noise per value is unchanged.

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

**Imaging, time series and spectroscopy** (`a` to `e`). The analog front end drives a sine wave (25 kHz by default, `m f=`; amplitude `m x=`) between the two drive electrodes, chosen through the electrode multiplexers. For each measurement the ADC samples the drive current (`m i=` samples) and then the voltage between the two sense electrodes (`m v=` samples) at 160 kSPS, in one uninterrupted sequence. The processor reduces each block to the amplitude at the excitation frequency with a single-frequency DFT (by default through a Hann window, after removing the block's straight-line baseline), and reports |V| / |I| scaled by `RTIA` and `INST_AMP_GAIN` (`Source/modes.h`). Imaging has worked this way since fw 2.3.0; time series and spectroscopy since fw 2.9.0, on one fixed electrode setting. Time series averages the measurements in each line's period (10 ms by default); spectroscopy uses 12.5 ms blocks at each frequency. Before these versions the front end's hardware DFT was used.

**Bipolar modes** (`f`, `g`) still use the original method: the hardware DFT, calibrated against an on-board reference resistor (`RCAL`), with fixed-point arithmetic from CMSIS-DSP.

The code doesn't check that the settings in `Source/modes.h` are within the hardware's admissible range, so take care when you change them.

---

## Experimenting with the firmware

| To change… | Edit |
|---|---|
| Imaging frequency, drive amplitude, block lengths (while the board runs) | the `m` command, see [Commands](#commands) |
| Power-up excitation frequency, `RCAL` or `RTIA` | `Source/modes.h` |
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
