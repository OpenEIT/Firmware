# Spectra firmware acquisition speed-up: running log

**Goal:** faster imaging frames on the ADuCM350 Spectra with firmware changes alone. A 16-electrode frame took 7.78 s with fw 2.0.0; fw 2.7.4 takes 0.36 s with 0.15 % noise at its power-up defaults, and fw 2.13.0 0.164 s with 0.32 %, past the target of about 0.7 s. Reconstruction in the dashboard takes milliseconds, so acquisition is the bottleneck.
**Plan and background:** the private Claude Doc "Spectra: faster EIT acquisition and raw signal capture" (Jean has the link), summarised below.
**Bench tool:** `tools/bench_frames.py`. Run it from the repo root with the dashboard closed and the board in mode d.
- `record --label <fw> --frames 20` writes `bench/<label>_<date>.csv`.
- `compare <label> <label>` (newest CSV for each label) reports the speed-up, the noise change, and how many channels' means moved by more than 3 standard errors.
- **For value checks, use `interleave`**, not two `record` runs. Saline values step by up to 12 % between runs while the phantom settles. `interleave old=bench/hex/old.hex new=bench/hex/new.hex --rounds 2 --frames 10` flashes the two images in A B B A order and records after each flash. It reports the pooled value ratio against the same-image run-to-run change. Keep built images in `bench/hex/` (`fw2.0.0.hex` and `fw2.0.1.hex` are there).
- `ratios <file> <file> ...` prints each recording's value ratio against the first.

**Load:** value checks need a fixed load: an electrode array in saline, or a fixed resistor network. Open-circuit (FPC unplugged) recordings are good for timing only.

## Where we stand

| Step | Firmware | Status | Frame time (16 el) | Result |
| --- | --- | --- | --- | --- |
| 0. Baseline | 2.0.0 | Timing recorded 5 Dec 2026 (FPC unplugged) | **7.78 s** (est. 7.6) | 40.5 ms per measurement |
| 1. Remove the 13 ms dead wait; keep WAVEGEN on | 2.0.1 | **Done.** On the board. Interleaved saline check: values match 2.0.0 (+0.12 %, within the 0.6 % run-to-run change) | **5.36 s** (est. 5.1) | 1.45x faster, 27.9 ms per measurement. Noise unchanged |
| 2. Line parser + `r` raw capture + dashboard Raw panel | 2.1.0 | Firmware and `bench_frames.py raw` done and on the board; imaging unchanged (+0.09 %). Dashboard Raw tab done with fw 2.8.0 (raw capture mode `h`) | 5.35 s | AN_A shows a ~61 kHz tone besides 25 kHz (see log) |
| 3. Check mux clipping on V3 (saline, scope) | 2.7.4 tests | **No clipping on saline at 800 mV** (values identical from 100 to 800 mV) and no memory between measurements. The voltage path still loads the drive while connected | | Scope checks next (hardware notes) |
| 4. Measure settling after a mux switch (raw capture) | 2.1.0 | **Done** with raw captures (see log) | | TIA within 0.1 % after 0.2 ms; AN_A 25 kHz amplitude within 0.6 % after 0.2 ms (the longer "settling" first logged was the 61 kHz beat, see log) |
| 5. TIA once per drive pair | 2.2.0 | **Dropped: invalid on V3.** The drive current changes by up to 25 % with the voltage pair (see log). Replaced by a 1 ms TIA window (2.2.1), which **hung the board** (recovered to 2.1.0 with the J-Link) | 3.10 s (2.2.0) | 2.2.0 values off by −38 % to +43 % |
| 6. Raw ADC + on-chip DFT (replaces the hardware DFT for imaging) | 2.3.0 | **Done.** On the board. Interleaved saline check: values match 2.1.0 (−0.15 %, 10th–90th percentile 0.995–1.003). Block lengths and waits set at run time with `m` | **1.81 s** (TIA 1 ms, AN_A 4 ms); 1.33 s with AN_A 2 ms | 2.95x faster than 2.1.0. Frame-to-frame noise 0.25 % (was 0.11 %) |
| 7. Cut the per-measurement overhead | 2.3.2 | **Done.** On the board. One sequence per measurement, CRC precomputed, imaging drivers built without `ADI_DEBUG`, folded DFT, own number formatter, and a two-buffer pipeline (the CPU works on measurement k while k+1 converts). Interleaved saline check: values match 2.3.0 (−0.23 %, within the 0.27 % run-to-run change) | **1.19 s** default; **0.79 s** with `m v=320`; 0.72 s with `m i=96 v=320` | 1.53x faster than 2.3.0 at the same settings; 4.5x faster than 2.1.0. The AFE's waits and samples are now the whole frame time |
| 7b. Noise without longer frames: Hann window + baseline removal, shorter TIA block, shorter settle | 2.4.0 | **Done.** Power-up defaults since 2.4.1 (i=64 v=416 s=150 w=2) | **0.73 s** | Noise 0.40 → 0.15 % at the same frame time, values unchanged. The noise is channel-independent (electronic), not saline motion |
| 7c. Trim the dead time: settle wait, skips, guard, spare samples | 2.5.1 | **Done.** Power-up defaults s=0 a=0 k=8 g=4 j=8 e=8, all settable with `m` | **0.64 s** | 1.15x faster than 2.4.1; values +0.01 %, noise unchanged. Next limit: the CPU, ~0.56 s per frame with w=2 |
| 7d. More signal per sample: drive amplitude | 2.6.1 | **Done.** `m x=` (50–800 mV). Power-up defaults since 2.6.1: x=800 v=288 | **0.49 s** | Noise 0.165 → 0.14 %, values unchanged. Drive current 34 % higher, not yet measured in amperes |
| 7e. Faster windowed DFT (combined window×cos tables, float baseline step) | 2.7.0 | **Done.** CPU per frame 0.48 → 0.21 s; values within 0.009 % offline. 2.7.1: default v=192 | **0.37 s** (AFE-limited) at 0.15 % noise | Frees the CPU for shorter windows and per-measurement window lengths |
| 7g. Faster mux switching (precomputed GPSET/GPCLR masks, switch during the spare samples) | 2.7.3 | **Done.** Values unchanged (+0.85 %, within the reboot step) | **0.364 s** (board) | −2 %. Sequence start (12 ms per frame) is the next overhead |
| 7f. Voltage window length per measurement | (offline) | **Tested offline, not built.** Noise is additive and even across channels; −1.8 % total variance for the default (absolute) images | — | Only helps normalised reconstruction: 0.37 → 0.27 s at the same 90th-percentile relative noise, median 0.15 → 0.27 % |
| 8. In-amp gain from raw captures | hardware (2.7.2 adds `r el=`, `r adc=`) | **Measured.** In-amp gain 1.494 (`INST_AMP_GAIN`). Voltage peak about 3000 of ±32768 codes. The ADC is 25–45 % of the voltage noise power | — | A gain of about 7.9 would lower the noise about 10–25 %, not 4x. Same-electrode test shows an unexplained 25 kHz signal |

Per-measurement overhead beyond the ADC samples and waits: about 1.9 ms in 2.3.0, about 0.2 ms in 2.3.2 (sequence start-up and mux pins; the DFT, calculation and printing overlap the next measurement). Frame time is now set by `m`: roughly 192 × (s + (k + i + g + a + j + v + e) × 6.25 µs + 0.15 ms), as long as the CPU keeps up (about 2.9 ms per measurement with w=2 at i=64 v=416). The noise trade-off is the open choice: AN_A 4 ms gives 0.26 % frame-to-frame noise, 2 ms gives 0.42 %.

## The plan in brief

The current firmware spends about 39 ms per measurement:
- a 12.85 ms TIA (current) DFT;
- a 12.85 ms wait, which step 1 removed;
- a 12.85 ms AN_A (voltage) DFT.

On the ADuCM350, the DFT length is simply the time between `DFT_EN` on and off; there is no point-count register.

1. **Step 1.** Remove the dead wait and keep the waveform generator running between measurements.
2. **Steps 2 and 4: raw capture.** Set the data FIFO to raw ADC (`AFE_FIFO_CFG` = `0x84001818`) and DMA N samples at 160 kSPS into RAM1 (16 KB, unused). Print them as `#RAW fw=.. mode=.. cfg=.. el=A+,A-,V+,V- ch=AN_A fs=160000 f=25000 n=1024 gain=1.494` followed by one line of signed codes (raw − 0x8000). Command `r [cfg] [i]` needs a line parser in place of the 2-byte check. The dashboard gets a Raw panel that plots the waveform and spectrum and saves a CSV. Raw capture is the tool for measuring settling, clipping and noise.
3. **Step 5.** `lookup.h` orders the 192 measurements as 16 blocks of 12 with the same drive pair. Measure the TIA once per block, and run AN_A only for each voltage pair.
4. **Step 6.** Shorten the DFT window to a whole number of 25 kHz periods. One period is 640 sequencer clocks (40 µs); 2 ms is `0x00007D00`, which is 50 periods. Use the same length for the TIA and AN_A DFTs. Add an explicit settle wait (start at 1 ms, `0x00003E80`) after the electrode mux switches.
5. **Step 7.** Raise `TX_BUFFER_SIZE` from 100 to 1024. Write the mux address pins through `GPSET`/`GPCLR` masks instead of 20 `adi_GPIO_SetHigh`/`SetLow` calls (about 178 µs per measurement).

Sequences are run with `adi_AFE_EnableSoftwareCRC(hDevice, true)`, so the header word only needs the command count.

## To do (outside the firmware steps)

- [ ] Hardware to-dos are kept privately, outside this repository. Firmware side: a build option for `INST_AMP_GAIN`, for boards with a different in-amp gain.
- [ ] Value checks between firmware images: each reflash steps values by up to ~1 % (boot-time AFE calibration). Use more A B B A rounds, or compare settings on one image.
- [ ] `bench_frames.py` frame time: use the board's `#PROF period=` when available; the host average still reads up to ~0.05 s high over 20 frames.
- [ ] Measure the drive current in amperes (scope across a known resistor) at x=599 and x=800. 800 mV is the default since fw 2.6.1.

## Hardware notes

Hardware notes are kept privately, outside this repository. This repository holds firmware and firmware test results only.

## Log

- **7 Dec 2026: fw 2.15.0, time series rate set with `m t=`, default 100 lines a second (was 25, fixed).** Each line is still the mean of the measurements in its period, now 10 ms (about 11 at i=32 v=64). The status line in mode `a` ends `rate=100` and is printed again when `m t=` changes it; `#MEAS` gains `t=`. Range 1-500. Image `bench/hex/fw2.15.0.hex` (CRC 0xDFF36E7C).
  - **Measured** (saline phantom, 30 s each, order 25, 100, then 100, 25, 100): 24.99 and 99.95-99.99 lines a second. Noise per value 0.22 % at 25 a second, 0.44-0.48 % at 100; after a 10 Hz low pass 0.19 % and 0.19-0.26 %. So the faster rate costs nothing once filtered to the same bandwidth.
  - **The 2.2-2.5 Hz peak** seen in the Time Series PSD on the morning of 7 Dec (largest at 2.34-2.44 Hz; 7 times smaller at v=192) came and went: strong in the first 100-a-second run (1.6), weaker in the next two (0.6, 0.18), and absent from both 25-a-second runs, whose spectra were flat. Not aliasing of a fixed tone by the 25-a-second averaging, as it appears at 100 a second at the same frequency. Cause unknown; it sits in the heart-rate band, so it needs finding before heart-rate work.
  - **Dashboard:** the Time Series tab reads `rate=` and sets its time axis, 3 Hz filter, 20 s buffer and PSD segment (10.24 s) from it, and shows Fs in its titles. Live: 500 new values in 5 s at 100 a second.
- **7 Dec 2026: fw 2.14.0, each imaging frame sent in one burst; 16-electrode frames reach the PC one by one.** The values of a frame are collected in `frame_txt` (1536 bytes) and handed to the UART at the frame's end, or whenever the buffer is full (32 electrodes). The transmit ring grows from 100 to 2048 bytes, so a 16-electrode frame (1.3 KB) goes out by interrupt while the next frame measures; the `uart_tx_wait` at the frame's end is gone. Both buffers sit in the second RAM bank (`.volatile_ram` 0x2600 -> 0x3400 of 0x3FF0); the first bank and the stack are unchanged. Image `bench/hex/fw2.14.0.hex` (CRC 0xA3A34818).
  - **Arrival at the PC** (pyserial, Windows, no special port settings): 16 electrodes one frame every 165-168 ms (before: three every 505 ms); 32 electrodes every 775 ms; 8 electrodes still in blocks without the event character (frames 28 ms apart leave the line quiet for only about 10 ms), one every 28-29 ms with it.
  - **Values** (interleave against 2.13.0, A B B A, 2 x 15 frames): median ratio 1.0046 (10th-90th percentile 1.0026-1.0063), within the 0.88 % run-to-run change. Noise 0.30-0.31 % both. Frame period 0.168 s (board, `#PROF`), 0.17 s for both images in the interleave. Four reboots in a row moved the values by under 1 %, so the 0.80 step after flashing 2.13.0 was a one-off; the run straight after flashing 2.14.0 read 1.24x that 2.13.0 run, back to the level before it.
  - **Dashboard, live:** 16 electrodes 90 images in 15 s (6.0 a second, every frame), also straight after reloading the page; GREIT 6.0 a second; 8 electrodes 32.6 a second; 32 electrodes one every 0.78 s. The Imaging tab now keeps in a `dcc.Store` on the page which mesh its figure holds, and sends only colours when that matches. Keeping that on the server, as first written, sent a newly opened page only colours and no mesh, so it stayed blank.
  - **Scrambled 8-electrode image, fixed the same day.** After switching from 16 to 8 electrodes the image showed colours scattered over the triangles and only some areas changing. The controller sets the new electrode count at once but its new mesh only after the reconstruction is set up, so a refresh in between sent the old mesh labelled as the new one, and the colour-only updates that followed put 8-electrode colours on 16-electrode triangles. The page's label now describes the mesh actually sent (vertex and triangle counts and the sum of the triangle indices), read once per refresh, and an image whose length does not match that mesh is not drawn. Checked live: 8, 16, 8 electrodes, a correct smooth image each time, 8 electrodes 32.8 images a second.
  - **Refresh every 15 ms instead of 30** (one page, pane visible): 8 electrodes 29.3-29.8 images a second against 32.2-33.1 at 30 ms; 133 requests a second against 67. The server, busy answering, falls behind, so 30 ms stays.
- **7 Dec 2026: frames reach the PC in 4 KB blocks; the FTDI event character fixes 8 electrodes, not 16 (dashboard).** With fw 2.13.0 the dashboard's Imaging tab showed about 2.3 images a second against 6 frames. Frames arrived in threes every 505 ms (gaps 0, 0, 505 ms), in the server log and with a plain pyserial reader. The board prints each value while measuring (about 7.9 kB/s, never pausing for 16 ms), so the Windows FTDI driver's latency timer never fires and a read completes only when its 4 KB USB block fills. `set_buffer_size` (SetupComm 4096 down to 64) changes nothing.
  - **Event character** (`DCB.EvtChar = '\n'`, `SetCommMask(EV_RXFLAG)`; `deliver_each_line` in the dashboard's `serialhandler.py`): mode c, 8 electrodes, 35.2 frames a second, without it 18 frames at a time, with it one every 28-29 ms, repeatable. Mode d: one frame every 165-166 ms in the first two tests (a pyserial run, then the dashboard at 6.07 images a second), then three at a time in every later test, in any order of the calls, with or without a small SetupComm, and after resending `m i=32 v=64`. What made the first two work is not known.
  - **Dashboard drawing:** the Imaging tab now polls every 30 ms, sends only the new triangle colours once the mesh is drawn (11.6 KB instead of a 35 KB figure; colours computed in one numpy step, identical to before), and redraws the histogram at most 4 times a second. Live: 8 electrodes 32.5 images a second against 35 frames (15 a second when it sent whole figures); 32 electrodes one every 0.75-0.79 s, every frame; 16 electrodes 2.6 a second, limited by the blocks.
  - **Next:** send each frame in one burst from the firmware (done in fw 2.14.0, above).
- **7 Dec 2026: fw 2.13.0, defaults i=32 v=64: 0.164 s per 16-electrode frame (was 0.36 s), noise 0.32 % (was 0.18 %).** Chosen from the settings measured just below: at the same speed i=32 v=64 is quieter than i=64 v=32. Time series uses the same blocks (more measurements in each 40 ms line). Image `bench/hex/fw2.13.0.hex` (CRC 0x8721E0ED).
  - Check after flashing (`bench/fw2.13.0_20261207_091711.csv`, 40 frames): 0.17 s host average, noise 0.316 % (0.305-0.329 % before the flash at the same setting).
  - Values read 0.798x the pre-flash run, uniform over channels (10th-90th percentile 0.795-0.801). The old setting i=64 v=192 straight after reads the same 0.798x against its own pre-flash run (`bench/post_v192_20261207_091729.csv`), so the step is the reboot, not the new defaults: the largest reboot step seen so far (earlier up to 12 %). Images are unaffected (difference imaging); take a new reference after a power-up.
- **7 Dec 2026: faster frames from shorter blocks (fw 2.12.0, no change to the firmware).** 16 electrodes, 25 kHz, x=800, saline; 40 frames per run, mirror order (v192 v64 v32 i32v64 i32v32, then back); frame time is the host's whole-run average. Files `bench/fast_*_20261207_*.csv`.

  | Setting | Frame | Noise, median channel | 90th percentile |
  |---|---|---|---|
  | i=64 v=192 (default) | 0.358 s | 0.18-0.19 % | 0.60-0.68 % |
  | i=64 v=64 | 0.203-0.208 s | 0.29 % | 1.06-1.17 % |
  | i=64 v=32 | 0.164-0.168 s | 0.43 % | 1.52-1.60 % |
  | i=32 v=64 | 0.164 s | 0.31-0.33 % | 1.01-1.03 % |
  | i=32 v=32 | 0.127-0.130 s | 0.43 % | 1.49-1.60 % |

  - Mean values the same in every setting (2493-2496, within 0.1 %).
  - At the same 0.164 s, i=32 v=64 is quieter than i=64 v=32 (0.32 % against 0.43 %): the voltage block sets the noise and the current block can be short.
  - i=32 v=32 is close to the serial floor for the 1.3 KB frame (about 0.11 s at 115200 baud).
- **6 Dec 2026: fw 2.12.0, spectroscopy corrected for the current input's frequency response.** Before each spectroscopy value the firmware knows the current input's amplitude for the 9.38 uA calibration current at that frequency (`cal_run`, as `r ch=cal`), and scales the value by (amplitude at f) / (amplitude at 200 Hz). The whole table is measured on the first spectroscopy sweep after the board starts and printed once as `#BISCAL`; after that, including on later visits to mode `b`, one frequency per sweep is measured again. Image `bench/hex/fw2.12.0.hex`.
  - **The table (codes for 9.38 uA):** 200 Hz 8456, 500 8404, 800 8386, 1 kHz 8414, 2 kHz 8383, 5 kHz 8270, 8 kHz 8079, 10 kHz 7890, 15 kHz 7319, 20 kHz 6604, 30 kHz 4992, 40 kHz 3473, 50 kHz 2243, 65 kHz 1033, 70 kHz 769. Flat to 2 kHz at 8456, against 8450 predicted from the nominal ADC scale (36.6 uV per code) and the 33 kOhm resistor: the calibration, the ADC scale and the resistor agree within 0.1 % at low frequency.
  - **Saline, before and after** (`bench/bis_fw2.11.0_20261206.csv`, 15 sweeps; `bench/bis_fw2.12.0_20261206.csv`, 18 sweeps): unchanged up to 2 kHz (92.4 -> 91.6 at 1 kHz); 10 kHz 253 -> 237; 20 kHz 357 -> 279; 30 kHz 402 -> 237; 50 kHz 499 -> 133; 70 kHz 775 -> 70. The steep climb above 20 kHz was the current input. What is left, a rise from about 92 at 1 kHz to 279 at 20 kHz and a fall after it, is not the current input; it is the voltage side or the measurement itself (a saline phantom's transfer impedance should change little with frequency), not yet explained. Sweep-to-sweep spread unchanged (0.14-0.4 % below 40 kHz).
  - **Imaging at 25 kHz** is unchanged, but the table shows its current input reads 31 % low there (5811 against 8456 codes), so imaging values are about 1.46x the "1.5 x transfer impedance" the formula intends, before any voltage-side effect. The images don't depend on that constant factor.
- **6 Dec 2026: fw 2.11.0, drive current in amperes (`r ch=cal`, `i_ua=`).** The current input reads in codes; to give amperes the firmware drives 9.38 mV peak (generator code 24) through the on-board 1 kOhm calibration resistor, with the switch matrix as the original bipolar sequences set it, and takes 2000 current-input samples at the same frequency after 2 ms. Current = (amplitude / amplitude through the resistor) x 9.38 uA. `ch=i` and `ch=b` calibrate by themselves once per frequency and give `i_ua=` (peak) in their header; `ch=cal` prints the calibration and its samples. The dashboard's Raw tab shows the calibrated current. Image `bench/hex/fw2.11.0.hex`.
  - **On the board (saline, 25 kHz, 800 mV):** calibration 5809-5813 codes in five runs (0.07 %), a clean sine on an offset of about 4300 codes (largest sample 10470, far from saturation). The firmware's amplitude matches an offline Hann + detrend fit to 0.1 code. Drive 0-16, voltage 4-2: **4.39-4.40 uA peak (3.1 uA rms)**, the same in mode h and in mode d, and from `ch=i` and `ch=b`. The earlier estimate from the nominal ADC scale, about 3.0 uA, was 31 % low.
  - **The current input's scale depends on the frequency:** 7897 codes for 9.38 uA at 10 kHz, 5811 at 25 kHz, 2245 at 50 kHz. So the steep fall of the current reading with frequency seen earlier (about 14x from 10 to 50 kHz) is mostly the input's response: the calibrated drive current falls only 3.8x (9.18 uA at 10 kHz, 4.40 at 25 kHz, 2.43 at 50 kHz). Imaging at one frequency is unaffected (a constant factor), but spectroscopy values are not corrected for it, so part of their rise with frequency is the board's.
- **6 Dec 2026: fw 2.10.1, imaging values sent with one decimal and no padding.** `fmt_value` prints `2039.1,` (rounded to 0.1) instead of `     2039.0625,` (15 characters). The values only resolve 1/16 and the frame-to-frame noise is far larger than 0.1 (about 3 on a typical value of 2000, about 2 on the weakest), so nothing that matters is lost. A 16-electrode frame is 1302 bytes instead of about 2.9 KB (0.11 s instead of 0.25 s at 115200 baud); 32 electrodes 6.1 KB. The dashboard and `bench_frames.py` parse every value (checked in modes c, d and e: 32, 192 and 896 values); they read numbers either way. Rounding checked offline for every value up to 200000/16 and the largest: never more than 0.05 off. Image `bench/hex/fw2.10.1.hex`.
  - **Frame time at 25 kHz** (board `#PROF`, mirror-order runs, `bench/frames_fw2.10.1_run2_20261206.csv`): v=192 (default) 0.362 s, unchanged; v=96 0.246 s (0.263 s with 2.10.0); v=64 0.209 s (0.263 s). Sending now takes about 8 ms of CPU per frame and never holds a frame back; the frame time is the measurements again. Noise: v=192 0.180 %, v=96 0.227 %, v=64 0.285 % (median channel), matching 2.10.0. A first set of runs a few minutes earlier showed 2-3x the noise in all but its last run, then it was gone: the same on-and-off disturbance as the 40-50 kHz spectroscopy episode, not the format.
- **6 Dec 2026: fw 2.10.0, imaging frequency `m f=` (5-35 kHz in 5 kHz steps).** The cos/sin tables are now computed for the frequency (any multiple of 5 kHz repeats every 32 samples at 160 kSPS, so the folded DFT, the window tables and the i/v rules stay as they were); at 25 kHz they are bit-identical to the old fixed tables. `meas_drive_ready` sets the frequency as well as the amplitude at each frame; time series uses it too, spectroscopy hands it back after a sweep, and `r ch=b` measures at it (`r f=` with `ch=b` is refused). The `#MEAS` line gains `f=`. Check: interleaved against 2.9.2 at 25 kHz (A B B A, 10 frames per run), values +0.61 % (within the 1.37 % run-to-run change), noise 0.18 % both, board frame period 0.363 s both. Image `bench/hex/fw2.10.0.hex`.
  - **Frames at 15 kHz against 25 kHz** (saline, 16 electrodes, 12 frames per run, settings alternated in mirror order; `bench/freq_frames_20261206.csv`, `bench/freq_frames_v96_20261206.csv`). Noise is frame-to-frame standard deviation per channel; "weakest" is the median over the 20 channels with the smallest values.

    | Setting | Frame | Noise, median | 90th percentile | Weakest 20 |
    | --- | --- | --- | --- | --- |
    | 25 kHz v=192 (default) | 0.363 s | 0.163 % | 0.544 % | 0.817 % |
    | 15 kHz v=192 | 0.363 s | 0.178 % | 0.500 % | **0.507 %** |
    | 25 kHz v=96 | 0.263 s | 0.217 % | 0.733 % | 1.098 % |
    | 15 kHz v=96 | 0.263 s | 0.230 % | 0.581 % | **0.650 %** |
    | 15 kHz v=64 | 0.263 s | 0.307 % | 0.808 % | 0.841 % |
    | 15 kHz v=64 s=100 | 0.263 s | 0.298 % | 0.780 % | 0.837 % |
    | 10 kHz v=64 | 0.263 s | 0.374 % | 0.773 % | 0.497 % |

    15 kHz cuts the noise on the weak channels by about 1.6x at the same frame time, while the median channel is about 7 % noisier; the raw-capture estimate (half the noise everywhere) held only for the weak channels. A settle wait (s=100) does not help at 15 kHz. Values at 15 kHz are x0.872 of 25 kHz, at 10 kHz x0.734 (the measurement chain, not the saline), so a reference must be taken at the frequency in use.
  - **Frame time floor: the serial link.** With v=96 or v=64 the frame period is 0.263 s whatever the frequency: `#PROF` shows print 113 ms and sequence wait 19 ms, so the CPU is waiting for the UART. A 16-electrode frame is about 2.7 KB of text, about 0.23 s at 115200 baud. Shorter blocks cannot make frames faster than about 0.26 s until the link is faster (higher baud rate) or the frame is shorter (fewer characters per value or a binary format), both of which need matching dashboard changes.
- **6 Dec 2026: imaging measurements at other drive frequencies (raw captures, fw 2.9.2 `r f=`, saline).** Six measurements of the 16-electrode table, chosen from one frame: the weakest (frame value 237), two weak ones (278, 407), typical (2064), strong (3643) and the strongest (8228). At each of 5, 10, 15, 20, 25, 30 and 40 kHz, 6 repeats of imaging-length blocks (TIA 64, AN_A 192 samples, 150 us after the switch, Hann + straight-line removal); the spread is the standard deviation of V/I over the repeats, so each figure is rough (6 repeats).

  | Drive | Voltage vs 25 kHz (median) | V/I spread (median of 6) |
  | --- | --- | --- |
  | 5 kHz | x2.44 | 1.59 % |
  | 10 kHz | x2.28 | 0.42 % |
  | 15 kHz | x1.68 | **0.23 %** |
  | 20 kHz | x1.24 | 0.39 % |
  | 25 kHz | x1.00 | 0.44 % |
  | 30 kHz | x0.78 | 0.65 % |
  | 40 kHz | x0.48 | 1.42 % |

  The drive current reads about 12000 codes at 5 kHz, 8000 at 10 kHz, 5500 at 15 kHz and 2800 at 25 kHz. On the weak measurements the voltage gain at low frequency is largest (x3.6 to x5 at 10 kHz). 5 kHz is worse despite the larger signal: the current block then holds 2 periods, and the voltage shows large peaks just after the switch (up to about 13000 codes), so 150 us is not enough settling there. 15 kHz (and 10 kHz) divide the 160 kSPS rate exactly (32 and 16 samples per period), as 25 kHz does (32 samples per 5 periods), so the folded DFT still applies. Not yet tested: whole frames at 15 kHz (the imaging DFT and window tables are built for 25 kHz, `FREQ`), contact impedance on skin, and the drive current in amperes against the limits for a person, which fall with frequency.
- **6 Dec 2026: the ~60 kHz tone with the electrode array unplugged (fw 2.9.2, mode `h`).** Same captures with the array on saline, then with the FPC unplugged: the tone on AN_A was 212-226 codes at 60.3-60.5 kHz plugged and 219-223 codes at 60.3-60.4 kHz unplugged, on every voltage setting tried. It does not come in through the electrodes; it is made on the board. With nothing connected the drive current still reads 157 codes at 25 kHz (2805 on saline), and AN_A 10-79 codes at 25 kHz depending on the voltage pair.
- **6 Dec 2026: fw 2.9.2, `r f=<Hz>` sets the excitation frequency for raw captures in mode `h`.** 100 to 79000 Hz. The frequency stays until the next `f=` or until `h` is left (every other mode starts again at 25 kHz, as before); the `#RAW` header's `f=` gives the frequency used. Refused outside `h` (`#ERR raw f= needs raw capture mode h`) and out of range. Imaging, time series and spectroscopy unchanged. Checked: `r f=50000 ch=i` puts the current peak at 50 kHz, the next `r` keeps 50 kHz, and `d` then `h` gives 25 kHz again. Image `bench/hex/fw2.9.2.hex`.
  - **Tone against excitation frequency** (saline, 2048-sample captures, excitation 20 to 75 kHz in 14 steps): the ~60 kHz tone on AN_A stays at 60.0-60.2 kHz and 190-220 codes at every excitation frequency. It does not follow, grow with or lock to the excitation. The noise floor on AN_A within 4 kHz of the excitation is the same at 50 kHz as elsewhere (0.07 against 0.09 codes), so the tone does not leak into nearby frequencies. The measured drive current falls steeply with frequency (TIA 25 kHz amplitude 3795 codes at 20 kHz, 578 at 50 kHz, 98 at 75 kHz), so the high-frequency points have much less signal.
  - **40-50 kHz spread comes and goes:** on the spectroscopy electrodes (0,16,4,2), with the excitation restarted at each frequency as a sweep does, V/I repeated within 0.36 % at 50 kHz and 0.94 % at 65 kHz over 8 rounds. Mode `b` straight afterwards: 40 kHz 0.69 %, 50 kHz 0.72 %, 65 kHz 1.40 %, 70 kHz 1.08 % (earlier the same day 50 kHz was 6-10 %, on both 2.9.0 and 2.9.1). Not caused by the tone or by the frequency change; cause still unknown (something that varies over time).
- **6 Dec 2026: fw 2.9.1, the 60 kHz spectroscopy point moves to 65 kHz.** `multifrequency[]` and `stringfreqs[]` in `Source/modes.h`; the dashboard's starting frequency list too (it now also plots the points in frequency order). Check, saline, three runs of about 20 sweeps: 65 kHz spread 1.4-2.2 % between sweeps, against 24 % at 60 kHz with 2.9.0. In the same session 50 kHz had become noisy (8.7-9.8 %) and 40 kHz 1.9-3.0 % (both 0.4-0.6 % an hour earlier). 2.9.0, flashed back for one run, showed the same (50 kHz 6.0 %, and its 60 kHz point read about 16 k against about 700), so the change is the ~61 kHz tone drifting, not 2.9.1: raw captures in mode `h` put it at 59.6-60.1 kHz this time (60.2-60.3 kHz an hour earlier). 200 Hz-30 kHz stayed at 0.2-0.4 %. Time series 25.0 lines/s, 0.20 %. Image `bench/hex/fw2.9.1.hex`.
- **6 Dec 2026: fw 2.9.0, time series and spectroscopy on the imaging method.**
  - **Time series (`a`):** the imaging measurement (`meas_run`: TIA block, then AN_A block, DFT on the CPU with the `m` settings) repeated on one fixed electrode setting, measurement 0 of the 16-electrode table, so the muxes are in a known state (before, they stayed wherever the previous mode had left them, and the level moved between sessions). Each line is the mean of the measurements in its 40 ms, so lines come at a steady 25 per second (`TS_RATE_HZ`), in the old number format.
  - **Spectroscopy (`b`):** per frequency, the waveform generator is restarted at that frequency (at the `m x=` amplitude), then 2000 raw samples (12.5 ms, as the hardware DFT took) of TIA and of AN_A are each reduced by a Hann-windowed DFT at that frequency (`bis_window_build`, Q30 rotation tables in `meas_wcs`). Same output lines as before. Afterwards the generator goes back to 25 kHz and the imaging window tables are rebuilt on the next frame. Mode `b` now runs the same set-up as the other measurement modes (`init_mode_tetramux`); `init_mode_bis` is gone.
  - **Check, saline (dashboard closed):** time series 25.4 lines/s, mean 397.7, standard deviation 0.19 %, min-max 395.8-400.1, no two-level jumps (the old hardware-DFT time series stepped by about 1 % between two levels). Spectroscopy: a sweep every 0.82-1.04 s; sweep-to-sweep spread 0.2-0.4 % from 200 Hz to 30 kHz, 0.4-0.6 % at 40-50 kHz, 1.1 % at 70 kHz, and **24 % at 60 kHz**: raw captures show the ~61 kHz tone wandering over about 59.8-60.4 kHz on AN_A, right on that point. Imaging (`d`) values are unchanged after `b` and after `a` (median ratio 1.0000, 10th-90th percentile 0.999-1.001 against the frames before).
  - **Dashboard (OpenEIT repository):** the Time Series tab now plots every value (it kept only the last line of each 0.2 s refresh), spaces them at 25 per second, carries the low-pass filter state across refreshes, and starts an empty graph when the tab opens. On the board: a continuous trace at about 388 Ω, ±1 Ω.
  - Image `bench/hex/fw2.9.0.hex`.
- **6 Dec 2026: fw 2.8.0, raw capture mode `h`, and the dashboard Raw tab.**
  - **Mode `h`** runs no frames and prints nothing on its own (status line `mode=h n=0`). `r` answers at once (0.15 s for `r ch=b`, against waiting for the end of a frame in c, d and e), and afterwards the muxes stay on that capture's electrodes with the excitation on, so a scope can look at one setting for as long as needed. In `h`, `i=` indexes the 32-electrode table; `el=` is the usual way to choose. Entering `h` runs the same drive set-up as the start of an imaging frame (`meas_drive_ready`: window tables and the `m x=` amplitude restart), so `r ch=b` captures exactly an imaging measurement with the current `m` settings.
  - **Check, saline** (drive 0 to 16, voltage 14 to 12, `r ch=b`, alternating d, h, d, h, 3 captures each): TIA 25 kHz amplitude 2854-2860 / 2856-2858 / 2855-2874 / 2878-2880 codes, AN_A 619-625 / 620-622 / 619-626 / 629-632. Raw mode and imaging give the same drive and signal; the small rise is the fresh saline settling. Switching to `h` takes 0.1 s; `d` goes back to imaging at once.
  - **Dashboard Raw tab** (OpenEIT repository): four electrode choices 1-32 (A+, A-, V+, V-) with presets (opposite drive, adjacent drive, same-electrode test). It switches the board to `h`, sends `m` and `r ch=b el=...`, and shows the whole capture with the TIA and AN_A blocks shaded, the spectrum of each block, and a table: 25 kHz amplitude and phase, DC offset, what is left after DC and the sine, lowest and highest code, samples near full scale, the value as imaging would report it, the V minus I phase, and the `m` settings. Repeat every second; save as CSV (same format as `bench_frames.py raw`); open saved captures. The ~61 kHz tone stands out clearly in the AN_A spectrum. Also: longer recordings of one input (`r ch=v|i n= w=`, up to 2048 samples, 12.8 ms), which show a second, smaller tone near 74 kHz; an approximate mV axis (3.6 V span over 16 bits after an input gain of 1.5, from the vendor examples, not yet checked against the datasheet); and leaving the tab puts the board back in the imaging mode it was in (d by default).
  - Image `bench/hex/fw2.8.0.hex`.
- **5 Dec 2026: hardware notes moved out of this repository.** They are kept privately.
- **5 Dec 2026: three front-end checks without a scope (fw 2.7.4). No clipping and no memory effect on saline at 800 mV; the ~61 kHz tone is made in the in-amp output stage.**
  - **fw 2.7.4:** `r pre=A+,A-,V+,V- pw=<us>` holds other electrodes for pw µs (default 2000) just before the capture. Imaging unchanged. New `tools/front_end_tests.py` with the three tests. Image `bench/hex/fw2.7.4.hex`.
  - **1. Clipping (linearity):** frames at x=800, 100, 200, 400, 800 mV with v=576, 15 each (`bench/lin_x*_20261205_1707*`–`1708*`). Each value is |V|/|I|, so it shouldn't depend on the drive. Against x=800 (drift between the two x=800 runs: median 1.0001, 10th–90th percentile 0.998–1.002):

    | Drive | Median | 10th–90th | Channels off by >1 % and >4 standard errors |
    | --- | --- | --- | --- |
    | 100 mV | 0.9999 | 0.995–1.004 | 0 |
    | 200 mV | 1.0000 | 0.998–1.002 | 0 |
    | 400 mV | 1.0001 | 0.999–1.001 | 0 |

    No channel clips or bends at 800 mV on saline. The step 3 worry (mux clipping) isn't showing up here on saline; skin could still differ, but it's no longer the top item.
  - **2. Memory (history):** one measurement right after the muxes held other electrodes for 2 ms, 4 repeats each. Target 0,16,14,12 (strong): V/I within −0.22 to +0.13 % of the same-electrode control (repeat spread 0.26 %); target 0,16,8,6 (weak): within ±1.8 % (repeat spread 3.2 %, standard error 1.6 %). Drive current within 0.07 % in every case. So nothing holds charge from one measurement to the next. The drive-current changes seen before (770–3843 codes for one drive pair) follow where the voltage muxes are *now*: the voltage path loads or couples into the drive while connected.
  - **3. The ~61 kHz tone:** raw AN_A, 2048 samples, 3 repeats each:

    | AN_A input | 25 kHz (codes) | Tone (codes) | Tone frequency |
    | --- | --- | --- | --- |
    | Both in-amp inputs on the driven A+ electrode, x=800 | 0.8 | 227 | 60.60 kHz |
    | Same, x=50 | 0.1 | 226 | 60.60 kHz |
    | Pair 8,6, x=800 / x=50 | 72.3 / 4.6 | 224 / 224 | 60.3–60.4 kHz |
    | Both inputs on electrode 8, x=800 | 863 | 228 | 60.7 kHz |
    | ADC alone (`adc=0x21C`) | 0.1 | 0.1 | — |

    The tone doesn't change with the drive (16x apart) or with what the in-amp inputs see, and the ADC alone doesn't have it. It is made between the in-amp and the ADC (hardware candidates are in the hardware notes). It is 3x the weakest signals; the Hann window keeps it out of the values, but it costs headroom and may add noise. It could also be a higher frequency (e.g. 99.4 or 220.6 kHz) folded down by the 160 kSPS sampling: the scope will tell.
- **5 Dec 2026: fw 2.7.3, faster mux switching. 0.371 → 0.364 s per frame (−2 %, board `period=`); values unchanged.**
  - **Where the gap between measurements goes** (`m p=1`, new `pins=` field): at 2.7.2 the 22.8 ms "mux" phase per frame was 11.5 ms of address-pin writes and 12 ms of sequence start (the Analog Devices driver loading the 11 commands by DMA and waiting for its interrupt). The 20 driver calls weren't the slow part; the file is built for size (`-Os`), so the per-pin loop was.
  - **Change:** the address masks for every mux and electrode number are worked out once (`mux_mask`, 1.5 KB in RAM1), so a switch is six register writes (GPSET/GPCLR on ports 1–3). The next measurement's electrodes go on as soon as the DMA has the current one's last needed sample, during its 8 spare samples, so the switch is off the critical path and the new electrodes get a little more settling than before. Offline check: the masks drive every pin exactly as the old code for all 32 electrode numbers on all four muxes.
  - **Board profile per frame:** pins 11.5 → 1.6 ms (now only the table lookup outside the sequence), sequence start unchanged at 12 ms, `period=` 370.6–371.2 ms on 2.7.2 → 363.5 ms.
  - **Values:** interleaved A B B A against 2.7.2 on saline, 2 × 20 frames: median ratio 1.0085 (10th–90th percentile 1.0077–1.0095), within the same-image change of 0.99 % from reboot to reboot; the tight spread is a uniform gain step, not electrodes in the wrong place. Noise 0.15–0.16 % on both. Files `fw2.7.2_20261205_1647*`/`1648*`, `fw2.7.3_20261205_1647*`/`1648*`; image `bench/hex/fw2.7.3.hex`.
  - **What's left between measurements:** about 118 µs each beyond the samples: 65 µs sequence start, the rest sequencer start-up, stop and check. Cutting the start would mean loading the command FIFO without the driver's DMA and interrupt; about 3 % of the frame at most.
- **5 Dec 2026: the same-electrode signal, chased with firmware only. The voltage path on V3 is not a clean difference measurement: it picks up the drive and loads the phantom. That front end, not the ADC, is the main noise and error source.**
  - **New `tools/same_el.py`:** runs `r el=... ch=b` (one imaging measurement on chosen electrodes) and reports the 25 kHz phasors of the drive current (TIA) and the voltage (AN_A), with the voltage's phase against the current. Saline, fw 2.7.2.
  - **Both in-amp inputs on one electrode** (drive 0,16 unless noted):

    | V electrodes | I (codes) | V (codes) | V/I | V phase vs I |
    | --- | --- | --- | --- | --- |
    | 8,8 | 3116–3843 | 685–849 | 0.22 | +124° |
    | 6,6 / 7,7 / 14,14 | 1444 / 770 / 1266 | 335 / 173 / 197 | 0.23 / 0.22 / 0.16 | +124° / +124° / +101° |
    | 8,8, drive reversed (16,0) | 3767 | 985 | 0.26 | +110° |
    | 8,8, drive 4,20 | 1411 | 340 | 0.24 | +127° |
    | 8,8 at x=400 / x=50 | 1334 / 219 | 296 / 44 | 0.22 / 0.20 | +124° / +125° |
    | 0,0 (on the A+ electrode) | 2909 | **1** | 0.000 | — |
    | 16,16 (on the A− electrode) | **13123** | 1862 | 0.14 | −10° (noise floor 57 codes) |

    The pickup is a fixed fraction of the drive current (about 0.22 at +124°), the same at every electrode not driven, linear in the drive, and gone when both inputs sit on the driven A+ electrode.
  - **Swapping V+ and V− doesn't just flip the sign:** 14,12 gives 593 codes, 12,14 gives 182; 8,6 73, 6,8 16; 24,22 68, 22,24 97. A true difference would keep its size.
  - **The drive current depends on where the voltage muxes are:** same drive pair, I from 770 to 3843 codes with the V muxes on different electrodes, and 13123 with them on A−. The step 5 finding (up to 25 %) is much larger here. It also wanders between runs (same 8,8: 3116 then 3843 minutes later).
  - **Noise follows the pickup:** the floor is 3–3.8 codes per sample with both inputs on one electrode, against 1.7–2.25 on real pairs and 1.1 for the ADC alone.
  - **Circuit:** the voltage-path analysis is in the hardware notes.
  - **Reading:** the voltage inputs are not high-impedance or isolated from the drive on V3. Likely causes (in the hardware notes) are not separated yet without a scope.
  - **For speed:** none of this is fixable in firmware. The in-amp gain is secondary; the analog front end is the lever.
- **5 Dec 2026: fw 2.7.2, where the voltage noise comes from. The ADC is about a third of it; more in-amp gain would cut frame noise by roughly 10–25 %, not 4x.**
  - **Firmware 2.7.2:** `r` takes `el=A+,A-,V+,V-` (any electrodes 0–31) and `adc=<cfg>` (the ADC input: MUX_SEL plus GAIN_OFFS_SEL<<8). Imaging unchanged. Image `bench/hex/fw2.7.2.hex`.
  - **New `tools/noise_source.py`:** captures 2048 samples (w=1000 µs) from each source and reports the white-noise floor, codes rms per sample, from the median Hann band power clear of 25 kHz, its harmonics and the ~61 kHz tone. Files `bench/raw/nsrc_*`, `nsrc2_*` (16:29–16:30), saline, 800 mV.

    | Input | Floor (codes rms) | 25 kHz (codes) |
    | --- | --- | --- |
    | ADC alone (`adc=0x21C`, AUX offset-calibration input, same gain/offset path as AN_A) | **1.10–1.16** | 5–8 |
    | Weak pair, i=50 (el 8,24,6,4) | 1.68 | 75 |
    | Weak pair, el 0,16,8,6 | 1.96 | 73 |
    | Strong pair, i=5 (el 0,16,14,12) | 2.25 | 651 |
    | Both in-amp inputs on one electrode (8, 14, 24, 30, or 1) | 3.0–3.8 | **790–870** |

  - **Share of the noise:** the ADC is about 40–45 % of the noise power on weak pairs and about 25 % on strong ones. The rest enters before the ADC (in-amp and its inputs) and grows a little with the signal. These floors explain the frame-to-frame value noise: at v=192 they predict 0.28 % on i=50 (measured about 0.37 %) and 0.043 % on i=5 (about 0.05 %).
  - **What a gain of 7.9 would do:** shrink the ADC share by 5.3x, leaving the rest: noise down about 26 % on weak pairs, 13 % on strong ones. Comparable to the 2.6.1 drive increase: worth doing in hardware, but it won't halve the frame time.
  - **Unexpected:** with both in-amp inputs on the same electrode there should be no 25 kHz difference signal, but there is 790–870 codes, more than the strongest real pair, and nearly the same at every electrode, mid-array included. So it is not the electrode's common-mode voltage. Something besides the electrode difference reaches the in-amp, or two muxes on one electrode load it unequally. It fits the step 5 finding that the voltage inputs draw drive current. Not explained yet; it matters for the hardware more than for speed.
- **5 Dec 2026: step 8, in-amp gain, checked from saved raw captures. The voltage signal uses under a tenth of the ADC's code range; a higher gain looks worth one resistor swap.**
  - **Gain:** the firmware's `INST_AMP_GAIN` is 1.494, and the measured levels fit it.
  - **Headroom at 800 mV** (`bench/raw/drive_x800_*`): i=5 AN_A 25 kHz amplitude 649 codes, DC offset +1500 to +1700 codes, peak 2541 codes; i=50: 75 codes, offset about −1000. The strongest channel in a v=192 frame (i=69) reads 1.28x i=5, so its peak is about 3000 codes of ±32768 (assuming the whole code range is usable, not yet checked against the datasheet). A gain of 4–5 would keep the peak near 15000 codes. The DC offset and the ~61 kHz tone grow with it.
  - **Noise floor of the voltage samples** (median power in bands clear of 25 and 61 kHz, Hann): 1.5–1.7 codes rms per sample on i=50 at 300 and 800 mV alike, 2.3–2.5 codes on i=5. It doesn't change with the drive, so it is electronic noise after the electrodes: the in-amp output or the ADC. If most of it is the ADC, a gain of 4 cuts the voltage noise in values by 4.
  - **What it might buy, from the item-3 fit** (σ² = A/nv + B, median A part 0.141 %, floor B 0.060 % at v=192): with A/16 the noise at v=192 would be about 0.07 %, or the 0.15 % of today at a much shorter window, a frame near 0.2 s. An upper bound: the drive increase in 2.6.1 delivered about half of its expected gain, and in-amp input noise would grow with the gain.
  - **Next:** a test that shows whether the floor is the ADC (needs the ADC input switched to a quiet node, or the in-amp inputs shorted), or change the in-amp gain on one board and compare noise with `bench_frames.py` (update `INST_AMP_GAIN` to match).
- **5 Dec 2026: item 3, a voltage window length per measurement, tested offline. Little to gain for the default images; no firmware written.**
  - **Data:** uniform v=96, 192 and 576 on fw 2.7.1, saline, 2 × 30 frames each (`bench/v96_*`, `v192_*`, `v576_*`, 16:02–16:04). `tools/window_plan.py` fits each channel's noise as σ² = A/nv + B (A averages down with the window, B doesn't) and plans lengths in steps of 32 between 64 and 576.
  - **Measured relative noise:** v=96 median 0.222 % (90th 0.789 %, max 2.83 %); v=192 0.153 % (0.589 %, 1.53 %); v=576 0.103 % (0.332 %, 1.16 %). Floor B: median 0.060 %, 90th 0.146 %.
  - **Noise is additive:** in value units it is about the same on every channel (v=192, by signal quartile weak → strong: 2.51, 2.42, 2.57, 3.38). Weak channels look noisy only in relative terms.
  - **Planned windows, relative noise:** longer windows on weak channels, shorter on strong. Same 90th percentile as v=192: 0.271 s instead of 0.371 s, but the median rises 0.15 → 0.27 %. Same frame time, time shared as √A: 90th 0.59 → 0.39 %, max 1.53 → 1.08 %, median 0.15 → 0.19 %.
  - **Planned windows, absolute noise:** what the dashboard's default reconstruction uses (`jac`, and `greit`, both `normalize=False`; only `bp` normalises). Best sharing at the same frame time lowers the total variance by only 1.6–1.9 % (v=128 to 288). Uniform windows are already near-best.
  - **Conclusion:** not worth the firmware (per-measurement wait patching, a table of windows and constants per length) for the default images. Worth revisiting only for normalised reconstruction, or if the weak channels' relative noise turns out to matter.
- **5 Dec 2026: fw 2.7.1, power-up default v=192. 0.371 s per frame, 0.151 % noise.** Jean's choice of speed over the 0.13 % of v=288.
  - Bare `m` replies `#MEAS i=64 v=192 s=0 a=0 w=2 p=0 q=0 k=8 g=4 j=8 e=8 x=800 fs=160000`.
  - 40 frames on saline straight after flashing: host average 0.374 s, board `period=` **0.371 s**, median channel noise **0.151 %** (`bench/fw2.7.1_20261205_155802.csv`; image `bench/hex/fw2.7.1.hex`). Values as `m v=192` on 2.7.0 (1.0000 against v=288, see below).
  - Against the start: 2.0.0 7.78 s per frame (21x faster now); 2.1.0 5.35 s at 0.10–0.13 % noise (14x).
- **5 Dec 2026: fw 2.7.0, faster windowed DFT. CPU per frame 0.48 → 0.21 s; the AFE is again the only limit. Defaults and frame time unchanged (0.485 s); v=192 now gives 0.37 s at 0.15 % noise.**
  - **Change:** one table per block of {w·cos, w·sin} pairs, rounded to 16 bits (`meas_wcs`, 8 KB in RAM0; the old Hann table left RAM1), so the sample loop is two `smlal` multiply-adds, a running sum and a sum of running sums (13 instructions per sample; Σk·x = n·Σx − Σ running sums). The baseline step uses factors precomputed from the rounded table and a few float operations; the centred sum d = 2Σ(k−kc)x is formed exactly in 64 bits first, so the floats don't cancel. Before, about 0.4 ms per call went on software double arithmetic. RAM0 now 13.6 of 16 KB.
  - **Offline check** against the 2.6.1 estimator (integer-exact model, float steps rounded to 32 bits) on 45 saved raw captures and seven block placements and lengths (`bench/raw/edges_*`): worst difference 0.0087 % (a TIA window starting right at the switch with s=0); 0.0012 % for the table rounding alone.
  - **`m p=1` at the defaults:** dfti 129 → 37 ms, dftv 292 → 114 ms per frame; total CPU (with mux, calc, print) about 0.21 s against 0.485 s of AFE time (seqwait 277 ms).
  - **A/B by flashing, 2.6.1 against 2.7.0:** not usable for values. Every reflash stepped the values by up to 1.1 % either way, whichever image (runs `fw2.6.1_*`, `fw2.7.0_*` 15:47–15:50). The AFE calibrations run at each boot, so the absolute gain likely shifts by up to ~1 % per reset; value checks between images need more rounds, or settings on one image. Noise matched: 0.12–0.13 % on both.
  - **Settings on one image** (A B B A, 2 × 20 frames; frame times are the board's `period=` from `m p=1` probes, the host's whole-run average reads high by up to ~0.05 s over 20 frames):

    | A → B | Frame (board) | Noise | Values B / A |
    | --- | --- | --- | --- |
    | i=64 → i=32 | 0.485 → 0.446 s | 0.13 → **0.18 %** | 0.9995 |
    | i=64 v=288 → i=96 v=256 | same | 0.130 → 0.128 % | 1.0000 |
    | v=288 → v=192 | 0.485 → **0.371 s** | 0.131 → **0.150 %** | 1.0000 |

    Files `i64_*`, `i32_*`, `i64v288_*`, `i96v256_*`, `v288_*`, `v192_*` (15:50–15:53). The current block matters for noise (halving it costs more than it saves); the 64/288 split is about right.
  - Defaults unchanged at i=64 v=288 (0.485 s, 0.13 %). `m v=192` gives 0.37 s at 0.15 %, still below 2.5.1's 0.16 %.
- **5 Dec 2026: fw 2.6.1, power-up defaults v=288 and drive 800 mV. 0.49 s per frame, 0.14 % noise.** Jean chose to make it the default before the drive current is measured in amperes (still on the to-do list).
  - Bare `m` replies `#MEAS i=64 v=288 s=0 a=0 w=2 p=0 q=0 k=8 g=4 j=8 e=8 x=800 fs=160000`. The generator starts at 599 mV (`VPEAK`, set at mode init) and the first imaging frame restarts it at 800 mV. A raw capture after boot (`bench/raw/boot261_i5_20261205_153257.csv`) shows TIA 4079 codes at i=5, as at 800 mV (599 mV gave ~3035).
  - 30 frames on saline straight after flashing: **0.491 s per frame, median channel noise 0.136 %** (`bench/fw2.6.1_20261205_153319.csv`; image `bench/hex/fw2.6.1.hex`). The values match 2.6.0's defaults (1.0000, see the A/B in the entry below).
  - Against the start: 2.0.0 took 7.78 s per frame; 2.1.0 5.35 s at 0.10–0.13 % noise. 2.6.1 is 15.8x faster than 2.0.0 and 10.9x faster than 2.1.0.
- **5 Dec 2026: correction, the serial output was never slow. The PC receives data in bursts, and the bench tools timed the bursts. x=800 with v=288: 0.488 s per frame at lower noise than the default.**
  - Busy-waiting for room in the UART ring instead of the driver's sleep (temporary accessor in `sdk/src/uart.c`, reverted) changed nothing, and the `#PROF` print phase stayed at 13 ms: the ring never fills, so the core never waits to print. Over 10 s at v=288 the PC received 21 complete frames (0.48 s each), matching the board's `period=` of 0.489 s.
  - Logging each `#PROF` arrival shows lines reaching the PC every ~0.69 s, with two arriving together every third time: the USB serial driver on Windows passes data on in blocks of a few KB (5.9 kB/s fills about 4 KB in 0.69 s). The tools took the **median gap between frames**, which follows those blocks once frames are shorter than about 0.64 s. That is what the earlier "1.4x" was, and why v=416 looked fine (its gaps lined up with frames). The earlier raw-dump rate (16.6 kB/s, above the line rate) came from the same burstiness.
  - Fixed: `bench_frames.py` (and `meas_probe.py`, `frame_timing.py`) now report the frame time over the whole run, (last − first)/(frames − 1). Over 20 frames it still reads a few % low; `#PROF period=` (with p=1) is the board's own figure.
  - So the previous two entries' conclusions on frame time are wrong: shorter windows do speed up. `m q=1` and `period=` stay as tools.
  - **A/B on one image** (saline, A B B A, 2 × 20 frames, corrected tool): `x599` = defaults (x=599 v=416) against `x800v288` = `m x=800 v=288`: frame **0.639 → 0.488 s (1.31x)**, noise 0.165 / 0.164 % → **0.145 / 0.145 %**, values median ratio **1.0000** (10th–90th percentile 0.9992–1.0008). Files `x599_20261205_1511*`, `x800v288_20261205_1511*`.
  - Not made the default: the drive current at 800 mV is 34 % higher and not yet measured in amperes.
- **5 Dec 2026: the hidden frame time is the serial output. With values not printed, short windows run at full speed: v=288 0.484 s per frame.**
  - New `m q=1` (fw 2.6.0): frames print no values, only `#PROF` with p=1. New `tools/frame_timing.py` times `#PROF` lines on the host and reads the board's `period=`.
  - Host against board frame period (defaults otherwise):

    | Setting | printing values | q=1 (no values) |
    | --- | --- | --- |
    | v=416 | 0.640 s / 0.642 s | 0.640 / 0.637 s |
    | v=352 | **0.781** / 0.564 s | 0.563 / 0.560 s |
    | v=288 | **0.687** / 0.489 s | **0.484** / 0.483 s |
    | v=288 w=0 | | 0.484 / 0.482 s |

  - So printing the 192 values (about 2.7 KB per frame) stalls the board once a frame is shorter than about 0.64 s, and the stall is invisible to the cycle counter: the core sleeps in the serial driver's wait. 2.7 KB in 0.64 s is about 4.2 kB/s, well under the 11.5 kB/s that 115200 baud carries, so the serial path delivers far less than the line rate. Not yet known why. The earlier 1 KB buffer and non-blocking driver tests changed nothing, which suggests the limit is in how the driver feeds the UART rather than the buffer size.
  - The AFE and CPU already allow 0.48 s per frame at v=288 (0.36 s of samples). With x=800, v=288 gives about the noise of today's default (0.14 % against 0.16 %).
- **5 Dec 2026: fw 2.6.0, drive amplitude settable with `m x=` (mV peak, 50–800, default 599). 800 mV: noise −20 %, values unchanged. A shorter voltage window does not yet turn that into speed: frames run ~1.4x slower than the board's own clock says at any v other than 416.**
  - **Setting:** `m x=<mV>` writes the waveform generator amplitude at the start of the next frame. The generator only takes a new amplitude when it starts, so on a change the firmware stops and restarts it, then waits 2 ms. 800 mV is the DAC's full scale (code 2047) with the attenuator off, as imaging runs: the most firmware can add is 34 %. The drive current into the electrodes scales with it. Image `bench/hex/fw2.6.0.hex`.
  - **Check, raw captures** (`bench/raw/drive_x{300,599,800}_i{5,50}_20261205_14291*/14293*.csv`; the 14281*/14283* set, before the restart was added, showed no change at all): TIA 25 kHz amplitude 1527 / 3035 / 4060 codes at 300 / 599 / 800 mV (×1.338 for an expected ×1.336); the V/I ratio stays within 0.4 %. Largest code at 800 mV: 5351 of 32768, so no ADC clipping.
  - **Safety:** the drive current rises with x. It is not measured in amperes here (ADC volts per code and the V3 series parts not checked); a scope across a known resistor would settle it. A larger swing also makes the open V3 mux clipping question (step 3) more likely to matter; no value shift was seen at 800 mV on saline.
  - **A/B on one image** (saline, A B B A, 2 × 15 frames, defaults otherwise): x=599 → x=800: values median ratio **1.0000** (10th–90th percentile 0.9990–1.0007); noise 0.175 / 0.152 % → **0.139 / 0.121 %** (×0.80; purely additive noise would give ×0.75). Files `x599_*`, `x800_*` (14:29–14:30).
  - **x=800 with v=288** against x=599 v=416: noise 0.163 / 0.154 % → 0.142 / 0.143 %, values 0.9999, but frames **0.641 → 0.703 s**, slower. Files `x599_*`, `x800v288_*` (14:30–14:31).
  - **Why shorter v is slower:** `#PROF` now also prints `period=`, the board's start-to-start frame time from its cycle counter. At v=416 it matches the host (0.642 s against 0.641 s). At any other v the host sees frames about 1.35–1.4x longer than the board counts: v=352 0.565 s on the board, 0.765 s on the host; v=288 (w=0) 0.484 s against 0.656 s; v=384 0.60 against 0.84 s. The same happens with w=0, where the CPU is mostly idle, and at x=599, so it is not the drive and not CPU load. The serial line is not it: a 1 KB transmit buffer and a non-blocking UART driver gave the same times (both reverted), and the line carries ≥ 11.5 kB/s against ~4 kB/s needed. The cycle counter stops only while the core sleeps or if the core clock changes, so something does one of these. Probably old: 2.3.2 already measured v=320 at 0.79 s where about 0.6 s was expected (status table, step 7).
  - **So:** the stronger drive works and lowers noise, but trading it for a shorter window needs this timing problem found first. Defaults unchanged (x=599).
- **5 Dec 2026: fw 2.5.0/2.5.1, dead time trimmed. 0.73 → 0.64 s per frame, values and noise unchanged; the trimmed set is the power-up default in 2.5.1.**
  - **2.5.0** makes the fixed dead samples settable with `m`: `k` dropped after the ADC starts (was 16), `g` TIA samples after the TIA block before the switch (8), `j` dropped after the TIA → AN_A switch (16), `e` spare conversions after the AN_A block (32). Layout `[k][TIA i][g][a][j][AN_A v]` then `e`. `#MEAS` now prints `k= g= j= e=` in place of `skip=`. The command line takes up to 79 characters (was 31, too short for a full `m` line). Image `bench/hex/fw2.5.0.hex`.
  - **New tools:** `tools/meas_probe.py` runs a few frames per `m` setting and reports frame time, `#PROF`, failures and the value ratio against the first setting. `tools/raw_repeat.py --setting "m ..."` sends a setting before its captures. `tools/raw_edges.py` slides the w=2 windows across raw captures taken with every skip at zero and reports the value change against a window placed well clear of the edges.
  - **Spare `e`:** 4 and above work; 2 and 0 give no frame (the DMA needs a few conversions past its count). 2.5.1 refuses e below 4.
  - **Edges, raw captures** (15 each, saline, w=2 estimator; files `bench/raw/edges_i{5,50,100}_20261205_134727.csv` with s=50, `edges_s0_i{0,5,50}_20261205_134902.csv` with s=0). A frame runs between captures, so each one switches from the frame's last drive pair, the slow case.
    - TIA start (k), from 0 to 16 samples, with s=50 or s=0: within 0.04 % of a window starting 0.3 ms after the switch, about one standard error.
    - TIA end (g): g=0 −0.02 to −0.03 % (the switch lands ~3 samples early, inside the window's tail); g=4 and up within 0.02 %.
    - AN_A start (j), 0 to 16 samples after the planned switch: within 0.02 %.
    - So with w=2 the Hann taper makes the block edges almost weightless, and the settle wait and extra AN_A wait are not needed.
  - **A/B on one image** (saline, A B B A, 2 × 15 frames), `cur` = 2.4.1 timings (s=150 a=50 k=16 g=8 j=16 e=32), `trim` = s=0 a=0 k=8 g=4 j=8 e=8, both i=64 v=416 w=2: frame **0.730 → 0.637 s** (1.15x), values median ratio **1.0001** (10th–90th percentile 0.9992–1.0012), within the 0.02 % run-to-run change; noise 0.146–0.164 % against 0.157–0.160 %. Files `cur_*`, `trim_*` (13:51–13:52). An earlier pair at v=448 (left over from the raw captures) agreed: 0.766 → 0.676 s, +0.01 %.
  - **2.5.1:** the trimmed set is the power-up default (bare `m` replies `#MEAS i=64 v=416 s=0 a=0 w=2 p=0 k=8 g=4 j=8 e=8 fs=160000`). `m p=1`: total 0.639 s per frame, of which sequence wait 77 ms; the CPU (DFTs 507 ms, mux 22 ms, calc 22 ms, print 11 ms) now takes about 0.56 s per frame, so it becomes the limit after about another 75 ms of trimming. Image `bench/hex/fw2.5.1.hex`.
  - Per measurement now: 64 + 416 samples measured, 28 dead (0.18 ms), about 0.15 ms start-up, 3.32 ms in all.
- **5 Dec 2026: the 16-electrode table drives each opposite pair twice, and on V3 the twins disagree.** `electrode_configuration_16_opposition` has 16 drive pairs that are 8 pairs in both polarities, (0,16) and (16,0) and so on, each with the same 12 sense pairs. With an ideal current source and voltmeter, reversing the drive only flips the sign, so |V|/|I| would repeat and 96 measurements would carry the same information. In the fw 2.4.1 recording (`bench/fw2.4.1_20261205_133005.csv`) the 96 twin pairs differ widely: value ratio twin/original median 1.44, range 0.03 to 10. So on V3 the two polarities are not equivalent, likely the same current leakage through the voltage path that broke step 5. Halving the table is not valid on V3, and the asymmetry deserves a look for image quality and for the hardware.
- **5 Dec 2026: fw 2.4.1, the fast settings are now the power-up defaults: i=64 v=416 s=150 w=2.** Nothing has to be sent; `m` replies `#MEAS i=64 v=416 s=150 a=50 w=2 p=0 skip=16 fs=160000`. 20 frames on saline straight after flashing: **0.734 s per frame, median channel noise 0.157 %** (`bench/fw2.4.1_20261205_133005.csv`; image `bench/hex/fw2.4.1.hex`, CRC 0x7FA9FCE5). The values use the same code as w=2 on 2.4.0, which matched the plain window (1.0000). Against the start: 2.0.0 took 7.78 s per frame, 2.1.0 5.35 s at 0.10–0.13 % noise.
- **5 Dec 2026: fw 2.4.0, Hann window with baseline removal. Noise 0.40 → 0.15 % at 0.80 s per frame; 0.73 s with a 150 µs settle, same noise.**
  - **150 µs settle on fw 2.3.2 (plain window)**, `m i=64 v=416`, s=150 against s=500: values +0.00 %, frame 0.80 → 0.73 s, but noise 0.39 → 0.50 % (files `s500_*`, `s150_*`, 13:18–13:19). Likely the TIA's decaying DC offset: its slope is steepest just after the switch and leaks through a plain window.
  - **New `m w=0|1|2`** (fw 2.4.0): 0 plain folded DFT (the 2.3.2 code, default), 1 periodic Hann, 2 Hann after removing each block's least-squares straight line. The Hann tables (Q15) and their constants are rebuilt only when i or v change (`meas_window_build`), in RAM1 (now 12 of 16 KB). The baseline is removed exactly through precomputed window sums, so the sample loop only adds two sums. Checked offline against a float reference on the saved raw captures: within 0.013 % (a first version that shifted each windowed sample right by 15 bits was off by up to 0.14 % on a weak channel). A pure ramp gives exactly 0 through w=2, but 74 codes of 25 kHz through w=1 (5 codes per sample over 416 samples).
  - CPU time per measurement at i=64 v=416: w=0 0.67 ms, w=1 2.06 ms, w=2 2.60 ms, all hidden behind the 3.8 ms sequence (frame 0.795 s in each case; `#PROF seqwait` stays above 0).
  - **A/B on one image** (saline, A B B A, 2 × 15 frames, `m i=64 v=416`):

    | A → B | Noise | Values B / A |
    | --- | --- | --- |
    | w=0 → w=1 (s=500) | 0.40 → **0.15 %** | 1.0000 (0.998–1.002) |
    | w=1 → w=2 (s=500) | 0.165 → 0.159 % | 1.0000 (0.999–1.001) |
    | w=2: s=500 → s=150 | 0.155 → 0.152 %, frame 0.80 → **0.73 s** | 1.0000 (0.999–1.001) |

    Files `w0_*`, `w1_*`, `w2_*`, `w2s500_*`, `w2s150_*` (13:21–13:24); image `bench/hex/fw2.4.0.hex` (CRC 0xC61427AC).
  - With w=2, the 150 µs settle no longer costs noise: removing the TIA's DC slope was what the short settle needed.
  - Against 2.1.0 (5.35 s per frame, noise 0.10–0.13 %): `m i=64 v=416 s=150 w=2` gives 0.73 s and 0.15 %. Values: w=0 runs the 2.3.2 code unchanged, and w=2 matches w=0 (1.0000), so the chain to 2.1.0 holds (about −0.4 %, see the 2.3.2 entry).
  - Defaults were left at i=160 v=640 s=500 w=0 in 2.4.0; 2.4.1 makes i=64 v=416 s=150 w=2 the default.
- **5 Dec 2026: the settling after a mux switch is shorter than logged; what looked like AN_A settling was the 61 kHz tone.** Re-read of `bench/raw/settle_i5_v_*`, `settle_i5_i_*` and `vsw_i185_v_*` (raw, w=0, 32-sample blocks):
  - AN_A, the 25 kHz amplitude: 1.22 (i=5) or 0.81 (i=185) of final in the first 0.2 ms, then within 0.6 % by 0.2 ms. After that it swings between 0.97 and 1.006 with a 1.2 ms period that repeats to the end of the capture (6 ms). That swing is the beat of the ~61 kHz tone in short blocks, not settling. The earlier "AN_A ~0.8 ms after a drive change" came from these swings.
  - TIA: the 25 kHz amplitude is within 0.1 % by 0.2 ms. Its DC offset decays slowly (−828 → −25 codes over about 3 ms, time constant about 1 ms). A whole-period DFT almost ignores DC; a slope leaks a little, and a Hann taper or a removed linear baseline would cut that further.
  - So the useful-time cost per measurement is mostly the fixed `s` wait (500 µs), not a long transient. Subtracting a model of the transient isn't needed for the 25 kHz part: it is over in about 0.2 ms. Removing the DC trend is cheap and fits with the Hann work.
  - To check on the board: `m s=150` against `m s=500` with interleave (values must not move).
- **5 Dec 2026: noise tests without longer frames (ideas 1, 3 and 9 of 10; fw 2.3.2, saline).**
  - **Idea 1, tapered window against the ~61 kHz tone, offline.** New `tools/raw_repeat.py` repeats `r ch=b` captures; new `tools/raw_noise.py` compares estimators on them. 20 captures each at i=5, 50 and 100 with `m v=1280`, so 2, 4 and 8 ms windows come from the same data. Files `bench/raw/rep_i{5,50,100}_20261205_130403.csv`.
    - The interfering tone is on every AN_A capture: 220–240 codes, at 60.0, 60.5 and 61.5 kHz in the three files, so its frequency drifts.
    - Capture-to-capture ratio noise:

      | Measurement (25 kHz signal) | rect 2 ms | Hann 2 ms | two-tone fit 2 ms | rect 4 ms | Hann 4 ms |
      | --- | --- | --- | --- | --- | --- |
      | i=50 (58 codes, tone 4x larger) | 0.58 % | **0.29 %** | 0.27 % | 0.55 % | **0.24 %** |
      | i=100 (149 codes) | 0.17 % | 0.18 % | 0.16 % | 0.13 % | **0.10 %** |
      | i=5 (490 codes) | 0.15 % | 0.16 % | 0.15 % | 0.14 % | 0.14 % |

    - Hann halves the noise on weak channels and changes little on strong ones. Blackman-Harris is a little worse than Hann. The two-tone fit is barely better than Hann and needs the drifting tone tracked, so Hann is the practical choice. Means against rect: −0.03 to −0.11 % on weak channels (rect picks up leaked tone power), under 0.01 % on strong ones.
    - On the strong channel the noise does not fall with longer windows (0.15, 0.14, 0.14 % at 2, 4, 8 ms): a floor that is not white ADC noise.
  - **Idea 3, current samples moved to the voltage block, same frame time.** `interleave "i160v320=m i=160 v=320" "i64v416=m i=64 v=416"`, 2 rounds × 15 frames: noise 0.46 → **0.41 %** (as √(416/320) predicts), values −0.01 %, frame 0.80 s both. Files `i160v320_*`, `i64v416_*` (13:07–13:08). The shorter TIA block adds no visible noise.
  - **Idea 9, how much of the noise is the phantom.** 60 frames at `m i=64 v=416`, `bench/long-i64v416_20261205_130933.csv`:
    - Per-channel noise median 0.405 % (quartiles 0.26–0.92 %); the successive-difference noise is the same, 0.405 %, so there is no slow drift within 48 s.
    - Shared patterns across channels (principal components of the relative deviations) hold about 3 % of the variance beyond a shuffled baseline. Removing the top three changes the median noise from 0.405 to 0.393 %.
    - The quietest quarter of channels (median 0.19 %): frame-to-frame changes are uncorrelated between channels (mean correlation −0.003, shuffled 0.012).
    - So the frame-to-frame noise is almost all channel-independent, which points to the electronics, not saline motion. Motion slower than about a minute, like the earlier run-to-run steps, would not show here.
    - A prediction of the electronic noise from the white residuals of the raw captures overshot the measured noise on all three channels (0.35 / 1.25 / 0.62 % predicted, 0.22 / 1.02 / 0.12 % measured). The residuals probably still hold excitation harmonics that whole-period windows reject. Inconclusive, not used.
    - A resistor load would still give the direct electronic floor.
  - Not yet in firmware: the Hann window. With i=64 v=416 (0.80 s per frame), Hann should bring the weak channels down by about half. A taper can't use the folded DFT (one multiply per sample again), but the pipeline hides the CPU time.
- **5 Dec 2026: fw 2.3.2, per-measurement overhead removed (step 7). 1.19 s per frame at the 2.3.0 settings, 0.79 s with a 2 ms voltage window; values unchanged.**
  - **`m` A/B on one image** (fw 2.3.0, saline, A B B A, no reflashing; `bench_frames.py interleave` now takes `label="m ..."`):
    - settle `s=1000` against `s=500`: values +0.00 % (10th–90th percentile 0.998–1.002), so 0.5 ms is enough. Files `s500_*`, `s1000_*` (12:41–12:42).
    - AN_A `v=320` (2 ms) against `v=640` (4 ms): values +0.00 % (0.998–1.003); frame 1.82 → 1.33 s; noise 0.26 → 0.42 %. Files `v640_*`, `v320_*` (12:43).
  - **Profile.** New `m p=1` prints `#PROF ...` after each frame: microseconds per phase from the DWT cycle counter (fw 2.3.1 added it). For 2.3.0 per measurement: two sequences 7.2 ms against 6.1 ms of waits and samples; DFTs 1.5 ms (1.75 µs per sample at 16 MHz); ratio and `sprintf` 235 µs; printing 60 µs (the UART is interrupt-driven and not a limit).
  - **Sequence overhead, about 650 µs per `adi_AFE_RunSequence`, had two causes:**
    - `ADI_DEBUG` builds recompute the clock frequency in every AFE call as a parameter check (about 240 µs per sequence). `gcc/Makefile` now builds `afe.c afe_lib.c dma.c gpio.c system.c` without `ADI_DEBUG`; their device structures are private. `uart.c` keeps it, because `uart.h` declares debug-only types.
    - With the software CRC on, `adi_AFE_SeqCheck` recomputes the sequence CRC bit by bit after every run (about 400 µs for 11 commands). `meas_run` now puts the CRC in the header (`seq_crc8`, checked against afe.c's routine on 2000 random sequences) whenever the settings change, and imaging frames run with the software CRC off. Remaining overhead: 81 µs per sequence.
  - **One sequence per measurement.** The ADC keeps converting and only `AFE_ADC_CFG` switches from TIA to AN_A, so the two blocks are ranges of one DMA buffer: [16 skip][TIA i][8 guard][a][16 skip][AN_A v]. `r ch=b` (and `bench_frames.py raw --ch b`) dumps one such measurement. A dump at i=5 shows the switch reaching the data at sample 181, against 184 planned: the TIA block (16–175) is clean with 5 samples to spare, and the switch transient is over by about sample 191, 17 samples before the AN_A block starts (208). File `bench/raw/merged_i5_20261205_124923.csv`.
  - **DFT folded:** the table repeats every 32 samples, so samples are summed per table position (one add each) and correlated once (64 multiplies). One `sqrtf` per measurement (power ratio), and a hand-written `%8d.%04d,` formatter instead of `sprintf`.
  - **Pipeline:** two raw buffers (RAM1 now 8 of 16 KB). The sequence runs in the SDK's non-blocking mode. While measurement k+1 converts, the CPU reduces and prints measurement k. `meas_finish` polls the DMA and end-of-sequence flags, then stops the sequencer and checks the CRC, as blocking mode did; it gives up after 200 ms.
  - **Frame times (2.3.2, `m p=1`):**

    | Setting | Frame |
    | --- | --- |
    | default (i=160, v=640) | 1.178 s |
    | v=320 | 0.794 s |
    | i=96 v=320 | 0.717 s |
    | i=32 v=32 s=0 a=0 | 0.260 s (limited by the 2.7 KB of text per frame at 115200 baud) |

  - **Interleaved saline check, 2.3.2 against 2.3.0** (default settings, A B B A, 2 × 10 frames): median ratio 0.9977 (10th–90th percentile 0.9959–1.0001); same-image run-to-run change up to 0.27 %; frame 1.813 → 1.187 s. Files `bench/fw2.3.0_20261205_125515.csv`, `_125631`, `bench/fw2.3.2_20261205_125538.csv`, `_125601`; image `bench/hex/fw2.3.2.hex` (CRC 0x0DB62575). Against 2.1.0 the chain gives about −0.4 %, close to the run-to-run limit; a direct 2.1.0 against 2.3.2 run would settle it.
  - Stack: `multiplex_adg732` 272 B (it holds the `#PROF` line), `meas_power` 160 B, `raw_capture` 400 B. Deepest imaging chain about 600 B.
  - **Still to choose:** the default voltage window. 4 ms (1.19 s, 0.26 % noise) or 2 ms (0.79 s, 0.42 % noise). See the noise-tests entry above for options that lower the noise at the same frame time.
- **5 Dec 2026: fw 2.3.0, imaging from raw ADC blocks with an on-chip DFT (step 6). 1.81 s per frame, values unchanged.**
  - The 2.2.1 change (1 ms TIA hardware DFT, which hung the board) was undone in `Source/sequences.h` and `Source/version.h` first.
  - Each measurement: switch the electrodes, wait `s` (500 µs), run a raw TIA block, wait `a` (50 µs), run a raw AN_A block. Both use `seq_raw` (the `r` capture sequence) and `adi_AFE_RunSequence`; the FIFO is empty at each start because SeqStop disables it. The first 16 samples of a block are dropped (ADC filter settling). The rest are correlated with a 32-entry cos/sin table (5 periods of 25 kHz at 160 kSPS) in int64. Value = (|V|/Nv)/(|I|/Ni) × the same RTIA×1.5/INST_AMP_GAIN, in the same fixed32 format, so the output is unchanged for the dashboard.
  - Defaults: TIA 160 samples (1 ms), AN_A 640 samples (4 ms). New line command `m [i=] [v=] [s=] [a=]` changes them until reset and replies `#MEAS i=160 v=640 s=500 a=50 skip=16 fs=160000`; i and v are multiples of 32, from 32 to 2016.
  - Interleaved saline check, 2 rounds × 10 frames, A B B A: 2.3.0 / 2.1.0 median ratio 0.9985 (10th–90th percentile 0.9947–1.0032); same-image run-to-run change up to 0.53 %. Frame time 5.351 → 1.813 s (2.95x). Frame-to-frame noise 0.25 % against 0.10–0.13 % for 2.1.0, as expected from a 4 ms AN_A window instead of 12.85 ms. Files: `bench/fw2.1.0_20261205_123411.csv`, `bench/fw2.3.0_20261205_123445.csv`, `_123516`, `bench/fw2.1.0_20261205_123630.csv`; image `bench/hex/fw2.3.0.hex` (CRC 0x8986B6A3).
  - Frame time against the `m` settings (16 el): i=160 v=640 1.78–1.83 s; i=160 v=320 1.33 s; i=32 v=32 s=500 a=50 0.66 s; i=32 v=32 s=0 a=0 0.56 s. Each AN_A sample costs about 8 µs of frame time per measurement (6.25 µs ADC + the CPU DFT at 16 MHz).
  - Stack: `multiplex_adg732` 80 B (was 776), `meas_block` 40 B.
  - Not checked yet: noise and values at shorter AN_A windows (v=320, 2 ms); whether `s` can drop below 500 µs.
- **5 Dec 2026: board recovered from the 2.2.1 hang; it runs 2.1.0 again.** `v` replies `fw=2.1.0 mode=d` and frames stream.
  - USB-only power can't reach the bootloader. Unplugging USB powers down both the processor and the USB-serial chip, and on replug the 0.5 s bootloader window closes before Windows brings COM3 back. Toggling DTR/RTS does not reset the chip either.
  - The serial route needs the battery connected and USB left plugged in, with the board power-cycled from its own switch. The catcher must not keep TX high the whole time, or the USB-serial chip may back-power the chip through its RX pin.
  - What worked: battery on, USB unplugged, J-Link. `make flash-full` was not used, because it rebuilds the app from the working tree (2.2.1). Instead, `spectra_flash.py merge build/spectra_bl.hex ../bench/hex/fw2.1.0.hex -o full.hex -b full.bin`, then J-Link `loadfile full.hex`, `verifybin full.bin 0x0`. The image covers 0x0000-0xF3FC. Verify passed.
  - The J-Link probe needs its own USB cable to the PC; Commander's "Cannot connect to the probe" means the PC doesn't see it.
  - Why 2.2.1 (1 ms TIA hardware DFT) hangs is still unknown. The step 6 route (raw ADC plus on-chip DFT) avoids it.
- **5 Dec 2026: review of the contributor's modified firmware (2022–23) and board, kept outside this repo.** The board was power-cycled with 2.2.1 on it and is still silent, so 2.2.1 really hangs (not a power loss). Recovery is still pending.
  - **Hardware differs from V3:** a balanced constant-current source (not the AFE voltage drive), ±2.5 V mux supplies "to get the AC signals through", larger input coupling caps, and output coupling caps moved after the muxes.
  - **No current measurement at all.** The constant-current sequence measures only AN_A, and the magnitude is computed from V alone. That relies on the current being constant. **On V3 the current changes by up to 25 % with the voltage pair (entry below), so V3 needs a current reading for every measurement.**
  - **The speed came from raw ADC + a short software DFT**, not from the hardware DFT, whose 13 ms windows it kept. Per measurement:
    - set the mux pins (178 µs as measured there);
    - one sequence: FIFO to raw ADC, DAC update at ACLK/50, waveform phase offset (`AFE_WG_PHASE`), WAVEGEN on, wait 20 periods, ADC on for 88 samples;
    - discard the first 14 samples and run a 64-point fixed-point FFT on the CPU (≈0.56 ms).
    - Excitation is 20 kHz, so 160 kSPS is 8 samples per period and 64 samples (0.4 ms) is exactly 8 periods. It reported about 2.2 ms per measurement and about 1 image per second.
  - It reported a **signed** magnitude (the real part, with the waveform phase set so the signal lies on the real axis), because EIDORS needed the sign of the transimpedance.
  - Its own comparison sheet puts the software result within about 2–5 % of the hardware DFT. It noted "weird timing issues" with the software path at one point, and removing an offset from the sequence.
  - **What applies to V3:**
    1. Short windows of whole periods work well enough for imaging (it used 0.4 ms). Our raw data puts V3 voltage noise at 1.28 % for 1 ms and 0.92 % for 2 ms.
    2. Raw ADC capture with an on-chip single-bin DFT (Goertzel, or a dot product with a 32-entry sine/cosine table at 25 kHz = 5 periods) avoids the hardware DFT entirely. Our raw capture path already works reliably, while the 1 ms hardware-DFT build (2.2.1) hangs.
    3. V3 must capture the current too: per measurement, the TIA then AN_A in one sequence (switching `AFE_ADC_CFG` between them), each a few hundred µs to 2 ms, after a ≈0.5 ms settle. Estimate: about 4–5 ms per measurement, about 0.9 s per 16-electrode frame.
    4. Discarding the first samples after `ADC_CONV_EN` (14 there) is worth checking on our raw captures.
  - **Hardware:** see the hardware notes.
- **5 Dec 2026: step 5 (TIA once per drive pair) tried and dropped; 1 ms TIA window tried, board went silent.**
  - Settling after a voltage-pair-only switch (raw, w=0, measurements 190/185/181 after 191): the first 0.4 ms is 10–39 % off; after that AN_A is steady within block noise (≤1 %).
  - **fw 2.2.0** (`bench/hex/fw2.2.0-tiacache.hex`, not committed): new `seq_afe_fast_meas_vonly` (1 ms settle + AN_A DFT). The TIA result was reused while the drive pair stayed the same. Frame **3.10 s**. Interleaved against 2.1.0 (`bench/fw2.*-ilv_20261205_113*`): position 0 of each block matches (1.005), but positions 1–11 are off by −38 % to +43 %, with a different pattern in each block.
  - **Cause: on V3, the drive current depends on which voltage pair is connected.** Raw TIA captures, all with drive pair (30,14): 2390 (V 2,0), 2444 (6,4), 2670 (10,8), 2860 (12,10), 2985 (20,18), 2586 (26,24), 2504 (28,26) codes. The 2.2.0 errors match those ratios exactly (e.g. 185: 2860/2390 = 1.197, frame 1.203). Part of the drive current returns through the voltage path, so 4-wire isolation is incomplete (hardware notes).
  - So the TIA must be measured for every measurement. It settles within 0.5–0.7 % in the first 0.2 ms after either kind of switch (raw, measurements 185 and 0), and its noise is 0.04 % even over 1 ms.
  - **fw 2.2.1** (`bench/hex/fw2.2.1.hex`): 2.1.0 with the TIA DFT window changed from 13 ms to 1 ms (`0x00003E80`, 25 periods). Flashing reported success, but the board then sent nothing: no frames, no reply to `v`. `spectra_flash.py` got no answer from the app (`u`) or the bootloader. Either the app hangs (perhaps in the first `adi_AFE_RunSequence`), or the board lost power at the same moment. Not yet diagnosed.
  - Recovery (V3): see the 5 Dec recovery entry above. With no battery, the serial route can't work; use the J-Link.
- **5 Dec 2026: first use of raw capture for timing (steps 4 and 6, measurement 5, saline).**
  - Added `tools/raw_plot.py`. It turns raw CSVs into one HTML page with no dependencies: waveform, 25 kHz amplitude in 5-period blocks (settling), spectrum, and a table that simulates shorter DFT windows on the same data. Page: `bench/raw/raw_plot_i5.html`.
  - Captures: `settle_i5_v`/`settle_i5_i` (w=0, right after the switch from measurement 191, so the drive pair changes too) and 6 × `win_i5_v` (w=1000 µs), all n=2048 (12.8 ms).
  - **Settling after a drive-pair change:** the TIA (current) is within 1 % by 200 µs. AN_A (voltage) reads 6 % high in the first 0.8 ms block (503 vs 476 codes) and is within block noise (about 0.5 %) from 0.8 ms on. The DC level drifts slowly (−670 → −640 codes over 12 ms), which doesn't affect the 25 kHz DFT. Settling after a voltage-pair-only switch (inside a drive block) is not measured yet: a capture always follows the end of a frame.
  - **Simulated DFT windows** (AN_A, spread of the 25 kHz amplitude across windows): 12.8 ms 0.33 %, 6.4 ms 0.51 %, 3.2 ms 0.71 %, 2.0 ms 0.92 %, 1.0 ms 1.28 %. TIA: 0.03–0.04 % at every length. The mean amplitude is the same at every length (475.4–475.7), so with whole-period windows the 61 kHz tone causes no bias. The spread grows as 1/√(window length), i.e. white noise: shorter windows trade noise for speed at a fixed rate, and averaging frames gets it back. The voltage side dominates the noise, so the current can be measured with a short window (or once per drive pair, step 5) at almost no cost.
  - Caveat: I haven't checked whether the hardware DFT sees exactly these codes or a filtered version of them, so its absolute noise may differ. Confirm the chosen window with `interleave` and real frames.
- **5 Dec 2026: step 2 firmware (fw 2.1.0): line parser and `r` raw capture.**
  - **Commands are now lines**: a letter, optional arguments, `\n`. The UART RX ring is 64 bytes, and `cmd_poll()` assembles lines without blocking. `BufFlush` (which discarded received bytes) is replaced by `uart_tx_wait()`, so a command sent mid-frame runs when the frame ends. Lines over 31 characters are dropped. The 2-byte letter commands work as before. Tools must still check `fw >= 2.1.0` before sending longer commands, because older firmware hangs on them.
  - **`r [i=<index>] [ch=v|i] [n=1..2048] [w=<us>]`** (modes c, d and e) sets the electrodes for measurement `i` and captures `n` raw ADC samples at 160 kSPS into RAM1, starting `w` µs after the switch. It prints `#RAW fw=.. mode=.. i=.. el=A+,A-,V+,V- ch=AN_A|TIA fs=160000 f=25000 n=.. w=.. gain=1.494` (or `rtia=` for TIA), then `#RAWDATA <codes − 0x8000>`. Errors print `#ERR raw ...`. The data FIFO is switched to ADC with DMA sizes (1024, 1024) and restored afterwards. The mux code is now `set_electrodes()`, shared with imaging.
  - Stack: `raw_capture` 376 B (called from the main loop); `multiplex_adg732` 776 B. RAM1 4 KB used.
  - `tools/bench_frames.py raw --i --ch --n --w` captures, saves `bench/raw/*.csv` and prints amplitude, phase, settling and clipping.
  - Checks: the TIA capture is a pure 25.000 kHz tone (2292 codes, 98.4 % of the power), so fs = 160 kSPS and the excitation frequency are right. No samples are lost at the 1024-sample DMA hand-over (the phase is constant across it). Error, long-line and mode-switch commands all behave.
  - Interleaved 2.0.1 vs 2.1.0 (`bench/fw2.*-ilv_20261205_1041*–1045*`): values +0.09 % (run-to-run change 0.69 %), frame time 5.35 s for both. The refactor changes nothing.
  - **Finding: AN_A (voltage) carries a ~61 kHz tone (60.8–60.9 kHz, drifting) that the TIA does not.** i=0 (el 0,16,4,2): 228 codes at 61 kHz vs 25 codes at 25 kHz. i=5 (el 0,16,14,12): 199 vs 469 codes. It is not a 25 kHz harmonic (the 4th harmonic aliases to exactly 60.0 kHz). It is either an oscillation or pickup in the in-amp/AN_A path, or a higher frequency (99.2, 220.8, 259.2 kHz, ...) aliasing in. The 12.85 ms DFT rejects it by about 3500x (≈0.03 % of a 469-code signal), but leakage grows as the window shortens in step 6, so check this before choosing a window.
  - Next: change `FREQ` (e.g. 20 and 30 kHz) and capture again. If the ~61 kHz tone stays put, it is independent of the excitation; if it moves, it is excitation-related. Then the dashboard Raw panel (OpenEIT repo).
- **5 Dec 2026: step 1 validated with an interleaved run on the saline phantom.**
  - Added `interleave` and `ratios` to `tools/bench_frames.py`. Built `bench/hex/fw2.0.0.hex` (clean, CRC `0x71808A44`) and `bench/hex/fw2.0.1.hex` (CRC `0x058F0575`).
  - Ran `interleave fw2.0.0-ilv=... fw2.0.1-ilv=... --rounds 2 --frames 10`, order 2.0.0, 2.0.1, 2.0.1, 2.0.0. Recordings are `bench/fw2.0.*-ilv_20261205_1024*–1029*.csv`. Value ratios against run 1: 1.000, 1.005, 1.003, 1.006.
  - **2.0.1 / 2.0.0 pooled: 1.0012** (10th–90th percentile 0.997–1.007). The same image varied by up to 0.61 % between runs, so the difference is not significant. Noise is 0.14–0.17 % in both.
  - **Conclusion: step 1 doesn't change the values.** The ×1.20 and then the 5 % gap in the two entries below were the phantom settling between runs. The start-up transient hypothesis is not supported. The phantom had calmed by 10:24: run-to-run change fell from about 12 % to 0.6 %, and noise from about 0.28 % to 0.15 %.
  - The board is on 2.0.1. Next: step 2 (line parser, `r` raw capture, dashboard Raw panel).
- **5 Dec 2026: step 1, diagnostic builds on the saline phantom.** These test the start-up transient hypothesis from the entry below. All builds were temporary; the board is back on 2.0.1 (same CRC, `0x058F0575`).
  - diag A (`2.0.2-diagA`) is 2.0.0 with the 200 µs wait before the TIA DFT raised to 13 ms (frame 10.2 s). diag B (`2.0.2-diagB`) is 2.0.1 with the same change (frame 7.78 s).
  - Each recording's channel-mean ratio against the first 2.0.1 run (median, 10th–90th percentile):

    | Time | Recording | Ratio |
    | --- | --- | --- |
    | 10:00 | `fw2.0.1-load_20261205_100023` | 1.000 |
    | 10:03 | `fw2.0.0-load_20261205_100328` | 0.835 (0.82–0.85) |
    | 10:09 | `diagA-load_20261205_100945` | 0.863 (0.84–0.88) |
    | 10:12 | `diagB-load_20261205_101246` | 0.878 (0.85–0.90) |
    | 10:14 | `fw2.0.1-load_20261205_101454` | 0.878 (0.84–0.91) |

  - **The same 2.0.1 firmware read 12 % lower at 10:14 than at 10:00.** Most of the ×1.20 in the entry below was a change between runs, not the firmware. Within each run the drift is small (about 0.15 %), so the values change in steps between runs. Every run after the first came straight after a reflash (a reboot, so the AFE calibration was re-run). The first run did not. Both slow saline settling (the water was moving) and boot-to-boot calibration differences could cause these steps; neither is checked yet.
  - Against the later 2.0.1 run, 2.0.0 reads about 5 % lower (0.835 / 0.878). diag A recovers about 3 % of that, which fits a small start-up transient in 2.0.0's TIA reading. That is about the size of the run-to-run steps, though, so it is not conclusive.
  - diag B matches 2.0.1 (0.878 vs 0.878): in 2.0.1, a longer wait before the TIA DFT changes nothing, so its current reading is already settled.
  - Noise is unchanged throughout (0.22–0.30 %).
  - Next: compare versions with interleaved runs (A B A B, with the water still, and without reflashing between same-version runs where possible). Better still, use the resistor-network load. Add an interleaved or repeat mode to `bench_frames.py` if that would help. Until then, treat 2.0.1 as about as accurate as 2.0.0, maybe slightly better.
- **5 Dec 2026: step 1, saline phantom comparison** (`bench/fw2.0.0-load_20261205_100328.csv`, `bench/fw2.0.1-load_20261205_100023.csv`; 2.0.1 recorded first; the water was moving slightly).
  - Frame time: 7.78 s → 5.36 s (1.45x). Median noise: 0.281 % → 0.297 %, essentially unchanged.
  - Every channel mean moved: the 2.0.1/2.0.0 ratio has median 1.197 (10th–90th percentile 1.18–1.22; range 1.07–1.36).
  - The shift is a uniform gain. It is the same at all 12 positions within a drive-pair block, in all 16 blocks, and at every signal level (quartile medians 1.197–1.201). A settling problem after the mux switch would vary with position, so this is not one.
  - Water movement is small by comparison. Within each recording, the 2nd-half vs 1st-half drift is about −0.15 % (median); the worst channel moves 9–11 %.
  - The printed value is |V(AN_A)| / |I(TIA)| × RTIA×gain (`Spectra.c` `multiplex_adg732`), so the V/I ratio changed for every measurement.
  - Leading hypothesis: **2.0.0 was biased low**. 2.0.0 restarted WAVEGEN for every measurement and began the TIA DFT only 200 µs later, while the DC-blocking caps and the electrode interface were still charging. That start-up transient inflates |I|. Its AN_A DFT ran 13 ms after the restart, once things had settled. 2.0.1 measures both with the excitation already steady.
  - Next: test the hypothesis with a diagnostic build, 2.0.1 plus a 13 ms wait before the TIA DFT. If its values match 2.0.1, 2.0.1 is settled and 2.0.0 was biased. If they match 2.0.0, the cause lies elsewhere. The known-load resistor network would answer this outright.
- **5 Dec 2026: step 1, open-circuit comparison** (`compare fw2.0.0 fw2.0.1`, FPC unplugged).
  - The speed-up is 1.45x.
  - Median noise went from 2.1 % to 3.1 %.
  - 63 of 192 channel means moved by more than 3 standard errors (median −0.6 %; the largest, +299 %, is a near-zero channel).
  - The result is inconclusive with open electrodes. The cause is either different stray pickup now that the excitation is always on (harmless), or the voltage DFT starting before the signal settles after the electrode mux switches.
  - Next: repeat both recordings on the saline phantom (labels `fw2.0.1-load` and `fw2.0.0-load`). If many channels shift, restore a 1–2 ms settle before the AN_A DFT.
- **5 Dec 2026: step 1 measured.** Recordings `bench/fw2.0.0_20261205_094427.csv` and `bench/fw2.0.1_20261205_094750.csv`, both with the FPC unplugged. Frame time went from 7.78 s to 5.36 s, both steady to ±0.03 s.
- **5 Dec 2026: step 1 coded (fw 2.0.1).**
  - In `Source/sequences.h`, `seq_afe_fast_meas_4wire` now leaves WAVEGEN on at the end of the TIA DFT and at the end of the sequence (`0x80024EF0` instead of `0x80020EF0`).
  - The 13 ms wait before the AN_A DFT is now 200 µs (`0x00000C80`).
  - The command count is unchanged at 17. Modes a, c, d and e use this sequence; the bipolar and BIS sequences are untouched.
  - Added `tools/bench_frames.py`. None of this is committed to git yet.
