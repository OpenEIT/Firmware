# Spectra firmware acquisition speed-up: running log

**Goal:** faster imaging frames on the ADuCM350 Spectra with firmware changes alone. Today a 16-electrode frame takes 7.78 s (fw 2.0.0, measured); the target is about 0.7 s. Reconstruction in the dashboard takes milliseconds, so acquisition is the bottleneck.
**Plan and background:** the private Claude Doc "Spectra: faster EIT acquisition and raw signal capture" (Jean has the link), summarised below.
**Bench tool:** `tools/bench_frames.py`. Run it from the repo root with the dashboard closed and the board in mode d.
- `record --label <fw> --frames 20` writes `bench/<label>_<date>.csv`.
- `compare <label> <label>` (newest CSV for each label) reports the speed-up, the noise change, and how many channels' means moved by more than 3 standard errors.
- **For value checks, use `interleave`**, not two `record` runs. Saline values step by up to 12 % between runs while the phantom settles. `interleave old=bench/hex/old.hex new=bench/hex/new.hex --rounds 2 --frames 10` flashes the two images in A B B A order and records after each flash. It reports the pooled value ratio against the same-image run-to-run change. Keep built images in `bench/hex/` (`fw2.0.0.hex` and `fw2.0.1.hex` are there).
- `ratios <file> <file> ...` prints each recording's value ratio against the first.

**Load:** value checks need a fixed load: the phantom flex array in saline, or the breakout adapter with a resistor ring. Open-circuit (FPC unplugged) recordings are good for timing only.

## Where we stand

| Step | Firmware | Status | Frame time (16 el) | Result |
| --- | --- | --- | --- | --- |
| 0. Baseline | 2.0.0 | Timing recorded 5 Dec 2026 (FPC unplugged) | **7.78 s** (est. 7.6) | 40.5 ms per measurement |
| 1. Remove the 13 ms dead wait; keep WAVEGEN on | 2.0.1 | **Done.** On the board. Interleaved saline check: values match 2.0.0 (+0.12 %, within the 0.6 % run-to-run change) | **5.36 s** (est. 5.1) | 1.45x faster, 27.9 ms per measurement. Noise unchanged |
| 2. Line parser + `r` raw capture + dashboard Raw panel | 2.1.0 | Firmware and `bench_frames.py raw` done and on the board; imaging unchanged (+0.09 %). Dashboard Raw panel not started | 5.35 s | AN_A shows a ~61 kHz tone besides 25 kHz (see log) |
| 3. Check mux clipping on V3 (P1–P4 removed, saline, scope) | | Not started | | |
| 4. Measure settling after a mux switch (raw capture) | | Not started | | |
| 5. TIA once per drive pair | | Not started | est. 2.8 s | |
| 6. DFT window sweep (12.85, 6.4, 3.2, 2.0, 1.0 ms) | | Not started | est. 0.7 s at 2 ms | |
| 7. UART TX buffer 1 KB + direct mux pin writes | | Not started | | |
| 8. In-amp gain (RG) from raw captures | hardware | Not started | | |

Per-measurement overhead beyond the sequencer waits is about 1.5 ms (sequence start-up, mux GPIO, printing). Step 7 targets it.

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

- [ ] **Known-load phantom PCB.** Plugs into the 32-way FPC like an electrode array and carries a fixed resistor network, for example a ring of 32 equal resistors plus a switchable "target" resistor. It gives repeatable values for before/after checks and known answers for the reconstruction. A candidate for the V4 order; it could share the breakout adapter's footprint. It would also settle the step 1 question of which firmware reads the true value.
- [ ] Confirm the V3 mux clipping question (step 3) before ordering V4.

## Hardware note for V4 (not ordered yet as of 5 Dec 2026)

V3, and V4 as drawn, run the ADG732 muxes from a single 3.3 V supply (VDD = VCC_ANA, VSS = GND). With P1–P4 removed, the mux side of the 47 nF DC-blocking caps has no DC reference, so AC swings below 0 V may clip. A modified board seen elsewhere used ±2.5 V mux supplies for this reason. It also used per-electrode DC-blocking caps, a balanced current source (LT1994) and a higher-gain in-amp option. Confirm on V3 (step 3) before ordering V4; if confirmed, change the V4 mux supply first.

## Log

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
  - Leading hypothesis: **2.0.0 was biased low**. 2.0.0 restarted WAVEGEN for every measurement and began the TIA DFT only 200 µs later, while the 47 nF DC-blocking caps and the electrode interface were still charging. That start-up transient inflates |I|. Its AN_A DFT ran 13 ms after the restart, once things had settled. 2.0.1 measures both with the excitation already steady.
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
