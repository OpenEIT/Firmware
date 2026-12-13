/**********************************

Author: Jean Rintoul , Mindseye Biomedical LLC Copyright 2018

This software is modified from an original Analog Devices example,
It's original copyright notice is included below.

All code additions to this project are under a
Creative Commons Non-Commercial License((CC BY-NC-SA 4.0)).

If you are a person who wants to experiment/hack or publish etc, please go ahead and do it!
We'd love an acknowledgement.

If you are planning a commercial enterprise and are making a derivative work,
please get in contact with Mindseye Biomedical LLC (jean@mindseyebiomedical.com).
We'd love a payment for use of the OpenEIT suite of work which would in turn help
us afford the time to maintain this project and make new projects, while giving
your company commerical use license.

Please support Open Source Hardware! Imagine a world where we shared knowledge,
to enable each other to reach greater heights.

All contributions are much appreciated! Donations, Code Contributions are all welcome.


Copyright (c) 2014 Analog Devices, Inc. All Rights Reserved.

This software is proprietary to Analog Devices, Inc. and its licensors.  By using
this software you agree to the terms of the associated Analog Devices Software
License Agreement.

*********************************************************************************/

#ifdef _MISRA_RULES
#pragma diag(push)
#pragma diag(suppress:misra_rules_all:"suppress all MISRA rules for test")
#endif /* _MISRA_RULES */

#include <stdio.h>
#include <stddef.h>  // for 'NULL'
#include <stdio.h>   // for scanf
#include <string.h>  // for strncmp
#include <stdlib.h>  // for strtoul
#include <math.h>    // for sqrtf
#include <stdint.h>

#include "arm_math.h"
#include "test_common.h"
#include "afe.h"
#include "afe_lib.h"
#include "uart.h"
#include "sequences.h"
#include "lookup.h"
#include "gpio.h"
#include "modes.h"
#include "version.h"
#ifdef SPECTRA_BL_SUPPORT     /* set by gcc/Makefile; IAR builds leave it out */
#include "bl_entry.h"         /* 'u': hand over to the Spectra UART bootloader */
#endif

#include <ADuCM350_device.h>

#if defined ( __ICCARM__ )  // IAR compiler...
/* Apply ADI MISRA Suppressions */
#define ASSERT_ADI_MISRA_SUPPRESSIONS
#include "misra.h"
#endif

/* Macro to enable the returning of AFE data using the UART */
/*      1 = return AFE data on UART                         */
/*      0 = return AFE data on SW (Std Output)              */
#define USE_UART_FOR_DATA           (1)
/* Helper macro for printing strings to UART or Std. Output */
#define PRINT(s)                    test_print(s)

/* Size of Tx and Rx buffers. RX is the UART driver's ring buffer; commands are */
/* assembled from it into cmd_line by cmd_poll(), one line at a time.           */
#define RX_BUFFER_SIZE     64
/* fw 2.14.0: 2048 (was 100), so a whole 16-electrode frame (about 1.3 KB)   */
/* fits and goes out by interrupt while the next frame measures.             */
#define TX_BUFFER_SIZE     2048
#define TX_CHUNK           90     /* print_long's piece size (at most TX_BUFFER_SIZE) */
/* Imaging frame text is collected here and sent in bursts (fw 2.14.0).      */
#define FRAME_TXT_MAX      1536
#define CMD_LINE_MAX       80

/* Rx and Tx buffers */
static uint8_t RxBuffer[RX_BUFFER_SIZE];
static uint8_t TxBuffer[TX_BUFFER_SIZE] __attribute__((section(".volatile_ram"), aligned(4)));

/* Imaging frame text (fw 2.14.0). Printed value by value while measuring,   */
/* the output never paused, and a USB serial driver that passes data on when  */
/* the line goes quiet (the FTDI latency timer, 16 ms) held it until a 4 KB   */
/* block filled: three 16-electrode frames at a time. Collected here and sent */
/* at the frame's end (or when full: 32 electrodes), the line is quiet        */
/* between bursts and each frame reaches the PC as soon as it is sent.        */
static char     frame_txt[FRAME_TXT_MAX] __attribute__((section(".volatile_ram"), aligned(4)));
static uint16_t frame_len;

/* Command line assembled from the RX ring: letter, optional arguments, '\n' */
static char     cmd_line[CMD_LINE_MAX];
static uint8_t  cmd_len;
static _Bool    cmd_overflow;

/* Raw ADC capture ('r' command): up to two 1024-sample DMA cycles, in RAM1 */
#define RAW_MAX_SAMPLES    2048
#define RAW_FS             160000   /* ADC conversion rate, samples/s           */
#define RAW_CLKS_PER_SMP   (16000000 / RAW_FS)
static uint16_t raw_buf[RAW_MAX_SAMPLES] __attribute__((section(".volatile_ram"), aligned(4)));
/* Imaging (fw 2.3.2): the next measurement converts into one buffer while */
/* the CPU reduces the last one from the other                             */
static uint16_t raw_buf2[RAW_MAX_SAMPLES] __attribute__((section(".volatile_ram"), aligned(4)));

/* Imaging measurement (fw 2.3.0+): per electrode setting, raw ADC samples of */
/* the drive current (TIA) then the voltage pair (AN_A), each reduced to its  */
/* amplitude at the imaging frequency ('m f=', 25 kHz by default) by a      */
/* single-bin DFT on the CPU. The hardware DFT is no                          */
/* longer used for imaging. Block lengths and waits are set with 'm'.         */
/* fw 2.3.2: one sequence per measurement. The ADC converts without a break   */
/* and only its input (AFE_ADC_CFG) switches from TIA to AN_A, so the two     */
/* blocks are sample ranges of one DMA buffer (see meas_run):                 */
/*   [k][TIA: ni][g][a][j][AN_A: nv], then e spare samples                   */
#define MEAS_PERIOD        32       /* samples per DFT table period: 5 cycles   */
                                    /* of 25 kHz at 160 kSPS                    */
#define MEAS_N_MAX         RAW_MAX_SAMPLES
/* Dead samples around the blocks, set with 'm k= g= j= e=' (fw 2.5.0).      */
/* Defaults from fw 2.5.1 (2.5.0: 16, 8, 16, 32). With w=2 the Hann taper     */
/* makes the block edges almost weightless: on raw captures, windows moved    */
/* right up to each edge changed values by at most 0.04 %. e below 4 fails:   */
/* the DMA needs a few conversions past its count.                            */
static uint32_t meas_k     = 8;     /* dropped after ADC_CONV starts (filter)    */
static uint32_t meas_g     = 4;     /* converted on TIA after its block, before  */
                                    /* the switch, which lands ~3 samples early  */
static uint32_t meas_j     = 8;     /* dropped after the TIA -> AN_A switch      */
static uint32_t meas_e     = 8;     /* spare conversions after the AN_A block so */
                                    /* the DMA count is surely reached           */
/* Defaults (fw 2.13.0): 0.164 s per 16-electrode frame, 0.32 % frame-to-   */
/* frame noise on the saline phantom, with the drive at 800 mV (x below).    */
/* fw 2.3.0-2.4.0 used i=160 v=640 s=500 w=0; fw 2.4.1-2.5.0 s=150 a=50;     */
/* fw 2.5.1-2.6.0 v=416 at 599 mV (0.64 s, 0.16 %); fw 2.6.1-2.7.0 v=288     */
/* (0.49 s, 0.13 %); fw 2.7.1-2.12.0 i=64 v=192 (0.36 s, 0.18 %).            */
static uint32_t meas_ni    = 32;    /* TIA samples: 0.2 ms, 5 periods            */
static uint32_t meas_nv    = 64;    /* AN_A samples: 0.4 ms, 10 periods          */
static uint32_t meas_s_us  = 0;     /* electrode switch to the ADC start, us     */
static uint32_t meas_a_us  = 0;     /* extra AN_A settling after the switch, us  */
/* Drive amplitude, mV peak, set with 'm x=' (fw 2.6.0). Written to the       */
/* waveform generator at the start of each imaging frame. 800 mV is the DAC's */
/* full scale (code 2047) with the attenuator off, as imaging runs. The drive */
/* current scales with it.                                                    */
#define MEAS_X_MAX_MV      800
static uint32_t meas_x_mv  = MEAS_X_MAX_MV;   /* 800 mV from fw 2.6.1 (was VPEAK, 599) */
static inline uint32_t meas_x_code(uint32_t mv) {
    uint32_t c = (uint32_t)((float)mv / DAC_LSB_SIZE + 0.5f);
    return (c > BITM_AFE_AFE_WG_AMPLITUDE_SINE_AMPLITUDE) ? BITM_AFE_AFE_WG_AMPLITUDE_SINE_AMPLITUDE : c;
}

/* Frame profile ('m p=1'): CPU cycles (16 MHz) per phase, summed over a frame */
/* and printed after it as one '#PROF' line. Uses the DWT cycle counter.       */
enum { PROF_PINS, PROF_MUX, PROF_SEQ, PROF_DFT_I, PROF_DFT_V, PROF_CALC, PROF_PRINT, PROF_N };
static _Bool    meas_prof;
static _Bool    meas_quiet;     /* 'm q=1': frames print no values, for timing tests (fw 2.6.0) */

/* DFT window for imaging, 'm w=' (fw 2.4.0):                                  */
/*   0  rectangular, folded DFT (fw 2.3.2)                                     */
/*   1  periodic Hann: suppresses the ~61 kHz tone on AN_A (see the log)       */
/*   2  Hann after removing each block's straight-line baseline (the TIA DC    */
/*      offset decays for about 3 ms after a switch)                           */
static uint32_t meas_win   = 2;
/* Window times the DFT tables (fw 2.7.0): per sample k a pair {w*cos, w*sin}, */
/* rounded to 16 bits (Hann w as a fraction, cos/sin as the Q15 tables). The  */
/* TIA block's pairs start at [0], the AN_A block's at [2*ni].                */
static int16_t  meas_wcs[2 * RAW_MAX_SAMPLES] __attribute__((aligned(4)));   /* 8 KB, RAM0 */
static uint32_t meas_wtab_ni, meas_wtab_nv;           /* lengths the table holds */
/* Per window, from the rounded table: the baseline correction factors for    */
/* the real and imaginary parts, and 1 / (sum of w)^2 (see meas_window_one)   */
typedef struct { float pc, ps, qc, qs, inv_w2; } meas_wconst_t;
static meas_wconst_t meas_wc_i, meas_wc_v;
static uint32_t prof_cyc[PROF_N];
static uint32_t prof_t;
static inline void prof_mark(uint32_t phase) {
    uint32_t t = DWT->CYCCNT;
    prof_cyc[phase] += t - prof_t;
    prof_t = t;
}

#if (FREQ != 25000) || (RAW_FS != 160000)
#error "the imaging defaults assume 25 kHz excitation sampled at 160 kSPS"
#endif
/* Imaging frequency, 'm f=' (fw 2.10.0; 25 kHz, FREQ, before). It must be a  */
/* multiple of RAW_FS / MEAS_PERIOD = 5 kHz, so the DFT table still repeats   */
/* every MEAS_PERIOD samples (f / 5 kHz cycles per 32 samples) and the folded */
/* DFT and the i and v rules (multiples of 32) stay as they are.               */
#define MEAS_F_STEP        (RAW_FS / MEAS_PERIOD)
#define MEAS_F_MIN         5000
#define MEAS_F_MAX         35000
static uint32_t meas_f_hz = FREQ;
/* cos and -sin of 2*pi*c*k/32, c = meas_f_hz / MEAS_F_STEP, Q15. Built by     */
/* meas_table_build; at 25 kHz (c = 5) they are exactly the fixed tables of   */
/* fw 2.3.0-2.9.2.                                                             */
static int16_t  meas_cos[MEAS_PERIOD];
static int16_t  meas_sin[MEAS_PERIOD];
static uint32_t meas_tab_f;         /* frequency the tables hold, 0 = not built */

/* Time series and spectroscopy (fw 2.9.0): the imaging method on one fixed */
/* electrode setting, measurement 0 of the TS_EL_N-electrode table, so the  */
/* muxes are in a known state. Time series prints ts_rate_hz lines a second, */
/* each the mean of the measurements in its period. Spectroscopy takes      */
/* BIS_N samples of each input per frequency (12.5 ms, as the hardware DFT  */
/* took 13 ms) after dropping BIS_K.                                         */
#define TS_EL_N            16
/* Time series lines a second, set with 'm t=' (fw 2.15.0; 25, fixed, from   */
/* 2.9.0). 100 a second follows a heartbeat's shape; each line then averages */
/* about 11 measurements at the default i=32 v=64 instead of about 47.       */
#define TS_RATE_DEFAULT    100
#define TS_RATE_MIN        1
#define TS_RATE_MAX        500
static uint32_t ts_rate_hz = TS_RATE_DEFAULT;
#define BIS_N              2000
#define BIS_K              16
#if (BIS_N + BIS_K > RAW_MAX_SAMPLES) || (BIS_N > RAW_MAX_SAMPLES)
#error "spectroscopy blocks must fit raw_buf and meas_wcs"
#endif
static meas_wconst_t bis_wc;        /* window constants of the spectroscopy table */
/* fw 2.12.0: the current input's response at each spectroscopy frequency,  */
/* as its amplitude in codes for the calibration current through RCAL       */
/* (cal_run). Values are corrected to the response at the first (lowest)    */
/* frequency, where it is flat. Measured for every frequency on the first   */
/* sweep, then one frequency per sweep in turn, so the table is renewed     */
/* every MULTIFREQUENCY_ARRAY_SIZE sweeps at little cost.                   */
static float    bis_cal[MULTIFREQUENCY_ARRAY_SIZE];
static uint32_t bis_cal_next;
static uint32_t raw_f_hz = FREQ;    /* drive frequency in mode h, from 'r f=' or 'm f=' */

/* Drive current in amperes (fw 2.11.0). The TIA reading is in ADC codes; to  */
/* turn it into amperes the firmware drives a small known voltage through    */
/* the on-board calibration resistor (RCAL) and reads the TIA the same way:  */
/*   I = (TIA amplitude / TIA amplitude through RCAL) * V_cal / RCAL         */
/* so neither RTIA nor the ADC's volts per code is needed, only RCAL and the */
/* generator's voltage, which its own loop holds across RCAL. CAL_X_CODE is  */
/* small because RTIA (33 kOhm) is large: 9.38 mV / 1 kOhm = 9.4 uA, about   */
/* 0.31 V at the TIA output. The result depends on the frequency (the TIA's  */
/* gain falls with it), so it is kept with the frequency it was made at and  */
/* made again when that changes.                                             */
#define CAL_X_CODE         24
#define CAL_W_US           2000     /* switch to RCAL to the first sample        */
#define CAL_PEAK_MAX       30000    /* TIA samples beyond this: saturated        */
static uint32_t      cal_f_hz;      /* frequency of the last calibration, 0 none */
static float         cal_tia;       /* TIA amplitude through RCAL, codes         */
static int32_t       cal_peak;      /* largest |sample| of that capture          */
static meas_wconst_t cal_wc;        /* window constants for cal and ch=i         */

/* UART Handle */
ADI_UART_HANDLE      hUartDevice;
ADI_AFE_DEV_HANDLE   hDevice;

/* Custom fixed-point type used for final results,              */
/* to keep track of the decimal point position.                 */
/* Signed number with 28 integer bits and 4 fractional bits.    */
typedef union {
    int32_t     full;
    struct {
        uint8_t fpart:4;
        int32_t ipart:28;
    } parts;
} fixed32_t;


/* Function prototypes */
q15_t                   arctan                  (q15_t imag, q15_t real);
fixed32_t calculate_magnitude(q31_t magnitude_1, q31_t magnitude_2, uint32_t res);
fixed32_t               calculate_phase         (q15_t phase_rcal, q15_t phase_z);
void                    convert_dft_results     (int16_t *dft_results, q15_t *dft_results_q15, q31_t *dft_results_q31);
void                    sprintf_fixed32         (char *out, fixed32_t in);
void                    print_MagnitudePhase    (char *text, fixed32_t magnitude, fixed32_t phase);
void                    test_print              (char *pBuffer);void                    print_status            (int16_t mode);
ADI_UART_RESULT_TYPE    uart_Init               (void);
ADI_UART_RESULT_TYPE    uart_Init_Simple        (void);
ADI_UART_RESULT_TYPE    uart_UnInit             (void);
void                    delay                   (uint32_t counts);
extern int32_t          adi_initpinmux          (void);
void                    multiplex_adg732        (ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq,uint32_t n_el);
void                    time_series             (ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq);
void                    bioimpedance_spectroscopy     (ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq);
void                    init_GPIO_ports         (void);
fixed32_t               calculate_bipolar_magnitude     (q31_t magnitude_rcal, q31_t magnitude_z);
void                    init_mode_tetramux        (void);
void                    init_mode_bipolar       (void);
void                    time_series_bipolar(ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq);
fixed32_t               calculate_bipolar_magnitude     (q31_t magnitude_rcal, q31_t magnitude_z);
void                    bipolar_adg732(ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq,uint32_t n_el);
static _Bool            cmd_poll                (void);
static void             uart_tx_wait            (void);
static void             set_electrodes          (const int16_t *e);
static const int16_t   *electrode_entry         (uint32_t n_el, uint32_t index);
static uint32_t         measures_for            (uint32_t n_el);
static void             raw_capture             (int16_t mode, const char *args);
static void             meas_config             (const char *args);
typedef struct { uint32_t i0, v0, total; } meas_layout_t;
static _Bool            meas_run                (uint16_t *buf, meas_layout_t *lay);
static _Bool            meas_finish             (const int16_t *next, _Bool *switched);
static float            meas_power              (const uint16_t *x, uint32_t n);
static float            meas_power_win          (const uint16_t *x, uint32_t n, const int16_t *w,
                                                 const meas_wconst_t *c, _Bool detrend);
static void             meas_window_build       (void);
static void             meas_drive_ready        (void);
static void             fmt_value               (char *out, fixed32_t v);
static uint32_t         raw_fifo_begin          (void);
static void             raw_fifo_end            (uint32_t src);
static float            meas_ratio              (const uint16_t *buf, const meas_layout_t *lay);
static void             wavegen_set             (uint32_t f_hz);
static void             meas_table_build        (void);
/* Waveform generator frequency word for f_hz, as the FCW macro computes it */
static inline uint32_t wavegen_fcw(uint32_t f_hz) {
    return (uint32_t)(((uint64_t)f_hz << 26) / 16000000);
}
static void             bis_window_build        (uint32_t f_hz);
static void             tone_window_build       (uint32_t f_hz, uint32_t n, meas_wconst_t *c);
static _Bool            cal_run                 (uint32_t f);
static float            cal_current_ua          (float amp_codes);
static void             fmt_milli               (char *out, float x);
static float            bis_power               (uint32_t adc_cfg);
static void             print_long              (const char *s);
static void             frame_put               (const char *s);
static void             frame_flush             (void);

int main(void)
{

  ADI_UART_RESULT_TYPE uartResult;
  int16_t  mode = 0;

  /* Flag which indicates whether to stop the program */
  _Bool bStopFlag = false;

  /* Clock initialization */
  SystemInit();

  /* NVIC initialization */
  NVIC_SetPriorityGrouping(12);

  /* Change the system clock source to HFXTAL and change clock frequency to 16MHz     */
  /* Requirement for AFE (ACLK)                                                       */
  SystemTransitionClocks(ADI_SYS_CLOCK_TRIGGER_MEASUREMENT_ON);

  /* SPLL with 32MHz used, need to divide by 2 */
  SetSystemClockDivider(ADI_SYS_CLOCK_UART, 2);

  /* Test initialization */
  test_Init();

  /* Use static pinmuxing */
  adi_initpinmux();

  /* Initialize the UART */
//  if (ADI_UART_SUCCESS != uart_Init_Simple())
//  {
//    FAIL("uart_Init");
//  }
//
  if (ADI_UART_SUCCESS != uart_Init())
  {
    FAIL("uart_Init");
  }

  //PRINT("OpenEIT\n");
  /* DWT cycle counter, for the 'm p=1' frame profile */
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0;
  DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;

  print_status(4);   /* boots into mode 4 (d): 16-electrode imaging */
  bStopFlag = true;
  mode   = 4;
  init_mode_tetramux();

  /* main processing loop */
  while (bStopFlag == true) // running
  {
    /* Commands are lines: a letter, optional arguments, then '\n'. Bytes that */
    /* arrive during a frame wait in the RX ring until the frame is done.      */
    if (cmd_poll())
    {
      const char c   = cmd_line[0];
      const _Bool solo = (cmd_line[1] == '\0');   /* a bare letter */

      if (c == 'a' && solo && mode != 1)  // Time-Series
      {
        mode = 1;
        // Reset everything.
        //re-initialize uart...
        uart_tx_wait();
        uart_UnInit();
        adi_GPIO_ResetToPowerUp();
        adi_initpinmux();
        uart_Init();
        adi_GPIO_UnInit();
        adi_AFE_UnInit(hDevice);
        PRINT("mode 1: time series\n");
        print_status(1);
        init_mode_tetramux();
      }
      else if (c == 'b' && solo && mode != 2)  // Bioimpedance Spectroscopy
      {
        // Reset everything.
        adi_GPIO_UnInit();
        adi_AFE_UnInit(hDevice);
        PRINT("mode 2: bioimpedance spectroscopy\n");
        mode = 2;
        init_mode_tetramux();   /* fw 2.9.0: as imaging, with the mux pins set up */
        PRINT("end initialize\n");
        print_status(2);
      }
      else if (c == 'c' && solo && mode != 3)  // 8 electrode Tetrapolar Imaging
      {
        mode = 3;
        // Reset everything.
        adi_GPIO_UnInit();
        adi_AFE_UnInit(hDevice);
        PRINT("mode 3: 8 electrode imaging\n");
        print_status(3);
        init_mode_tetramux();
      }
      else if (c == 'd' && solo && mode != 4)  // 16 electrode Tetrapolar Imaging
      {
        mode = 4;
        // Reset everything.
        adi_GPIO_UnInit();
        adi_AFE_UnInit(hDevice);
        PRINT("mode 4: 16 electrode imaging\n");
        print_status(4);
        init_mode_tetramux();
      }
      else if (c == 'e' && solo && mode != 5)  // 32 electrode Tetrapolar Imaging
      {
        mode = 5;
        // Reset everything.
        adi_GPIO_UnInit();
        adi_AFE_UnInit(hDevice);
        PRINT("mode 5: 32 electrode imaging\n");
        print_status(5);
        init_mode_tetramux();
      }
      else if (c == 'f' && solo)  // Bipolar Imaging
      {
        mode = 6;
        init_mode_bipolar();
        print_status(6);
      }
      else if (c == 'g' && solo)  // Bipolar Time series Imaging
      {
        mode = 7;
        init_mode_bipolar();
        print_status(7);
      }
      else if (c == 'h' && solo && mode != 8)  // Raw capture: no frames, 'r' answers at once
      {
        mode = 8;
        adi_GPIO_UnInit();
        adi_AFE_UnInit(hDevice);
        PRINT("mode 8: raw capture\n");
        print_status(8);
        init_mode_tetramux();
        meas_drive_ready();
        raw_f_hz = meas_f_hz;   /* meas_drive_ready set the imaging frequency */
      }
      else if (c == 'u' && solo)  // Firmware update: enter the UART bootloader
      {
#ifdef SPECTRA_BL_SUPPORT
        if (bl_present())
        {
          PRINT("#BOOTLOADER\r\n");
          uart_tx_wait();
          bl_enter();   /* does not return; the bootloader resets into the app when done */
        }
#endif
        PRINT("#ERR no bootloader (app not built with BOOTLOADER=1)\r\n");
      }
      else if (c == 'v' && solo)  // Report firmware version / status
      {
        print_status(mode);
      }
      else if (c == 'r' && (solo || cmd_line[1] == ' '))  // Raw ADC capture
      {
        raw_capture(mode, &cmd_line[1]);
      }
      else if (c == 'm' && (solo || cmd_line[1] == ' '))  // Imaging block lengths and waits
      {
        uint32_t rate = ts_rate_hz;
        meas_config(&cmd_line[1]);
        if (mode == 1 && rate != ts_rate_hz) {
          print_status(mode);       /* the dashboard reads the new rate from it */
        }
      }
      /* Anything else (including a repeat of the current mode's letter) is ignored, */
      /* as before.                                                                  */
    }

    if (mode == 1) {  // time series
      time_series(hDevice, seq_afe_fast_meas_4wire);
    }
    else if (mode == 2) {  // bioimpedance spectroscopy
      bioimpedance_spectroscopy(hDevice, seq_afe_fast_acmeasBioZ_4wire);
    }
    else if (mode == 3) {  // 8 electrode imaging
      uint32_t n_el = 8;
      /* Perform the multiplex adg732 Tetrapolar Impedance measurements */
      multiplex_adg732(hDevice, seq_afe_fast_meas_4wire, n_el);
    }
    else if (mode == 4) {  // 16 electrode imaging
      uint32_t n_el = 16;
      /* Perform the multiplex adg732 Tetrapolar Impedance measurements */
      multiplex_adg732(hDevice, seq_afe_fast_meas_4wire, n_el);
    }
    else if (mode == 5) {  // 32 electrode imaging
      uint32_t n_el = 32;
      /* Perform the multiplex adg732 Tetrapolar Impedance measurements */
      multiplex_adg732(hDevice, seq_afe_fast_meas_4wire, n_el);
    }
    else if (mode == 6) {
      uint32_t n_el = 16;
      bipolar_adg732(hDevice, seq_fast_2wire_bipolar, n_el);
    }
    else if (mode == 7) {
      time_series_bipolar(hDevice, seq_fast_2wire_bipolar);
    }
    else if (mode == 8) {
      /* raw capture mode: nothing runs between commands; the excitation  */
      /* stays on and the muxes stay on the last capture's electrodes      */
    }
    else {
      PRINT("no mode chosen\n");
    }

  }  // END OF WHILE LOOP


  /* AFE Power Down */
  if (ADI_AFE_SUCCESS != adi_AFE_PowerDown(hDevice))
  {
    FAIL("PowerDown");
  }

  /* Uninitialize the AFE API */
  if (ADI_AFE_SUCCESS != adi_AFE_UnInit(hDevice))
  {
    FAIL("Uninit");
  }

  /* Close the UART */
  uartResult = adi_UART_UnInit(hUartDevice);
  if (ADI_UART_SUCCESS != uartResult)
  {
    FAIL("adi_UART_UnInit");
  }


}



/* Arctan Implementation                                                                                    */
/* =====================                                                                                    */
/* Arctan is calculated using the formula:                                                                  */
/*                                                                                                          */
/*      y = arctan(x) = 0.318253 * x + 0.003314 * x^2 - 0.130908 * x^3 + 0.068542 * x^4 - 0.009159 * x^5    */
/*                                                                                                          */
/* The angle in radians is given by (y * pi)                                                                */
/*                                                                                                          */
/* For the fixed-point implementation below, the coefficients are quantized to 16-bit and                   */
/* represented as 1.15                                                                                      */
/* The input vector is rotated until positioned between 0 and pi/4. After the arctan                        */
/* is calculated for the rotated vector, the initial angle is restored.                                     */
/* The format of the output is 1.15 and scaled by PI. To find the angle value in radians from the output    */
/* of this function, a multiplication by PI is needed.                                                      */

const q15_t coeff[5] = {
    (q15_t)0x28BD,     /*  0.318253 */
    (q15_t)0x006D,     /*  0.003314 */
    (q15_t)0xEF3E,     /* -0.130908 */
    (q15_t)0x08C6,     /*  0.068542 */
    (q15_t)0xFED4,     /* -0.009159 */
};

q15_t arctan(q15_t imag, q15_t real) {
    q15_t       t;
    q15_t       out;
    uint8_t     rotation; /* Clockwise, multiples of PI/4 */
    int8_t      i;

    if ((q15_t)0 == imag) {
        /* Check the sign*/
        if (real & (q15_t)0x8000) {
            /* Negative, return -PI */
            return (q15_t)0x8000;
        }
        else {
            return (q15_t)0;
        }
    }
    else {

        rotation = 0;
        /* Rotate the vector until it's placed in the first octant (0..PI/4) */
        if (imag < 0) {
            imag      = -imag;
            real      = -real;
            rotation += 4;
        }
        if (real <= 0) {
            /* Using 't' as temporary storage before its normal usage */
            t         = real;
            real      = imag;
            imag      = -t;
            rotation += 2;
        }
        if (real <= imag) {
            /* The addition below may overflow, drop 1 LSB precision if needed. */
            /* The subtraction cannot underflow.                                */
            t = real + imag;
            if (t < 0) {
                /* Overflow */
                t         = imag - real;
                real      = (q15_t)(((q31_t)real + (q31_t)imag) >> 1);
                imag      = t >> 1;
            }
            else {
                t         = imag - real;
                real      = (real + imag);
                imag      = t;
            }
            rotation += 1;
        }

        /* Calculate tangent value */
        t = (q15_t)((q31_t)(imag << 15) / real);

        out = (q15_t)0;

        for (i = 4; i >=0; i--) {
            out += coeff[i];
            arm_mult_q15(&out, &t, &out, 1);
        }

        /* Rotate back to original position, in multiples of pi/4 */
        /* We're using 1.15 representation, scaled by pi, so pi/4 = 0x2000 */
        out += (rotation << 13);

        return out;
    }
}

/* This function performs dual functionality:                                           */
/* - open circuit check: the real and imaginary parts can be non-zero but very small    */
/*   due to noise. If they are within the defined thresholds, overwrite them with 0s,   */
/*   this will indicate an open.                                                        */
/* - convert the int16_t to q15_t and q31_t formats, needed for the magnitude and phase */
/*   calculations. */
void convert_dft_results(int16_t *dft_results, q15_t *dft_results_q15, q31_t *dft_results_q31) {
    int8_t      i;

    for (i = 0; i < (DFT_RESULTS_COUNT / 2); i++) {
        if ((dft_results[i] < DFT_RESULTS_OPEN_MAX_THR) &&
            (dft_results[i] > DFT_RESULTS_OPEN_MIN_THR) &&               /* real part */
            (dft_results[2 * i + 1] < DFT_RESULTS_OPEN_MAX_THR) &&
            (dft_results[2 * i + 1] > DFT_RESULTS_OPEN_MIN_THR)) {       /* imaginary part */

            /* Open circuit, force both real and imaginary parts to 0 */
            dft_results[i]           = 0;
            dft_results[2 * i + 1]   = 0;
        }
    }

    /*  Convert to 1.15 format */
    for (i = 0; i < DFT_RESULTS_COUNT; i++) {
        dft_results_q15[i] = (q15_t)dft_results[i];
    }

    /*  Convert to 1.31 format */
    arm_q15_to_q31(dft_results_q15, dft_results_q31, DFT_RESULTS_COUNT);

}

/* Calculates magnitude.                                */
/* performs the calculation:                            */
/*      magnitude = magnitude_1 / magnitude_2 * res     */
/* Output in custom fixed-point format (28.4)           */
fixed32_t calculate_magnitude(q31_t magnitude_1, q31_t magnitude_2, uint32_t res) {
    q63_t       magnitude;
    fixed32_t   out;

    magnitude = (q63_t)0;
    if ((q63_t)0 != magnitude_2) {
        magnitude = (q63_t)magnitude_1 * (q63_t)res;
        /* Shift up for additional precision and rounding */
        magnitude = (magnitude << 5) / (q63_t)magnitude_2;
        /* Rounding */
        magnitude = (magnitude + 1) >> 1;
    }

    /* Saturate if needed */
    if (magnitude &  0xFFFFFFFF00000000) {
        /* Cannot be negative */
        out.full = 0x7FFFFFFF;
    }
    else {
        out.full = magnitude & 0xFFFFFFFF;
    }

    return out;
}

/* Calculates calibrated magnitude.                                     */
/* The input values are the measured RCAL magnitude (magnitude_rcal)    */
/* and the measured magnitude of the unknown impedance (magnitude_z).   */
/* Performs the calculation:                                            */
/*      magnitude = magnitude_rcal / magnitude_z * RCAL                 */
/* Output in custom fixed-point format (28.4).                          */
fixed32_t calculate_bipolar_magnitude(q31_t magnitude_rcal, q31_t magnitude_z) {
    q63_t       magnitude;
    fixed32_t   out;

    magnitude = (q63_t)0;
    if ((q63_t)0 != magnitude_z) {
        magnitude = (q63_t)magnitude_rcal * (q63_t)RCAL;
        /* Shift up for additional precision and rounding */
        magnitude = (magnitude << 5) / (q63_t)magnitude_z;
        /* Rounding */
        magnitude = (magnitude + 1) >> 1;
    }

    /* Saturate if needed */
    if (magnitude &  0xFFFFFFFF00000000) {
        /* Cannot be negative */
        out.full = 0x7FFFFFFF;
    }
    else {
        out.full = magnitude & 0xFFFFFFFF;
    }

    return out;
}
/* Calculates phase.                                        */
/* performs the calculation:                                */
/*      phase = (phase_2 - phase_1) * PI / (2 * PI) * 180   */
/*            = (phase_2 - phase_1) * 180                   */
/* Output in custom fixed-point format (28.4).              */
fixed32_t calculate_phase(q15_t phase_1, q15_t phase_2) {
    q63_t       phase;
    fixed32_t   out;

    /* Multiply by 180 to convert to degrees */
    phase = ((q63_t)(phase_2 - phase_1) * (q63_t)180);
    /* Round and convert to fixed32_t */
    out.full = ((phase + (q63_t)0x400) >> 11) & 0xFFFFFFFF;

    return out;
}


/* Simple conversion of a fixed32_t variable to string format. */
void sprintf_fixed32(char *out, fixed32_t in) {
    fixed32_t   tmp;

    if (in.full < 0) {
        tmp.parts.fpart = (16 - in.parts.fpart) & 0x0F;
        tmp.parts.ipart = in.parts.ipart;
        if (0 != in.parts.fpart) {
            tmp.parts.ipart++;
        }
        if (0 == tmp.parts.ipart) {
            sprintf(out, "      -0.%04d", tmp.parts.fpart * FIXED32_LSB_SIZE);
        }
        else {
            sprintf(out, "%8d.%04d", tmp.parts.ipart, tmp.parts.fpart * FIXED32_LSB_SIZE);
        }
    }
    else {
        sprintf(out, "%8d.%04d", in.parts.ipart, in.parts.fpart * FIXED32_LSB_SIZE);
    }

}

/* Helper function for printing fixed32_t (magnitude & phase) results */
void print_MagnitudePhase(char *text, fixed32_t magnitude, fixed32_t phase) {
    char                msg[MSG_MAXLEN_M3];
    char                tmp[MSG_MAXLEN_M3];

    sprintf(msg, "    %s = (", text);
    /* Magnitude */
    sprintf_fixed32(tmp, magnitude);
    strcat(msg, tmp);
    strcat(msg, ", ");
    /* Phase */
    sprintf_fixed32(tmp, phase);
    strcat(msg, tmp);
    strcat(msg, ")\r\n");

    PRINT(msg);
}


/* Helper function for printing a string to UART or Std. Output */
/******************************************************************************
    Status line: identifies the firmware and the data format of the current mode.

    #OpenEIT fw=2.0.0 git=5eff0ee mode=d n=192
    #OpenEIT fw=2.15.0 git=5eff0ee mode=a n=1 rate=100

    n is the number of numeric values in each data line, as the dashboard
    parses it. In time series (mode a, fw 2.15.0) rate is the number of lines
    a second ('m t='); the line is printed again when it changes. The line deliberately contains no ':' so dashboards that do not
    know about it discard it instead of treating it as data.
*****************************************************************************/
void print_status (int16_t mode) {
    static const char     letters[] = "?abcdefgh";
    static const uint16_t nvalues[] = {
        0,
        1,                          /* a: time series, 1 magnitude per line          */
        2,                          /* b: spectroscopy, "freq;magnitude" per line    */
        NO_MEASURES_8_OPPOSITION,   /* c: 8-electrode imaging                        */
        NO_MEASURES_16_OPPOSITION,  /* d: 16-electrode imaging                       */
        NO_MEASURES_32_OPPOSITION,  /* e: 32-electrode imaging                       */
        NO_MEASURES_16_OPPOSITION,  /* f: bipolar imaging, 16 electrodes             */
        1,                          /* g: bipolar time series                        */
        0                           /* h: raw capture, no data lines (fw 2.8.0)      */
    };
    char msg[96];
    int16_t m = (mode >= 1 && mode <= 8) ? mode : 0;

    sprintf(msg, "#OpenEIT fw=%s git=%s mode=%c n=%u",
            FW_VERSION, FW_GIT, letters[m], (unsigned)nvalues[m]);
    if (m == 1) {
        sprintf(&msg[strlen(msg)], " rate=%lu", (unsigned long)ts_rate_hz);
    }
    strcat(msg, "\r\n");
    PRINT(msg);
}

void test_print (char *pBuffer) {
#if (1 == USE_UART_FOR_DATA)
    int16_t size;
    /* Print to UART */
    size = strlen(pBuffer);
    adi_UART_BufTx(hUartDevice, pBuffer, &size);

#elif (0 == USE_UART_FOR_DATA)
    /* Print  to console */
    printf(pBuffer);
#endif /* USE_UART_FOR_DATA */
}


/* Initialize the UART, set the baud rate and enable */
ADI_UART_RESULT_TYPE uart_Init_Simple (void) {
    ADI_UART_RESULT_TYPE    result = ADI_UART_SUCCESS;

    /* Open UART in blocking, non-intrrpt mode by supplying no internal buffs */
    if (ADI_UART_SUCCESS != (result = adi_UART_Init(ADI_UART_DEVID_0, &hUartDevice, NULL)))
    {
        return result;
    }

    /* Set UART baud rate to 115200 */
    if (ADI_UART_SUCCESS != (result = adi_UART_SetBaudRate(hUartDevice, ADI_UART_BAUD_115200)))
    {
        return result;
    }

    /* Enable UART */
    if (ADI_UART_SUCCESS != (result = adi_UART_Enable(hUartDevice,true)))
    {
        return result;
    }

    return result;
}


/* Initialize the UART, set the baud rate and enable */
ADI_UART_RESULT_TYPE uart_Init (void) {

    /* UART return code */
    ADI_UART_RESULT_TYPE uartResult;
    ADI_UART_INIT_DATA   initData;
    ADI_UART_GENERIC_SETTINGS_TYPE  Settings;
    /*
     * Initialize UART
     */
    initData.pRxBufferData = RxBuffer;
    initData.RxBufferSize = RX_BUFFER_SIZE;
    initData.pTxBufferData = TxBuffer;
    initData.TxBufferSize = TX_BUFFER_SIZE;

    /* Open UART driver */
    uartResult = adi_UART_Init(ADI_UART_DEVID_0, &hUartDevice, &initData);
    if (ADI_UART_SUCCESS != uartResult)
    {
        test_Fail("adi_UART_Init() failed");
    }

    Settings.BaudRate = ADI_UART_BAUD_115200; //ADI_UART_BAUD_115200;
    Settings.bBlockingMode = true;
    Settings.bInterruptMode = true;
    Settings.Parity = ADI_UART_PARITY_NONE;
    Settings.WordLength = ADI_UART_WLS_8;
    Settings.bDmaMode = false;

    /* config UART */
    uartResult =  adi_UART_SetGenericSettings(hUartDevice, &Settings);
    if (ADI_UART_SUCCESS != uartResult)
    {
        test_Fail("adi_UART_SetGenericSettings() failed");
    }

    /* enable UART */
    uartResult = adi_UART_Enable(hUartDevice, true);
    if (ADI_UART_SUCCESS != uartResult)
    {
        test_Fail("adi_UART_Enable(true) failed");
    }

    return uartResult;
}

/* Uninitialize the UART */
ADI_UART_RESULT_TYPE uart_UnInit (void) {
    ADI_UART_RESULT_TYPE    result = ADI_UART_SUCCESS;

    /* Uninitialize the UART API */
    if (ADI_UART_SUCCESS != (result = adi_UART_UnInit(hUartDevice)))
    {
        return result;
    }

    return result;
}

void delay(uint32_t count)
{
    while(count>0)
    {
        count--;
    }
}

/******************************************************************************
    Bioimpedance spectroscopy (mode b), fw 2.9.0: the method imaging uses.
    fw 2.12.0: each value corrected for the current input's response at its
    frequency, measured against RCAL (bis_cal).
    Per frequency: raw ADC samples of the drive current (TIA), then of the
    voltage pair (AN_A), each reduced on the CPU by a Hann-windowed DFT at
    that frequency (bis_power). Both blocks have the same length and window,
    so the window's effect on a steady tone cancels in |V| / |I|, even at
    200 Hz where a block holds 2.5 periods. The muxes are on the time series
    electrodes (TS_EL_N, measurement 0), so they are in a known state.
    Output as before: one "magnitudes:<f>;<value>" line per frequency.
    Before 2.9.0 this used the hardware DFT and left the muxes as they were.
*****************************************************************************/
void bioimpedance_spectroscopy(ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq) {
    (void)seq;
    (void)hDevice;
    const float rtiaAndGain = (float)(uint32_t)((RTIA * 1.5) / INST_AMP_GAIN);
    char        msg[MSG_MAXLEN_M2];
    char        tmp[20];
    fixed32_t   result;

    uint32_t src = raw_fifo_begin();
    set_electrodes(electrode_entry(TS_EL_N, 0));
    _Bool first = (bis_cal[0] <= 0.0f);
    for (uint32_t j = 0; j < MULTIFREQUENCY_ARRAY_SIZE; j++) {
        const uint32_t f = (uint32_t)multifrequency[j];
        if (first || j == bis_cal_next) {
            /* cal_run leaves the drive at f with the 'm x=' amplitude */
            bis_cal[j] = cal_run(f) ? cal_tia : 0.0f;
        }
        else {
            wavegen_set(f);
        }
        bis_window_build(f);
        float pow_i = bis_power(0xA0000002);    /* AFE_ADC_CFG: TIA, the drive current */
        float pow_v = bis_power(0xA0000208);    /* AFE_ADC_CFG: AN_A, the voltage pair */

        /* magnitude = |V| / |I| * rtiaAndGain, in fixed32_t (4 fractional bits), */
        /* with |I| corrected for the current input's response at f (fw 2.12.0) */
        float corr = (bis_cal[j] > 0.0f && bis_cal[0] > 0.0f) ? bis_cal[j] / bis_cal[0] : 1.0f;
        float m = (pow_i > 0.0f) ? sqrtf(pow_v / pow_i) * corr * rtiaAndGain * 16.0f + 0.5f : 0.0f;
        result.full = (m < 2147483520.0f) ? (int32_t)m : INT32_MAX;
        sprintf_fixed32(tmp, result);
        sprintf(msg, "magnitudes:%s;%s \r\n", stringfreqs[j], tmp);
        PRINT(msg);
    }
    if (first) {
        /* the response table, once (no ':', so frame readers skip it) */
        char line[TX_CHUNK + 16];
        int  len = sprintf(line, "#BISCAL rcal=%d vcal_mv_x1000=%lu", RCAL,
                           (unsigned long)((float)CAL_X_CODE * (float)DAC_LSB_SIZE * 1000.0f + 0.5f));
        for (uint32_t j = 0; j < MULTIFREQUENCY_ARRAY_SIZE; j++) {
            len += sprintf(line + len, " %s=%ld", stringfreqs[j], (long)(bis_cal[j] + 0.5f));
            if (len > TX_CHUNK - 14) {
                PRINT(line);
                len = 0;
                line[0] = '\0';
            }
        }
        strcpy(line + len, "\r\n");
        PRINT(line);
    }
    bis_cal_next = (bis_cal_next + 1) % MULTIFREQUENCY_ARRAY_SIZE;
    wavegen_set(meas_f_hz);         /* back to the imaging frequency ('m f=', 25 kHz by default) */
    meas_wtab_ni = 0;               /* meas_wcs now holds spectroscopy tables: imaging and */
    meas_wtab_nv = 0;               /* time series rebuild theirs on their next measurement */
    raw_fifo_end(src);
}

/******************************************************************************
    Main loop for bipolar time series measurements.

*****************************************************************************/
void time_series_bipolar(ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq) {

      int16_t             dft_results[DFT_RESULTS_COUNT];
      q15_t               dft_results_q15[DFT_RESULTS_COUNT];
      q31_t               dft_results_q31[DFT_RESULTS_COUNT];
      q31_t               magnitude[DFT_RESULTS_COUNT / 2];
      fixed32_t           magnitude_result[DFT_RESULTS_COUNT / 2 - 1]={0};
      char                msg[MSG_MAXLEN_M1] = {0};
      char                tmp[300] = {0};
      int8_t              i;

      /* Perform the Impedance measurement */
      if (adi_AFE_RunSequence(hDevice, seq_fast_2wire_bipolar, (uint16_t *)dft_results, DFT_RESULTS_COUNT))
      {
        PRINT("Impedance Measurement");
      }
      /* Convert DFT results to 1.15 and 1.31 formats.  */
      convert_dft_results(dft_results, dft_results_q15, dft_results_q31);

      /* Magnitude calculation */
      /* Use CMSIS function */
      arm_cmplx_mag_q31(dft_results_q31, magnitude, DFT_RESULTS_COUNT / 2);

      /* Calculate final magnitude values, calibrated with RCAL. */
      for (i = 0; i < DFT_RESULTS_COUNT / 2 - 1; i++)
      {
        magnitude_result[i] = calculate_bipolar_magnitude(magnitude[0], magnitude[i + 1]);
      }

      sprintf_fixed32(tmp, magnitude_result[0]);
      strcat(msg,tmp);
      strcat(msg," \r\n");
      PRINT(msg);
}

/******************************************************************************
    Time series (mode a), fw 2.9.0: the imaging measurement (raw ADC samples
    of the drive current then the voltage pair, DFT on the CPU, the 'm'
    settings) repeated on one fixed electrode setting: measurement 0 of the
    TS_EL_N-electrode table, so the muxes are always in a known state. Each
    line is the mean of the measurements made in its 1/ts_rate_hz s, so lines
    come at a steady ts_rate_hz ('m t=', default 100 from fw 2.15.0, 25
    before). Before 2.9.0 this used the hardware DFT and
    left the muxes wherever the previous mode had put them.
*****************************************************************************/
void time_series(ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq) {
    (void)seq;
    const float     rtiaAndGain = (float)(uint32_t)((RTIA * 1.5) / INST_AMP_GAIN);
    const uint32_t  period      = 16000000 / ts_rate_hz;
    static uint32_t last_deadline;
    meas_layout_t   lay   = { 0, 0, 0 };
    float           sum   = 0.0f;
    uint32_t        count = 0;
    char            msg[24];
    fixed32_t       result;

    uint32_t src = raw_fifo_begin();
    adi_AFE_EnableSoftwareCRC(hDevice, false);  /* seq_meas carries its own CRC */
    meas_drive_ready();
    set_electrodes(electrode_entry(TS_EL_N, 0));

    /* this line covers one period after the last one; after a pause (first */
    /* line, a command, a slow print) the clock starts again from now       */
    uint32_t now      = DWT->CYCCNT;
    uint32_t deadline = last_deadline + period;
    if ((uint32_t)(deadline - now) > period) {
        deadline = now + period;
    }
    do {
        if (meas_run(raw_buf, &lay)) {
            float r = meas_ratio(raw_buf, &lay);
            if (r > 0.0f) {
                sum += r;
                count++;
            }
        }
    } while ((int32_t)(DWT->CYCCNT - deadline) < 0);
    last_deadline = deadline;

    adi_AFE_EnableSoftwareCRC(hDevice, true);
    raw_fifo_end(src);

    if (count == 0) {
        PRINT("FAILED Impedance Measurement\r\n");
        return;
    }
    /* magnitude = |V| / |I| * rtiaAndGain, in fixed32_t (4 fractional bits) */
    float m = sum / (float)count * rtiaAndGain * 16.0f + 0.5f;
    result.full = (m < 2147483520.0f) ? (int32_t)m : INT32_MAX;
    sprintf_fixed32(msg, result);                   /* "%8d.%04d", as before */
    strcat(msg, " \r\n");
    PRINT(msg);
}


/******************************************************************************
    Main code for the imaging function with 32 electrodes.

*****************************************************************************/
/* Window tables for the current 'm' settings, and the drive amplitude      */
/* ('m x='). The generator takes a new amplitude only when it starts, so     */
/* restart it, then let the drive settle for 2 ms. Run at the start of each  */
/* imaging frame and on entering raw capture mode h.                         */
static void meas_drive_ready(void) {
    meas_window_build();                        /* only does work after 'm' changed i, v or f */
    /* fw 2.10.0: the frequency too ('m f='); wavegen_set restarts the */
    /* generator and waits 2 ms, as this did for the amplitude alone    */
    if (pADI_AFE->AFE_WG_AMPLITUDE != meas_x_code(meas_x_mv) ||
        pADI_AFE->AFE_WG_FCW != wavegen_fcw(meas_f_hz)) {
        wavegen_set(meas_f_hz);
    }
}

void multiplex_adg732(ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq,uint32_t n_el) {
    /* fw 2.3.0+: seq (the hardware-DFT sequence) is no longer used here. Each */
    /* measurement is one raw ADC sequence, TIA then AN_A, see meas_run().    */
    (void)seq;
    const uint32_t      numberofmeasures = measures_for(n_el);
    /* Calibrated with RTIA and the gain of the instrumentation amplifier, as before */
    const float         rtiaAndGain = (float)(uint32_t)((RTIA * 1.5) / INST_AMP_GAIN);
    char                tmp[24];
    meas_layout_t       lay = { 0, 0, 0 };

    /* Data FIFO to raw ADC codes, and two DMA cycles of up to 1024 samples */
    uint32_t src = (pADI_AFE->AFE_FIFO_CFG & BITM_AFE_AFE_FIFO_CFG_DATA_FIFO_SOURCE_SEL)
                   >> BITP_AFE_AFE_FIFO_CFG_DATA_FIFO_SOURCE_SEL;
    adi_AFE_SetDataFifoSource(hDevice, ADI_AFE_DATA_FIFO_SOURCE_ADC);
    adi_AFE_SetDmaRxBufferMaxSize(hDevice, 1024, 1024);
    /* seq_meas carries its own CRC: skip the software CRC (about 220 us per */
    /* sequence, computed bit by bit in afe.c) for this frame                */
    adi_AFE_EnableSoftwareCRC(hDevice, false);

    memset(prof_cyc, 0, sizeof(prof_cyc));
    uint32_t frame_t0 = DWT->CYCCNT;
    static uint32_t prev_t0;
    uint32_t period = frame_t0 - prev_t0;       /* start to start, for #PROF */
    prev_t0 = frame_t0;
    prof_t = frame_t0;

    /* Pipeline (fw 2.3.2): while measurement k+1 converts into one buffer,  */
    /* the CPU reduces measurement k from the other and prints it. The       */
    /* sequence runs in the SDK's non-blocking mode; meas_finish waits.      */
    uint16_t *const bufs[2] = { raw_buf, raw_buf2 };
    meas_drive_ready();
    adi_AFE_SetRunSequenceBlockingMode(hDevice, false);

    if (!meas_quiet) {
      frame_put("magnitudes: ");
    }
    set_electrodes(electrode_entry(n_el, 0));   /* A+, A-, V+, V- onto the four ADG732 muxes */
    prof_mark(PROF_PINS);
    _Bool started = meas_run(bufs[0], &lay);
    prof_mark(PROF_MUX);

    for (uint32_t econf = 0; econf < numberofmeasures; econf++) {
      float     pow_i = 0.0f, pow_v = 0.0f;
      fixed32_t result;

      /* the next measurement's electrodes go on as soon as this one's last  */
      /* sample is in (during its spare samples), see meas_finish           */
      const int16_t *next     = (econf + 1 < numberofmeasures) ? electrode_entry(n_el, econf + 1) : NULL;
      _Bool          switched = false;
      _Bool done = started && meas_finish(next, &switched);   /* measurement econf is in bufs[econf & 1] */
      prof_mark(PROF_SEQ);

      if (next) {                                 /* start the next one right away */
        if (!switched) {
          set_electrodes(next);
        }
        prof_mark(PROF_PINS);
        started = meas_run(bufs[(econf + 1) & 1], &lay);
        prof_mark(PROF_MUX);
      }

      if (done) {
        const uint16_t *buf = bufs[econf & 1];
        if (meas_win == 0) {
          pow_i = meas_power(&buf[lay.i0], meas_ni);      /* TIA: drive current  */
          prof_mark(PROF_DFT_I);
          pow_v = meas_power(&buf[lay.v0], meas_nv);      /* AN_A: voltage pair  */
        }
        else {
          pow_i = meas_power_win(&buf[lay.i0], meas_ni, &meas_wcs[0], &meas_wc_i, meas_win == 2);
          prof_mark(PROF_DFT_I);
          pow_v = meas_power_win(&buf[lay.v0], meas_nv, &meas_wcs[2 * meas_ni], &meas_wc_v, meas_win == 2);
        }
        prof_mark(PROF_DFT_V);
      }
      else {
        frame_put("FAILED Impedance Measurement");
      }

      /* magnitude = |V| / |I| * rtiaAndGain, in fixed32_t (4 fractional bits) */
      float m = (pow_i > 0.0f) ? sqrtf(pow_v / pow_i) * rtiaAndGain * 16.0f + 0.5f : 0.0f;
      result.full = (m < 2147483520.0f) ? (int32_t)m : INT32_MAX;

      fmt_value(tmp, result);                               /* "2039.1," */
      prof_mark(PROF_CALC);
      if (!meas_quiet) {
        frame_put(tmp);
      }
      prof_mark(PROF_PRINT);
    }
    adi_AFE_SetRunSequenceBlockingMode(hDevice, true);
    if (!meas_quiet) {
      frame_put("\r\n");
    }
    /* the frame goes out by interrupt while the next one measures, so no    */
    /* uart_tx_wait here (before fw 2.14.0 there was one; little was left)   */
    frame_flush();
    prof_mark(PROF_PRINT);

    if (meas_prof) {
      /* microseconds per frame for each phase, and the whole frame */
      char line[160];
      /* seqwait: waiting for a measurement to finish (the AFE is the limit);  */
      /* the other phases overlap the next measurement's conversion          */
      sprintf(line, "#PROF n=%lu pins=%lu mux=%lu seqwait=%lu dfti=%lu dftv=%lu calc=%lu print=%lu total=%lu period=%lu us\r\n",
              (unsigned long)numberofmeasures, (unsigned long)(prof_cyc[PROF_PINS] / 16),
              (unsigned long)(prof_cyc[PROF_MUX]   / 16), (unsigned long)(prof_cyc[PROF_SEQ]   / 16),
              (unsigned long)(prof_cyc[PROF_DFT_I] / 16),
              (unsigned long)(prof_cyc[PROF_DFT_V] / 16), (unsigned long)(prof_cyc[PROF_CALC]  / 16),
              (unsigned long)(prof_cyc[PROF_PRINT] / 16),
              (unsigned long)((DWT->CYCCNT - frame_t0) / 16), (unsigned long)(period / 16));
      print_long(line);
    }

    adi_AFE_EnableSoftwareCRC(hDevice, true);
    adi_AFE_SetDmaRxBufferMaxSize(hDevice, 1024, 0);
    adi_AFE_SetDataFifoSource(hDevice, (ADI_AFE_DATA_FIFO_SOURCE_TYPE)src);
}
/******************************************************************************
    Main code for the imaging function bipolar measurements(not tetrapolar).

*****************************************************************************/
void bipolar_adg732(ADI_AFE_DEV_HANDLE  hDevice, const uint32_t *const seq,uint32_t n_el) {

   // int 32 of the sequence, no of measures based on the sequence entered.
   // i.e. n_el if 8, 16, 32, we can pick which sequence.
   //   32, 192, 896
    uint32_t            numberofmeasures;
    if (n_el == 8) {
      numberofmeasures = 32;
    }
    else if (n_el == 16) {
      numberofmeasures = 192;
    }
    else if (n_el == 32) {
      numberofmeasures = 896;
    }
    else {
      numberofmeasures = 0;
      PRINT("number of measures is 0\n");
    }

    char                msg[MSG_MAXLEN_M3] = {0};
    sprintf(msg,"magnitudes: ");
    PRINT(msg);
    // NUMBEROFMEASURES is determined by which electrode configuration: 8,16 or 32.
    for (uint32_t econf = 0;econf<numberofmeasures;econf++) {

      char                tmp[300] = {0};
      q31_t               dft_results_q31[DFT_RESULTS_COUNT]      = {0};
      q15_t               dft_results_q15[DFT_RESULTS_COUNT]      = {0};
      q31_t               temp_magnitude[DFT_RESULTS_COUNT/2]     = {0};
      int16_t             temp_dft_results[DFT_RESULTS_COUNT]     = {0};
      fixed32_t           magnitude_result[DFT_RESULTS_COUNT/2-1] = {0};
      int8_t              i = 0;

      // This is where we select the electrode sequence. i.e. 8,16 or 32 adjacent or opposition.
      int16_t* e;
      if (n_el == 8) {
        e = (int16_t *)electrode_configuration_8_opposition[econf];
      }
      else if (n_el == 16) {
        e = (int16_t *)electrode_configuration_16_opposition[econf];
      }
      else if (n_el == 32) {
        e = (int16_t *)electrode_configuration_32_opposition[econf];
      }
      else {
        e = (int16_t *)electrode_configuration_32_opposition[econf];
      }

      // e_conf entries are A+,A-,V+,V-: A+ -> m1 (excitation, AFE8),
      // A- -> m2 (current return, AFE7), V+ -> m4, V- -> m3 (fw 2.16.0;
      // see set_electrodes). This 2-wire mode measures between A+ and A-.
      int16_t* mx1_assignment = (int16_t *)truth_table[e[0]];  // A+
      int16_t* mx2_assignment = (int16_t *)truth_table[e[1]];  // A-
      int16_t* mx3_assignment = (int16_t *)truth_table[e[3]];  // V-
      int16_t* mx4_assignment = (int16_t *)truth_table[e[2]];  // V+

      PinMap m1_portpin;
      PinMap m2_portpin;
      PinMap m3_portpin;
      PinMap m4_portpin;
      // A4 A3 A2 A1 A0
      for (int i=0;i<5;i++) {
        m1_portpin = m1_configuration[i]; // first one is a4,a3,a2,a1,a0.
        m2_portpin = m2_configuration[i]; // second one is
        m3_portpin = m3_configuration[i]; // third one is
        m4_portpin = m4_configuration[i]; // fourth one is
        // set the port pins on each multiplexer.
        if (mx1_assignment[i] > 0) {
          adi_GPIO_SetHigh(m1_portpin.Port, m1_portpin.Pins);
        }
        else {
          adi_GPIO_SetLow(m1_portpin.Port, m1_portpin.Pins);
        }
        if (mx2_assignment[i] > 0) {
          adi_GPIO_SetHigh(m2_portpin.Port,m2_portpin.Pins);
        }
        else {
          adi_GPIO_SetLow(m2_portpin.Port,m2_portpin.Pins);
        }
        if (mx3_assignment[i] > 0) {
          adi_GPIO_SetHigh(m3_portpin.Port,m3_portpin.Pins);
        }
        else {
          adi_GPIO_SetLow(m3_portpin.Port,m3_portpin.Pins);
        }
        if (mx4_assignment[i] > 0) {
          adi_GPIO_SetHigh(m4_portpin.Port,m4_portpin.Pins);
        }
        else {
          adi_GPIO_SetLow(m4_portpin.Port,m4_portpin.Pins);
        }
      }  // end of for loop for setting multiplexers.

      // Now the multiplexers are set, take a measurement.
      // Get a measurement:
      // 1. calibrate (only the first time)
      // 2. sequence enable
      // 3. take measurement.
      // 4. sequence disable
      // 5. put result into new results table
      // adi_AFE_EnableSoftwareCRC(hDevice, true);
      /* Perform the Impedance measurement */

      if (ADI_AFE_SUCCESS != adi_AFE_RunSequence(hDevice, seq, (uint16_t *)temp_dft_results, DFT_RESULTS_COUNT))
      {
        PRINT("FAILED Impedance Measurement");
      }

      convert_dft_results(temp_dft_results, dft_results_q15, dft_results_q31);
      /* Use CMSIS function */
      arm_cmplx_mag_q31(dft_results_q31, temp_magnitude, DFT_RESULTS_COUNT / 2);
      /* Calculate final magnitude values, calibrated with RCAL. */
      for (i = 0; i < DFT_RESULTS_COUNT / 2 - 1; i++) {
        magnitude_result[i] = calculate_bipolar_magnitude(temp_magnitude[0], temp_magnitude[i + 1]);
      }

      sprintf_fixed32(tmp, magnitude_result[0]);
      strcat(tmp,",");
      PRINT(tmp);

    } // END  e_config for loop.


    PRINT("\r\n");
    uart_tx_wait();
}
/***************************

    This initializes bipolar measurement parameters

****************************/
void init_mode_bipolar(void) {

        /* Initialize GPIO */
    if (ADI_GPIO_SUCCESS != adi_GPIO_Init())
    {
        PRINT("adi_GPIO_Init");
    }

    /* Enable GPIO output drivers */
    init_GPIO_ports();

    /* Initialize the AFE API */
    if (adi_AFE_Init(&hDevice))
    {
        PRINT("adi_AFE_Init");
    }

    /* AFE power up */
    if (adi_AFE_PowerUp(hDevice))
    {
        PRINT("adi_AFE_PowerUp");
    }

    /* Excitation Channel Power-Up */
    if (adi_AFE_ExciteChanPowerUp(hDevice))
    {
        PRINT("adi_AFE_ExciteChanPowerUp");
    }

    /* TIA Channel Calibration */
    if (adi_AFE_TiaChanCal(hDevice))
    {
        PRINT("adi_AFE_TiaChanCal");
    }

    /* Excitation Channel Calibration (Attenuation Enabled) */
    if (adi_AFE_ExciteChanCalAtten(hDevice))
    {
        PRINT("adi_AFE_ExciteChanCalAtten");
    }

    /* Update FCW in the sequence */
     seq_afe_poweritup[3] = SEQ_MMR_WRITE(REG_AFE_AFE_WG_FCW, FCW);
     /* Update sine amplitude in the sequence */
     seq_afe_poweritup[4] = SEQ_MMR_WRITE(REG_AFE_AFE_WG_AMPLITUDE, SINE_AMPLITUDE_BIPOLAR);

    /* Recalculate CRC in software for the AC measurement, because we changed   */
    /* FCW and sine amplitude settings                                          */
    adi_AFE_EnableSoftwareCRC(hDevice, true);
    int16_t             dft_results[DFT_RESULTS_COUNT];
    if (ADI_AFE_SUCCESS != adi_AFE_RunSequence(hDevice, seq_afe_poweritup_bipolar, (uint16_t *)dft_results, DFT_RESULTS_COUNT))
    {
      PRINT("AFE PROBLEM! ");
    }
    PRINT("FINISHED SET UP \n");


};
/***************************

    This initializes bioimpedance spectroscopy parameters.

****************************/
/***************************
    This initializes 32 electrode imaging parameters.

****************************/
void init_mode_tetramux(void) {

   uint32_t            offset_code;
   uint32_t            gain_code;

    /* Initialize GPIO */
    if (ADI_GPIO_SUCCESS != adi_GPIO_Init())
    {
        PRINT("adi_GPIO_Init");
    }

    /* Enable GPIO output drivers */
    init_GPIO_ports();

    /* Initialize the AFE API */
    if (ADI_AFE_SUCCESS != adi_AFE_Init(&hDevice))
    {
        PRINT("Init");
    }

    /* Set RCAL and RTIA values */
    if (ADI_AFE_SUCCESS != adi_AFE_SetRcal(hDevice, RCAL))
    {
        PRINT("adi_AFE_SetRcal");
    }
    if (ADI_AFE_SUCCESS != adi_AFE_SetRtia(hDevice, RTIA))
    {
        PRINT("adi_AFE_SetTia");
    }

    /* AFE power up */
    if (ADI_AFE_SUCCESS != adi_AFE_PowerUp(hDevice))
    {
        PRINT("adi_AFE_PowerUp");
    }

    /* Delay to ensure Vbias is stable */
    delay(2000000);

    // This writes into some registers //
    /* Temp Channel Calibration */
    if (ADI_AFE_SUCCESS != adi_AFE_TempSensChanCal(hDevice))
    {
        PRINT("adi_AFE_TempSensChanCal");
    }

    /* Auxiliary Channel Calibration */
    if (ADI_AFE_SUCCESS != adi_AFE_AuxChanCal(hDevice))
    {
        PRINT("adi_AFE_AuxChanCal");
    }

    /* Excitation Channel Power-Up */
    if (ADI_AFE_SUCCESS != adi_AFE_ExciteChanPowerUp(hDevice))
    {
        PRINT("adi_AFE_ExciteChanPowerUp");
    }

    /* TempCal results will be used to set the TIA calibration registers. These */
    /* values will ensure the ratio between current and voltage is exactly 1.5  */
    if (ADI_AFE_SUCCESS != adi_AFE_ReadCalibrationRegister(hDevice, ADI_AFE_CAL_REG_ADC_GAIN_TEMP_SENS, &gain_code))
    {
        PRINT("adi_AFE_ReadCalibrationRegister, gain");
    }
    if (ADI_AFE_SUCCESS != adi_AFE_WriteCalibrationRegister(hDevice, ADI_AFE_CAL_REG_ADC_GAIN_TIA, gain_code))
    {
        PRINT("adi_AFE_WriteCalibrationRegister, gain");
    }
    if (ADI_AFE_SUCCESS != adi_AFE_ReadCalibrationRegister(hDevice, ADI_AFE_CAL_REG_ADC_OFFSET_TEMP_SENS, &offset_code))
    {
        PRINT("adi_AFE_ReadCalibrationRegister, offset");
    }
    if (ADI_AFE_SUCCESS != adi_AFE_WriteCalibrationRegister(hDevice, ADI_AFE_CAL_REG_ADC_OFFSET_TIA, offset_code))
    {
        PRINT("adi_AFE_WriteCalibrationRegister, offset");
    }

    /* Update FCW in the sequence */
    seq_afe_poweritup[3] = SEQ_MMR_WRITE(REG_AFE_AFE_WG_FCW, FCW);
    /* Update sine amplitude in the sequence */
    seq_afe_poweritup[4] = SEQ_MMR_WRITE(REG_AFE_AFE_WG_AMPLITUDE, SINE_AMPLITUDE);

    /* Recalculate CRC in software for the AC measurement, because we changed   */
    /* FCW and sine amplitude settings.                                         */
    adi_AFE_EnableSoftwareCRC(hDevice, true);
    int16_t             dft_results[DFT_RESULTS_COUNT]     = {0};
    if (ADI_AFE_SUCCESS != adi_AFE_RunSequence(hDevice, seq_afe_poweritup, (uint16_t *)dft_results, DFT_RESULTS_COUNT))
    {
     PRINT("AFE PROBLEM!");
    }

}

void init_GPIO_ports(void) {

    // Enable all 4 multiplexer ports.
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetPullUpEnable (ADI_GPIO_PORT_1,ADI_GPIO_PIN_5, false))
    {
      PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
    }
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetOutputEnable(ADI_GPIO_PORT_1,ADI_GPIO_PIN_5, true))
    {
        PRINT("adi_GPIO_SetOutputEnable (1.5) FAILED ");
    }
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetInputEnable(ADI_GPIO_PORT_1,ADI_GPIO_PIN_5, true))
    {
      PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
    }


    if (ADI_GPIO_SUCCESS != adi_GPIO_SetPullUpEnable (ADI_GPIO_PORT_1,ADI_GPIO_PIN_11, false))
    {
      PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
    }
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetOutputEnable(ADI_GPIO_PORT_1,ADI_GPIO_PIN_11, true))
    {
        PRINT("adi_GPIO_SetOutputEnable (1.11) FAILED");
    }
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetInputEnable(ADI_GPIO_PORT_1,ADI_GPIO_PIN_11, true))
    {
      PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
    }


    if (ADI_GPIO_SUCCESS != adi_GPIO_SetPullUpEnable (ADI_GPIO_PORT_3,ADI_GPIO_PIN_12, false))
    {
      PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
    }
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetOutputEnable(ADI_GPIO_PORT_3,ADI_GPIO_PIN_12, true))
    {
        PRINT("adi_GPIO_SetOutputEnable (3.12) FAILED ");
    }
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetInputEnable(ADI_GPIO_PORT_3,ADI_GPIO_PIN_12, true))
    {
      PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
    }

    if (ADI_GPIO_SUCCESS != adi_GPIO_SetPullUpEnable (ADI_GPIO_PORT_2,ADI_GPIO_PIN_6, false))
    {
      PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
    }
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetOutputEnable(ADI_GPIO_PORT_2,ADI_GPIO_PIN_6, true))
    {
        PRINT("adi_GPIO_SetOutputEnable (2.6) FAILED");
    }
    if (ADI_GPIO_SUCCESS != adi_GPIO_SetInputEnable(ADI_GPIO_PORT_2,ADI_GPIO_PIN_6, true))
    {
      PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
    }

    PinMap m1_portpin;
    PinMap m2_portpin;
    PinMap m3_portpin;
    PinMap m4_portpin;
    char                porttest[MSG_MAXLEN_M3] = {0};
    sprintf(porttest, "%s:", "port test failure list: ");

    /* with error messages for every single  GPIO enable */
    for (int i=0;i<5;i++) {

        char    ptmp[50]={0};
        m1_portpin = m1_configuration[i]; // first one is a4,a3,a2,a1,a0.
        m2_portpin = m2_configuration[i]; // second one is
        m3_portpin = m3_configuration[i]; // third one is
        m4_portpin = m4_configuration[i]; // fourth one is

        if (ADI_GPIO_SUCCESS != adi_GPIO_SetPullUpEnable (m1_portpin.Port, m1_portpin.Pins, false)) {
          PRINT ("Problem with setting pull up enable");
        }
        if (ADI_GPIO_SUCCESS != adi_GPIO_SetOutputEnable(m1_portpin.Port, m1_portpin.Pins, true))
        {
          sprintf(ptmp,"%d . %d, ", m1_portpin.Port, m1_portpin.Pins);
          strcat(porttest,ptmp);
        }
        if (ADI_GPIO_SUCCESS != adi_GPIO_SetInputEnable(m1_portpin.Port, m1_portpin.Pins, true))
        {
          PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
        }

        if (ADI_GPIO_SUCCESS != adi_GPIO_SetPullUpEnable (m2_portpin.Port, m2_portpin.Pins, false)) {
          PRINT ("Problem with setting pull up enable");
        }
        if (ADI_GPIO_SUCCESS != adi_GPIO_SetOutputEnable(m2_portpin.Port, m2_portpin.Pins, true))
        {
          sprintf(ptmp,"%d . %d, ", m2_portpin.Port, m2_portpin.Pins);
          strcat(porttest,ptmp);
        }
        if (ADI_GPIO_SUCCESS != adi_GPIO_SetInputEnable(m2_portpin.Port, m2_portpin.Pins, true))
        {
          PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
        }

        if (ADI_GPIO_SUCCESS != adi_GPIO_SetPullUpEnable (m3_portpin.Port, m3_portpin.Pins, false)) {
          PRINT ("Problem with setting pull up enable");
        }
        if (ADI_GPIO_SUCCESS != adi_GPIO_SetOutputEnable(m3_portpin.Port, m3_portpin.Pins, true))
        {
          sprintf(ptmp,"%d . %d, ", m3_portpin.Port, m3_portpin.Pins);
          strcat(porttest,ptmp);
        }
                if (ADI_GPIO_SUCCESS != adi_GPIO_SetInputEnable(m3_portpin.Port, m3_portpin.Pins, true))
        {
          PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
        }

        if (ADI_GPIO_SUCCESS != adi_GPIO_SetPullUpEnable (m4_portpin.Port, m4_portpin.Pins, false)) {
          PRINT ("Problem with setting pull up enable");
        }
        if (ADI_GPIO_SUCCESS != adi_GPIO_SetOutputEnable(m4_portpin.Port, m4_portpin.Pins, true))
        {
          sprintf(ptmp,"%d . %d, ", m4_portpin.Port, m4_portpin.Pins);
          strcat(porttest,ptmp);
        }
        if (ADI_GPIO_SUCCESS != adi_GPIO_SetInputEnable(m4_portpin.Port, m4_portpin.Pins, true))
        {
          PRINT("adi_GPIO_SetInputEnable (led_DISPLAY)");
        }

     }
     //PRINT(porttest);
}


/******************************************************************************
    Serial commands are lines: a letter, optional arguments, then '\n' ('\r'
    is ignored). cmd_poll() moves the bytes waiting in the UART driver's RX
    ring into cmd_line without blocking, and returns true once cmd_line holds
    a complete command. A line longer than CMD_LINE_MAX - 1 characters is
    dropped whole. Anything still in the ring is left for the next call.
*****************************************************************************/
static _Bool cmd_poll(void) {
    uint8_t c;
    int16_t one;

    while (adi_UART_GetNumRxBytes(hUartDevice) > 0) {
        one = 1;
        if (ADI_UART_SUCCESS != adi_UART_BufRx(hUartDevice, &c, &one)) {
            return false;
        }
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            _Bool ok = (!cmd_overflow) && (cmd_len > 0);
            cmd_line[cmd_len] = '\0';
            cmd_len = 0;
            cmd_overflow = false;
            if (ok) {
                return true;
            }
            continue;
        }
        if (cmd_len < CMD_LINE_MAX - 1) {
            cmd_line[cmd_len++] = (char)c;
        }
        else {
            cmd_overflow = true;
        }
    }
    return false;
}

/* Wait until everything queued for transmission has left the UART. Unlike   */
/* adi_UART_BufFlush this keeps received bytes, so a command that arrives    */
/* during a frame is still there when the frame ends.                        */
static void uart_tx_wait(void) {
    while (!(pADI_UART->COMLSR & COMLSR_TEMT))
        ;
}

/* Print a string of any length: adi_UART_BufTx refuses more than            */
/* TX_BUFFER_SIZE bytes in one call.                                         */
static void print_long(const char *s) {
    char    part[TX_CHUNK + 1];
    size_t  left = strlen(s);

    while (left) {
        size_t k = (left > TX_CHUNK) ? TX_CHUNK : left;
        memcpy(part, s, k);
        part[k] = '\0';
        PRINT(part);
        s    += k;
        left -= k;
    }
}

/* Send the collected frame text (fw 2.14.0). Waits only if the transmit    */
/* ring is still too full, which at the defaults it never is.               */
static void frame_flush(void) {
    if (frame_len) {
        int16_t size = (int16_t)frame_len;
        adi_UART_BufTx(hUartDevice, frame_txt, &size);
        frame_len = 0;
    }
}

/* Add text to the frame; sends what is collected first if it would not fit */
static void frame_put(const char *s) {
    size_t k = strlen(s);
    if (frame_len + k > FRAME_TXT_MAX) {
        frame_flush();
    }
    if (k > FRAME_TXT_MAX) {          /* never at the imaging lines' sizes */
        print_long(s);
        return;
    }
    memcpy(&frame_txt[frame_len], s, k);
    frame_len += (uint16_t)k;
}

/* Number of measurements per frame for 8, 16 or 32 electrodes */
static uint32_t measures_for(uint32_t n_el) {
    return (n_el == 8)  ? NO_MEASURES_8_OPPOSITION  :
           (n_el == 16) ? NO_MEASURES_16_OPPOSITION :
           (n_el == 32) ? NO_MEASURES_32_OPPOSITION : 0;
}

/* Electrode entry {A+, A-, V+, V-} for a measurement index, as imaging uses */
static const int16_t *electrode_entry(uint32_t n_el, uint32_t index) {
    if (n_el == 8) {
        return electrode_configuration_8_opposition[index];
    }
    if (n_el == 16) {
        return electrode_configuration_16_opposition[index];
    }
    return electrode_configuration_32_opposition[index];
}

/******************************************************************************
    Set the four ADG732 address lines for one electrode entry e = {A+, A-, V+, V-}.

    Which address lines reach which mux (fw 2.16.0, checked against the
    board): m1 switches the excitation (AFE8), m2 the current return to the
    TIA (AFE7), m4 and m3 the two in-amp inputs. So A+ -> m1, A- -> m2,
    V+ -> m4, V- -> m3. Up to fw 2.15.0 the firmware used A+ -> m3,
    A- -> m1, V- -> m2, so an entry {A+, A-, V+, V-} drove current from A-
    into V- and measured V+ against A+.

    The 20 address pins sit on ports 1, 2 and 3. They are gathered into one
    set mask and one clear mask per port and written straight to GPSET and
    GPCLR (fw 2.7.3), instead of 20 driver calls. Pin k of a mux's
    configuration (A4 first) takes bit 4-k of the electrode number, which is
    what truth_table[] holds. The masks for every mux and electrode number
    are worked out once into mux_mask (1.5 KB in RAM1), so a switch is 24
    loads and six stores.
*****************************************************************************/
/* [mux A+,A-,V+,V-][electrode 0-31][set1, clr1, set2, clr2, set3, clr3] */
static uint16_t mux_mask[4][32][6] __attribute__((section(".volatile_ram"), aligned(4)));
static _Bool    mux_mask_ok;

static void mux_mask_build(void) {
    static const PinMap *const cfg[4] = {
        m1_configuration,   /* A+: excitation, AFE8 */
        m2_configuration,   /* A-: current return, AFE7 (TIA) */
        m4_configuration,   /* V+: in-amp input */
        m3_configuration,   /* V-: in-amp input */
    };
    for (uint32_t r = 0; r < 4; r++) {
        for (uint32_t el = 0; el < 32; el++) {
            uint16_t *m = mux_mask[r][el];
            for (int q = 0; q < 6; q++) m[q] = 0;
            for (int k = 0; k < 5; k++) {
                const PinMap pm   = cfg[r][k];
                const int    port = (pm.Port == ADI_GPIO_PORT_1) ? 0 : (pm.Port == ADI_GPIO_PORT_2) ? 2 : 4;
                const int    high = (el >> (4 - k)) & 1u;
                m[port + (high ? 0 : 1)] |= (uint16_t)pm.Pins;
            }
        }
    }
    mux_mask_ok = true;
}

static void set_electrodes(const int16_t *e) {
    if (!mux_mask_ok) {
        mux_mask_build();
    }
    const uint16_t *a = mux_mask[0][e[0] & 31], *b = mux_mask[1][e[1] & 31];
    const uint16_t *c = mux_mask[2][e[2] & 31], *d = mux_mask[3][e[3] & 31];
    pADI_GPIO1->GPSET = a[0] | b[0] | c[0] | d[0];
    pADI_GPIO1->GPCLR = a[1] | b[1] | c[1] | d[1];
    pADI_GPIO2->GPSET = a[2] | b[2] | c[2] | d[2];
    pADI_GPIO2->GPCLR = a[3] | b[3] | c[3] | d[3];
    pADI_GPIO3->GPSET = a[4] | b[4] | c[4] | d[4];
    pADI_GPIO3->GPCLR = a[5] | b[5] | c[5] | d[5];
}

/* Raw capture sequence: the imaging measurement's settings, with the DFT off */
/* and the ADC converting long enough to fill the DMA. Entries marked *       */
/* are patched by raw_capture(). The CRC is computed in software (enabled in  */
/* init_mode_tetramux), so the header only needs the command count.           */
static uint32_t seq_raw[] = {
    9 << 16,      /* command count                                                        */
    0x86007788,   /* DMUX_STATE = 8, PMUX_STATE = 8, NMUX_STATE = 7, TMUX_STATE = 7         */
    0xA0000208,   /* * AFE_ADC_CFG: AN_A (0xA0000208) or TIA (0xA0000002)                   */
    0x00000001,   /* * wait w: between the electrode switch and the first sample            */
    0x80024EF0,   /* AFE_CFG: WAVEGEN_EN = 1 (normally already on)                          */
    0x80024FF0,   /* AFE_CFG: ADC_CONV_EN = 1, DFT_EN = 0                                   */
    0x00000000,   /* * wait (n + 32) samples                                                */
    0x80024EF0,   /* AFE_CFG: ADC_CONV_EN = 0, WAVEGEN stays on                             */
    0x86007788,   /* DMUX_STATE = 8, PMUX_STATE = 8, NMUX_STATE = 7, TMUX_STATE = 7         */
    0x82000002,   /* AFE_SEQ_CFG: SEQ_EN = 0                                                */
};

/* Four electrode numbers 0-31, "a,b,c,d", for r el= and pre=. Advances *pp. */
static _Bool parse_el4(const char **pp, int16_t *out) {
    const char *p = *pp;
    for (int q = 0; q < 4; q++) {
        char         *end;
        unsigned long v = strtoul(p, &end, 10);
        if (end == p || v > 31 || (q < 3 && *end != ',')) {
            return false;
        }
        out[q] = (int16_t)v;
        p = (q < 3) ? end + 1 : end;
    }
    *pp = p;
    return true;
}

/******************************************************************************
    'r': raw ADC capture, in the imaging modes c, d and e, and in raw capture
    mode h (fw 2.8.0). In c, d and e it runs after the current frame and
    imaging carries on. In h nothing else runs: it answers at once, and the
    muxes stay on its electrodes afterwards with the excitation on, so a
    scope can look at that setting for as long as needed. In h, i indexes
    the 32-electrode table; el= is the usual way to choose.

        r [i=<index>] [ch=v|i|b|cal] [n=<samples>] [w=<us>] [el=A+,A-,V+,V-] [adc=<cfg>]
          [pre=A+,A-,V+,V-] [pw=<us>] [f=<Hz>]

    i   measurement index in the mode's electrode table (default 0)
    el  electrodes 0-31 in place of entry i, e.g. el=0,16,14,14 puts both
        in-amp inputs on one electrode (noise test: no difference signal)
    adc ADC input for the capture, the low bits of AFE_ADC_CFG: MUX_SEL
        (bits 0-4) and GAIN_OFFS_SEL (bits 8-9), decimal or 0x hex. 0x21C is
        the AUX path's offset-calibration input (shorted), the ADC's own
        noise; 0x208 is AN_A. Overrides ch (not with ch=b).
    pre electrodes to hold for pw microseconds (default 2000, at most 1 s)
        just before switching to the capture's own (fw 2.7.4): tests whether
        a reading depends on where the muxes were before
    ch  v: AN_A, the voltage pair after the in-amp (default)
        i: TIA, the drive current
        b: one imaging measurement (TIA block then AN_A block)
        cal: the drive through the on-board RCAL at a small known voltage
           (fw 2.11.0), no electrodes; prints BIS_N TIA samples and the
           calibration. ch=i and ch=b make one first when the frequency
           has changed, and their header gives the drive current, i_ua=
           (peak, microamperes).
    n   number of samples at 160 kSPS, 1 to 2048 (default 1024)
    f   drive frequency in Hz, 100 to 79000, mode h only (fw 2.9.2). It
        stays until the next f= or until h is left (every other mode drives
        at the imaging frequency, 'm f=', 25 kHz by default). The header's
        f= gives the frequency used. Not with ch=b, which always measures as
        imaging does, at the imaging frequency (fw 2.10.0).
    w   microseconds from switching the electrodes to the first sample
        (default 0, which shows the settling after a mux switch)

    Prints two lines, then imaging carries on:
        #RAW fw=2.1.0 mode=d i=0 el=0,8,1,9 ch=AN_A fs=160000 f=25000 n=1024 w=0 gain=1.494
        #RAWDATA -12,431,...       (n signed codes: raw ADC code - 0x8000)
    el is A+,A-,V+,V- (0-based). For ch=TIA the header gives rtia= instead of gain=.
    Errors print one '#ERR raw ...' line. Neither line contains ':', so
    imaging parsers ignore them.
*****************************************************************************/
static void raw_capture(int16_t mode, const char *args) {
    static const char letters[] = "?abcdefgh";
    uint32_t    n_el  = (mode == 3) ? 8 : (mode == 4) ? 16 : (mode == 5 || mode == 8) ? 32 : 0;
    uint32_t    index = 0, n = 1024, w = 0, adc = 0, pw = 2000;
    _Bool       tia   = false, both = false, own_el = false, own_pre = false, cal = false;
    int16_t     el[4], pre[4];
    char        line[TX_CHUNK + 16];
    const char *p = args;
    uint32_t    f_new = 0;

    if (!n_el) {
        PRINT("#ERR raw needs an imaging mode (c, d or e) or raw capture mode h\r\n");
        return;
    }

    /* key=value arguments separated by spaces */
    while (*p) {
        char *end;
        if (*p == ' ') {
            p++;
            continue;
        }
        if (p[0] == 'c' && p[1] == 'h' && p[2] == '=') {
            if (p[3] == 'c' && p[4] == 'a' && p[5] == 'l') {
                cal = true;
                p += 6;
                continue;
            }
            if      (p[3] == 'i') tia = true;
            else if (p[3] == 'v') tia = false;
            else if (p[3] == 'b') both = true;
            else { PRINT("#ERR raw ch must be v, i, b or cal\r\n"); return; }
            p += 4;
            continue;
        }
        if ((p[0] == 'e' && p[1] == 'l' && p[2] == '=') ||
            (p[0] == 'p' && p[1] == 'r' && p[2] == 'e' && p[3] == '=')) {
            _Bool is_pre = (p[0] == 'p');
            p += is_pre ? 4 : 3;
            if (!parse_el4(&p, is_pre ? pre : el)) {
                PRINT("#ERR raw el and pre are four electrodes 0-31: el=A+,A-,V+,V-\r\n");
                return;
            }
            if (is_pre) own_pre = true; else own_el = true;
            continue;
        }
        if (p[0] == 'p' && p[1] == 'w' && p[2] == '=') {
            unsigned long v = strtoul(p + 3, &end, 10);
            if (end == p + 3 || v > 1000000) { PRINT("#ERR raw pw must be 0 to 1000000\r\n"); return; }
            pw = v;
            p = end;
            continue;
        }
        if (p[0] == 'a' && p[1] == 'd' && p[2] == 'c' && p[3] == '=') {
            unsigned long v = strtoul(p + 4, &end, 0);
            if (end == p + 4 || (v & ~0x31FUL) || (v & 0x1F) == 0) {
                PRINT("#ERR raw adc is MUX_SEL 1-31 plus GAIN_OFFS_SEL<<8\r\n");
                return;
            }
            adc = v;
            p = end;
            continue;
        }
        if (p[0] == 'f' && p[1] == '=') {
            unsigned long v = strtoul(p + 2, &end, 10);
            if (end == p + 2 || v < 100 || v > 79000) { PRINT("#ERR raw f must be 100 to 79000\r\n"); return; }
            if (mode != 8) { PRINT("#ERR raw f= needs raw capture mode h\r\n"); return; }
            f_new = v;
            p = end;
            continue;
        }
        if ((p[0] == 'i' || p[0] == 'n' || p[0] == 'w') && p[1] == '=') {
            unsigned long v = strtoul(p + 2, &end, 10);
            if (end == p + 2) { PRINT("#ERR raw bad number\r\n"); return; }
            if      (p[0] == 'i') index = v;
            else if (p[0] == 'n') n = v;
            else                  w = v;
            p = end;
            continue;
        }
        PRINT("#ERR raw arguments are i=, ch=, n=, w=, el=, adc=, pre=, pw=, f=\r\n");
        return;
    }
    if (index >= measures_for(n_el)) { PRINT("#ERR raw i out of range\r\n"); return; }
    if (n < 1 || n > RAW_MAX_SAMPLES) { PRINT("#ERR raw n must be 1 to 2048\r\n"); return; }
    if (w > 1000000)                  { PRINT("#ERR raw w must be at most 1000000\r\n"); return; }

    const int16_t *e = own_el ? el : electrode_entry(n_el, index);

    if (both && f_new) {
        PRINT("#ERR raw ch=b measures at the imaging frequency (m f=), not f=\r\n");
        return;
    }
    if (cal && (both || adc || own_el || own_pre)) {
        PRINT("#ERR raw ch=cal takes only f=\r\n");
        return;
    }
    if (mode != 8 || both) {            /* imaging drive and tables, as a frame has them */
        meas_drive_ready();
        raw_f_hz = meas_f_hz;
    }
    if (f_new && f_new != raw_f_hz) {   /* restart the drive at f_new and let it settle */
        wavegen_set(f_new);
        raw_f_hz = f_new;
    }

    /* Data FIFO to raw ADC codes, and two DMA cycles of up to 1024 samples */
    uint32_t src = (pADI_AFE->AFE_FIFO_CFG & BITM_AFE_AFE_FIFO_CFG_DATA_FIFO_SOURCE_SEL)
                   >> BITP_AFE_AFE_FIFO_CFG_DATA_FIFO_SOURCE_SEL;
    adi_AFE_SetDataFifoSource(hDevice, ADI_AFE_DATA_FIFO_SOURCE_ADC);
    adi_AFE_SetDmaRxBufferMaxSize(hDevice, 1024, 1024);

    /* fw 2.11.0: the drive-current calibration, for ch=cal, and before ch=i */
    /* or ch=b when there is none at this frequency yet                      */
    _Bool cal_ok = (cal_f_hz == raw_f_hz);
    if (cal || ((tia || both) && !adc && !cal_ok)) {
        cal_ok = cal_run(raw_f_hz);
        if (both) {
            meas_window_build();                /* cal_run used meas_wcs */
        }
    }
    if (cal) {
        adi_AFE_SetDmaRxBufferMaxSize(hDevice, 1024, 0);
        adi_AFE_SetDataFifoSource(hDevice, (ADI_AFE_DATA_FIFO_SOURCE_TYPE)src);
        if (!cal_ok) {
            sprintf(line, "#ERR raw calibration failed (peak %ld codes)\r\n", (long)cal_peak);
            PRINT(line);
            return;
        }
        char hdr[200], v1[16], v2[16], v3[16];
        fmt_milli(v1, (float)CAL_X_CODE * (float)DAC_LSB_SIZE);
        fmt_milli(v2, cal_current_ua(cal_tia));
        fmt_milli(v3, cal_current_ua(1000.0f));
        sprintf(hdr, "#RAW fw=%s mode=%c i=0 el=-1,-1,-1,-1 ch=RCAL fs=%d f=%d n=%d w=%d "
                     "rcal=%d vcal_mv=%s tia=%ld peak=%ld i_ua=%s ua_per_kcode=%s\r\n",
                FW_VERSION, letters[mode], RAW_FS, (int)raw_f_hz, BIS_N, CAL_W_US,
                RCAL, v1, (long)(cal_tia + 0.5f), (long)cal_peak, v2, v3);
        print_long(hdr);
        n = BIS_N;
        memmove(raw_buf, &raw_buf[BIS_K], BIS_N * sizeof raw_buf[0]);
    }
    else {

    if (own_pre) {                              /* history test: hold pre first */
        set_electrodes(pre);
        const uint32_t t0 = DWT->CYCCNT;
        while (DWT->CYCCNT - t0 < pw * 16) { }
    }
    set_electrodes(e);
    ADI_AFE_RESULT_TYPE res = ADI_AFE_SUCCESS;
    meas_layout_t       lay = { 0, 0, 0 };
    if (both) {
        /* the imaging measurement itself, with the current 'm' settings */
        res = meas_run(raw_buf, &lay) ? ADI_AFE_SUCCESS : ADI_AFE_ERR_SEQ_CHECK;
        n   = lay.total;
        w   = meas_s_us;
    }
    else {
        seq_raw[2] = adc ? (0xA0000000 | adc) : tia ? 0xA0000002 : 0xA0000208;
        seq_raw[3] = w ? (w * 16) : 1;
        seq_raw[6] = (n + 32) * RAW_CLKS_PER_SMP;
        res = adi_AFE_RunSequence(hDevice, seq_raw, raw_buf, n);
    }

    adi_AFE_SetDmaRxBufferMaxSize(hDevice, 1024, 0);
    adi_AFE_SetDataFifoSource(hDevice, (ADI_AFE_DATA_FIFO_SOURCE_TYPE)src);

    if (ADI_AFE_SUCCESS != res) {
        sprintf(line, "#ERR raw sequence failed (%d)\r\n", (int)res);
        PRINT(line);
        return;
    }

    /* drive current amplitude, uA peak (fw 2.11.0) */
    char iua[24] = "";
    if ((tia || both) && !adc && cal_ok) {
        float amp;
        if (both) {
            float pw_i = (meas_win == 0) ? meas_power(&raw_buf[lay.i0], meas_ni)
                       : meas_power_win(&raw_buf[lay.i0], meas_ni, &meas_wcs[0], &meas_wc_i, meas_win == 2);
            amp = 2.0f * sqrtf(pw_i) / 32767.0f;
        }
        else {
            meas_wconst_t wc;
            tone_window_build(raw_f_hz, n, &wc);
            amp = 2.0f * sqrtf(meas_power_win(raw_buf, n, meas_wcs, &wc, true)) / 32767.0f;
            meas_wtab_ni = 0;
            meas_wtab_nv = 0;
        }
        strcpy(iua, " i_ua=");
        fmt_milli(iua + 6, cal_current_ua(amp));
    }

    char hdr[200];
    int  k = sprintf(hdr, "#RAW fw=%s mode=%c i=%lu el=%d,%d,%d,%d ch=%s fs=%d f=%d n=%lu w=%lu ",
                     FW_VERSION, letters[mode], (unsigned long)index, e[0], e[1], e[2], e[3],
                     both ? "TIA+AN_A" : adc ? "ADC" : tia ? "TIA" : "AN_A", RAW_FS, (int)raw_f_hz, (unsigned long)n, (unsigned long)w);
    if (both) {
        sprintf(hdr + k, "i0=%lu ni=%lu v0=%lu nv=%lu rtia=%d gain=%u.%03u%s\r\n",
                (unsigned long)lay.i0, (unsigned long)meas_ni, (unsigned long)lay.v0,
                (unsigned long)meas_nv, RTIA, (unsigned)(INST_AMP_GAIN * 1000 + 0.5) / 1000,
                (unsigned)(INST_AMP_GAIN * 1000 + 0.5) % 1000, iua);
    }
    else if (adc) {
        sprintf(hdr + k, "adc=0x%03lx\r\n", (unsigned long)adc);
    }
    else if (tia) {
        sprintf(hdr + k, "rtia=%d%s\r\n", RTIA, iua);
    }
    else {
        unsigned g = (unsigned)(INST_AMP_GAIN * 1000 + 0.5);
        sprintf(hdr + k, "gain=%u.%03u\r\n", g / 1000, g % 1000);
    }
    print_long(hdr);
    }   /* not ch=cal */

    /* Data: one line, sent in pieces that fit the TX buffer */
    int len = sprintf(line, "#RAWDATA ");
    for (uint32_t s = 0; s < n; s++) {
        len += sprintf(line + len, (s + 1 < n) ? "%d," : "%d\r\n", (int)raw_buf[s] - 0x8000);
        if (len > TX_CHUNK - 10 || s + 1 == n) {
            PRINT(line);
            len = 0;
            line[0] = '\0';
        }
    }
}

/* AN_A settling samples after the input switch, from 'm a=' (rounded up) */
static uint32_t meas_ga(uint32_t a_us) {
    return (a_us * (RAW_FS / 1000) + 999) / 1000;
}

/* Samples one measurement converts into the DMA buffer */
static uint32_t meas_total(uint32_t ni, uint32_t nv, uint32_t a_us,
                           uint32_t k, uint32_t g, uint32_t j) {
    return k + ni + g + meas_ga(a_us) + j + nv;
}

/* Sequencer CRC-8 (polynomial 0x07, start 0x01) over the commands, as the  */
/* AFE computes it and as afe.c's software CRC does, bit by bit. About 20 us */
/* per command, so it runs only when the sequence changes.                   */
static uint8_t seq_crc8(const uint32_t *cmd, uint32_t count) {
    uint8_t crc = 0x01;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t d = cmd[i];
        for (int b = 0; b < 32; b++) {
            crc = (((d >> 24) ^ crc) & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
            d <<= 1;
        }
    }
    return crc;
}

/* One imaging measurement (fw 2.3.2): entries marked * are patched by meas_run. */
/* The low byte of the header is the CRC, which meas_run fills in.              */
static uint32_t seq_meas[] = {
    11 << 16,     /* command count, CRC                                                   */
    0x86007788,   /* DMUX_STATE = 8, PMUX_STATE = 8, NMUX_STATE = 7, TMUX_STATE = 7         */
    0xA0000002,   /* AFE_ADC_CFG: TIA                                                       */
    0x00000001,   /* * wait s: electrode switch to the ADC start                            */
    0x80024EF0,   /* AFE_CFG: WAVEGEN_EN = 1 (normally already on)                          */
    0x80024FF0,   /* AFE_CFG: ADC_CONV_EN = 1, DFT_EN = 0                                   */
    0x00000000,   /* * wait (k + ni + g) samples on TIA                                     */
    0xA0000208,   /* AFE_ADC_CFG: AN_A; the ADC keeps converting                            */
    0x00000000,   /* * wait (a + j + nv + e spare) samples on AN_A                          */
    0x80024EF0,   /* AFE_CFG: ADC_CONV_EN = 0, WAVEGEN stays on                             */
    0x86007788,   /* DMUX_STATE = 8, PMUX_STATE = 8, NMUX_STATE = 7, TMUX_STATE = 7         */
    0x82000002,   /* AFE_SEQ_CFG: SEQ_EN = 0                                                */
};

/******************************************************************************
    Run one imaging measurement on the electrodes already set: TIA samples,
    then AN_A samples, in one sequence and one DMA buffer (raw_buf).
    lay gives where each block starts and the samples converted in all.
    The e spare samples at the end only make sure the DMA count is reached;
    the DMA ignores them.
*****************************************************************************/
static _Bool meas_run(uint16_t *buf, meas_layout_t *lay) {
    uint32_t ga = meas_ga(meas_a_us);

    lay->i0    = meas_k;
    lay->v0    = meas_k + meas_ni + meas_g + ga + meas_j;
    lay->total = lay->v0 + meas_nv;

    uint32_t w3 = meas_s_us ? (meas_s_us * 16) : 1;
    uint32_t w6 = (meas_k + meas_ni + meas_g) * RAW_CLKS_PER_SMP;
    uint32_t w8 = (ga + meas_j + meas_nv + meas_e) * RAW_CLKS_PER_SMP;
    if ((seq_meas[0] & 0xFF) == 0 || w3 != seq_meas[3] || w6 != seq_meas[6] || w8 != seq_meas[8]) {
        /* the settings changed: patch the sequence and put its CRC in the  */
        /* header, so imaging frames can run with the software CRC off      */
        seq_meas[3] = w3;
        seq_meas[6] = w6;
        seq_meas[8] = w8;
        seq_meas[0] = (seq_meas[0] & 0xFFFF0000) | seq_crc8(&seq_meas[1], seq_meas[0] >> 16);
    }

    return ADI_AFE_SUCCESS == adi_AFE_RunSequence(hDevice, seq_meas, buf, lay->total);
}

/******************************************************************************
    Wait for a measurement started by meas_run in non-blocking mode, then stop
    the sequencer and check the CRC and command count, as adi_AFE_RunSequence
    does in blocking mode. Gives up after 200 ms.

    If next is given, the muxes switch to those electrodes as soon as the DMA
    has the last sample this measurement needs (fw 2.7.3): the rest of the
    sequence only converts the e spare samples, so the switch costs no time.
    *switched tells the caller whether that happened.
*****************************************************************************/
static _Bool meas_finish(const int16_t *next, _Bool *switched) {
    const uint32_t t0  = DWT->CYCCNT;
    bool_t         dma = false, fin = false;

    while (!(dma && fin)) {
        adi_AFE_GetRxDmaComplete(hDevice, &dma);
        if (dma && next && !*switched) {
            set_electrodes(next);
            *switched = true;
        }
        adi_AFE_GetSeqFinished(hDevice, &fin);
        if (DWT->CYCCNT - t0 > 16000000 / 5) {
            adi_AFE_SeqAbort(hDevice);
            adi_AFE_SetSeqState(hDevice, ADI_AFE_SEQ_STATE_IDLE);
            return false;
        }
    }
    _Bool ok = (ADI_AFE_SUCCESS == adi_AFE_SeqStop(hDevice)) &&
               (ADI_AFE_SUCCESS == adi_AFE_SeqCheck(hDevice, seq_meas));
    adi_AFE_SetSeqState(hDevice, ADI_AFE_SEQ_STATE_IDLE);
    return ok;
}

/******************************************************************************
    Power at the imaging frequency of n raw ADC samples (n a multiple of 32).

    The cos/sin table repeats every 32 samples, so the samples are first
    summed per table position (one add each), then correlated once: 64
    multiplies per block instead of 2 per sample. n is a whole number of
    table periods, so the ADC offset cancels and no window is needed.

    Returns |sum x[k] * exp(-j*2*pi*c*k/32), c = f / 5 kHz, / n|^2 in Q15-scaled ADC codes. Only
    the ratio of two powers is used, so the scale doesn't matter.
*****************************************************************************/
__attribute__((optimize("O2")))
static float meas_power(const uint16_t *x, uint32_t n) {
    int32_t fold[MEAS_PERIOD] = { 0 };          /* at most 63 samples per entry */

    for (uint32_t k = 0; k < n; k += MEAS_PERIOD) {
        for (uint32_t j = 0; j < MEAS_PERIOD; j++) {
            fold[j] += x[k + j];
        }
    }
    int64_t re = 0, im = 0;
    int32_t off = (int32_t)(n / MEAS_PERIOD) * 0x8000;   /* raw codes are offset binary */
    for (uint32_t j = 0; j < MEAS_PERIOD; j++) {
        int32_t v = fold[j] - off;
        re += (int64_t)v * meas_cos[j];
        im += (int64_t)v * meas_sin[j];
    }
    float fr = (float)re / (float)n, fi = (float)im / (float)n;
    return fr * fr + fi * fi;
}

/******************************************************************************
    Build the window x DFT tables and their constants for the current i and
    v (fw 2.4.0; combined tables from 2.7.0). Runs only when they changed:
    about 2000 cosf calls. The constants come from the rounded table itself,
    so the baseline removal stays exact; the rounding changes values by at
    most 0.0012 % (checked offline on saved raw captures).
*****************************************************************************/
static void meas_window_one(int16_t *t, uint32_t n, meas_wconst_t *c) {
    double wsum = 0.0, k0c = 0.0, k0s = 0.0, k1c = 0.0, k1s = 0.0;
    double kc   = 0.5 * (double)(n - 1);
    for (uint32_t k = 0; k < n; k++) {
        float   h  = 0.5f - 0.5f * cosf(6.2831853f * (float)k / (float)n);
        int32_t q  = (int32_t)(h * 32767.0f + 0.5f);
        int32_t wc = (q * meas_cos[k % MEAS_PERIOD] + 16384) >> 15;
        int32_t ws = (q * meas_sin[k % MEAS_PERIOD] + 16384) >> 15;
        t[2 * k]     = (int16_t)wc;
        t[2 * k + 1] = (int16_t)ws;
        wsum += q / 32768.0;
        k0c  += wc;
        k0s  += ws;
        k1c  += ((double)k - kc) * wc;              /* about the block centre */
        k1s  += ((double)k - kc) * ws;
    }
    /* Baseline x = a + b (k - kc): a = s0 / n, b = (d / 2) / skk, with     */
    /* d = 2 sum (k - kc) x from meas_power_win; its effect on the DFT is   */
    /* a k0 + b k1, so re -= pc s0 + qc d (and the same for im).            */
    double skk = (double)n * ((double)n * n - 1.0) / 12.0;    /* sum (k - kc)^2 */
    c->pc     = (float)(k0c / n);
    c->ps     = (float)(k0s / n);
    c->qc     = (float)(k1c / (2.0 * skk));
    c->qs     = (float)(k1s / (2.0 * skk));
    c->inv_w2 = (float)(1.0 / (wsum * wsum));
}

/* cos / -sin tables for the imaging frequency (fw 2.10.0). A new frequency */
/* also makes the window tables, which are built from these, out of date.   */
static void meas_table_build(void) {
    if (meas_tab_f == meas_f_hz) {
        return;
    }
    const uint32_t c = meas_f_hz / MEAS_F_STEP;
    for (uint32_t k = 0; k < MEAS_PERIOD; k++) {
        double a = 6.283185307179586 * (double)((c * k) % MEAS_PERIOD) / MEAS_PERIOD;
        meas_cos[k] = (int16_t)lround(32767.0 * cos(a));
        meas_sin[k] = (int16_t)lround(-32767.0 * sin(a));
    }
    meas_tab_f   = meas_f_hz;
    meas_wtab_ni = 0;
    meas_wtab_nv = 0;
}

static void meas_window_build(void) {
    meas_table_build();
    if (meas_wtab_ni == meas_ni && meas_wtab_nv == meas_nv) {
        return;
    }
    meas_window_one(&meas_wcs[0], meas_ni, &meas_wc_i);
    meas_window_one(&meas_wcs[2 * meas_ni], meas_nv, &meas_wc_v);
    meas_wtab_ni = meas_ni;
    meas_wtab_nv = meas_nv;
}

/******************************************************************************
    Power at the imaging frequency of n raw ADC samples through a Hann
    window, normalised by the window's sum so that it matches meas_power for
    a steady tone. t holds n pairs {w*cos, w*sin} (meas_window_one). With
    detrend, the block's least-squares straight line is removed first; that
    is done exactly through the window constants in c, so the sample loop
    only keeps a running sum and the sum of running sums:
        sum k*x[k] = n * sum x - sum over k of (x[0] + ... + x[k])
    fw 2.7.0: two multiply-adds per sample (was four multiplies and a 64-bit
    k*x), and the baseline step in a few float operations from precomputed
    factors (was about 0.4 ms of software double arithmetic per call).
*****************************************************************************/
__attribute__((optimize("O2")))
static float meas_power_win(const uint16_t *x, uint32_t n, const int16_t *t,
                            const meas_wconst_t *c, _Bool detrend) {
    int64_t re = 0, im = 0, p = 0;
    int32_t s = 0;                                  /* |s| < 2048 * 2^15 = 2^26 */

    for (uint32_t k = 0; k < n; k++) {
        int32_t v = (int32_t)x[k] - 0x8000;
        re += (int64_t)v * t[0];                    /* |v * t| < 2^30 */
        im += (int64_t)v * t[1];
        t  += 2;
        s  += v;
        p  += s;
    }
    float fr = (float)re, fi = (float)im;
    if (detrend) {
        /* d = 2 sum (k - kc) x = 2 (n s - p) - (n - 1) s, exact in 64 bits, */
        /* so the float terms below don't cancel                             */
        float s0 = (float)s;
        float d  = (float)((int64_t)(n + 1) * s - 2 * p);
        fr -= c->pc * s0 + c->qc * d;
        fi -= c->ps * s0 + c->qs * d;
    }
    return (fr * fr + fi * fi) * c->inv_w2;
}

/******************************************************************************
    Time series and spectroscopy helpers (fw 2.9.0)
*****************************************************************************/
/* Data FIFO to raw ADC codes, and two DMA cycles of up to 1024 samples.      */
/* Returns the FIFO source that raw_fifo_end puts back.                       */
static uint32_t raw_fifo_begin(void) {
    uint32_t src = (pADI_AFE->AFE_FIFO_CFG & BITM_AFE_AFE_FIFO_CFG_DATA_FIFO_SOURCE_SEL)
                   >> BITP_AFE_AFE_FIFO_CFG_DATA_FIFO_SOURCE_SEL;
    adi_AFE_SetDataFifoSource(hDevice, ADI_AFE_DATA_FIFO_SOURCE_ADC);
    adi_AFE_SetDmaRxBufferMaxSize(hDevice, 1024, 1024);
    return src;
}

static void raw_fifo_end(uint32_t src) {
    adi_AFE_SetDmaRxBufferMaxSize(hDevice, 1024, 0);
    adi_AFE_SetDataFifoSource(hDevice, (ADI_AFE_DATA_FIFO_SOURCE_TYPE)src);
}

/* |V| / |I| of one imaging measurement in buf (meas_run), with the imaging */
/* DFT and window, as an imaging frame computes it                          */
static float meas_ratio(const uint16_t *buf, const meas_layout_t *lay) {
    float pow_i, pow_v;
    if (meas_win == 0) {
        pow_i = meas_power(&buf[lay->i0], meas_ni);
        pow_v = meas_power(&buf[lay->v0], meas_nv);
    }
    else {
        pow_i = meas_power_win(&buf[lay->i0], meas_ni, &meas_wcs[0], &meas_wc_i, meas_win == 2);
        pow_v = meas_power_win(&buf[lay->v0], meas_nv, &meas_wcs[2 * meas_ni], &meas_wc_v, meas_win == 2);
    }
    return (pow_i > 0.0f) ? sqrtf(pow_v / pow_i) : 0.0f;
}

/* Waveform generator to f_hz, at the 'm x=' amplitude. The generator takes a */
/* new frequency or amplitude only when it starts, so restart it, then let   */
/* the drive settle: 2 ms, or 4 periods at low frequencies. The frequency    */
/* word is computed as the FCW macro does, so FREQ gives back exactly the    */
/* imaging frequency.                                                         */
static void wavegen_set(uint32_t f_hz) {
    pADI_AFE->AFE_CFG &= ~BITM_AFE_AFE_CFG_WAVEGEN_EN;
    pADI_AFE->AFE_WG_FCW       = wavegen_fcw(f_hz);
    pADI_AFE->AFE_WG_AMPLITUDE = meas_x_code(meas_x_mv);
    pADI_AFE->AFE_CFG |= BITM_AFE_AFE_CFG_WAVEGEN_EN;
    uint32_t wait = 4u * (16000000u / f_hz);
    if (wait < 32000u) {
        wait = 32000u;
    }
    const uint32_t t0 = DWT->CYCCNT;
    while (DWT->CYCCNT - t0 < wait) { }
}

/* Hann window x DFT table at f_hz for n samples, into meas_wcs, with its   */
/* constants in c: as meas_window_one, for any frequency. The cos           */
/* and sin, and the Hann cosine, come from Q30 rotations (two integer       */
/* multiplies per step) rather than a cosf per sample, so a table takes a   */
/* few ms. Any small table error is the same for the current and the        */
/* voltage block, so it cancels in their ratio.                             */
static void tone_window_build(uint32_t f_hz, uint32_t n_s, meas_wconst_t *c) {
    const double  two_pi = 6.283185307179586;
    const double  q30    = 1073741824.0;
    const int32_t ca = (int32_t)(cos(two_pi * f_hz / RAW_FS) * q30);
    const int32_t sa = (int32_t)(sin(two_pi * f_hz / RAW_FS) * q30);
    const int32_t cb = (int32_t)(cos(two_pi / n_s) * q30);
    const int32_t sb = (int32_t)(sin(two_pi / n_s) * q30);
    int32_t tx = 1 << 30, ty = 0;                   /* tone: cos, sin of 2 pi f k / fs */
    int32_t hx = 1 << 30, hy = 0;                   /* Hann: cos, sin of 2 pi k / n    */
    int64_t wsum = 0, k0c = 0, k0s = 0, k1c = 0, k1s = 0;

    for (int32_t k = 0; k < (int32_t)n_s; k++) {
        int32_t q = (32768 - (hx >> 15)) >> 1;      /* 0.5 - 0.5 cos, Q15 */
        if (q > 32767) {
            q = 32767;
        }
        int32_t wc = (q * (tx >> 15) + 16384) >> 15;
        int32_t ws = (q * -(ty >> 15) + 16384) >> 15;   /* -sin, as meas_sin */
        meas_wcs[2 * k]     = (int16_t)wc;
        meas_wcs[2 * k + 1] = (int16_t)ws;
        wsum += q;
        k0c  += wc;
        k0s  += ws;
        k1c  += (int64_t)(2 * k - ((int32_t)n_s - 1)) * wc;    /* 2 (k - kc) w cos */
        k1s  += (int64_t)(2 * k - ((int32_t)n_s - 1)) * ws;

        int32_t nx = (int32_t)(((int64_t)tx * ca - (int64_t)ty * sa) >> 30);
        ty = (int32_t)(((int64_t)tx * sa + (int64_t)ty * ca) >> 30);
        tx = nx;
        nx = (int32_t)(((int64_t)hx * cb - (int64_t)hy * sb) >> 30);
        hy = (int32_t)(((int64_t)hx * sb + (int64_t)hy * cb) >> 30);
        hx = nx;
    }
    const double n   = n_s;
    const double skk = n * (n * n - 1.0) / 12.0;    /* sum (k - kc)^2 */
    const double w   = (double)wsum / 32768.0;
    c->pc     = (float)((double)k0c / n);
    c->ps     = (float)((double)k0s / n);
    c->qc     = (float)((double)k1c / (4.0 * skk));
    c->qs     = (float)((double)k1s / (4.0 * skk));
    c->inv_w2 = (float)(1.0 / (w * w));
}

static void bis_window_build(uint32_t f_hz) {
    tone_window_build(f_hz, BIS_N, &bis_wc);
}

/* Power at the spectroscopy frequency of BIS_N raw samples from one ADC    */
/* input (adc_cfg: an AFE_ADC_CFG write), after BIS_K samples are dropped.  */
static float bis_power(uint32_t adc_cfg) {
    seq_raw[2] = adc_cfg;
    seq_raw[3] = 1;                                 /* no wait before the ADC starts */
    seq_raw[6] = (BIS_K + BIS_N + 32) * RAW_CLKS_PER_SMP;
    if (ADI_AFE_SUCCESS != adi_AFE_RunSequence(hDevice, seq_raw, raw_buf, BIS_K + BIS_N)) {
        PRINT("Impedance Measurement FAILED\r\n");
        return 0.0f;
    }
    return meas_power_win(&raw_buf[BIS_K], BIS_N, meas_wcs, &bis_wc, true);
}

/******************************************************************************
    Drive-current calibration (fw 2.11.0), at f: the generator at
    CAL_X_CODE, the switch matrix on RCAL (as the original bipolar sequences
    and the SDK's calibrations set it), BIS_N TIA samples after BIS_K, then
    back to the electrodes and the 'm x=' amplitude. Leaves the TIA amplitude
    (codes) in cal_tia and the frequency in cal_f_hz. Uses raw_buf and
    meas_wcs, so imaging rebuilds its tables afterwards. Needs the data FIFO
    on raw ADC codes (raw_fifo_begin, or as raw_capture sets it).
*****************************************************************************/
static _Bool cal_run(uint32_t f) {
    cal_f_hz = 0;
    pADI_AFE->AFE_CFG &= ~BITM_AFE_AFE_CFG_WAVEGEN_EN;
    pADI_AFE->AFE_WG_FCW       = wavegen_fcw(f);
    pADI_AFE->AFE_WG_AMPLITUDE = CAL_X_CODE;
    pADI_AFE->AFE_CFG |= BITM_AFE_AFE_CFG_WAVEGEN_EN;
    tone_window_build(f, BIS_N, &cal_wc);

    seq_raw[1] = 0x86008811;    /* DMUX = 1, PMUX = 1 (RCAL0), NMUX = 8, TMUX = 8 (RCAL1) */
    seq_raw[2] = 0xA0000002;    /* AFE_ADC_CFG: TIA */
    seq_raw[3] = CAL_W_US * 16;
    seq_raw[6] = (BIS_K + BIS_N + 32) * RAW_CLKS_PER_SMP;
    ADI_AFE_RESULT_TYPE res = adi_AFE_RunSequence(hDevice, seq_raw, raw_buf, BIS_K + BIS_N);
    seq_raw[1] = 0x86007788;    /* the sequence itself ends on the electrodes again */

    wavegen_set(f);             /* back to the 'm x=' amplitude */
    meas_wtab_ni = 0;           /* meas_wcs now holds the calibration table */
    meas_wtab_nv = 0;
    if (ADI_AFE_SUCCESS != res) {
        return false;
    }
    cal_peak = 0;
    for (uint32_t k = BIS_K; k < BIS_K + BIS_N; k++) {
        int32_t v = (int32_t)raw_buf[k] - 0x8000;
        if (v < 0) {
            v = -v;
        }
        if (v > cal_peak) {
            cal_peak = v;
        }
    }
    cal_tia = 2.0f * sqrtf(meas_power_win(&raw_buf[BIS_K], BIS_N, meas_wcs, &cal_wc, true)) / 32767.0f;
    if (cal_tia <= 0.0f || cal_peak > CAL_PEAK_MAX) {
        return false;
    }
    cal_f_hz = f;
    return true;
}

/* Peak drive current in uA for a TIA amplitude in codes, from the last      */
/* calibration (cal_run at the same frequency); 0 if there is none.          */
static float cal_current_ua(float amp_codes) {
    if (!cal_f_hz || cal_tia <= 0.0f) {
        return 0.0f;
    }
    return amp_codes / cal_tia * ((float)CAL_X_CODE * (float)DAC_LSB_SIZE) / (float)RCAL * 1000.0f;
}

/* x with three decimals, e.g. "2.951" (no float printf in this build) */
static void fmt_milli(char *out, float x) {
    if (x < 0.0f) {
        *out++ = '-';
        x = -x;
    }
    uint32_t m = (uint32_t)(x * 1000.0f + 0.5f);
    sprintf(out, "%lu.%03lu", (unsigned long)(m / 1000u), (unsigned long)(m % 1000u));
}

/******************************************************************************
    One imaging value and its comma, to one decimal and without padding, e.g.
    "2039.1," (fw 2.10.1). Before, it was "%8d.%04d," (15 characters, as
    sprintf_fixed32 then ","). The value itself only has a resolution of
    1/16, and the frame-to-frame noise is far larger than 0.1, so nothing
    that matters is lost, and a 16-electrode frame is about half the text
    (about 1.4 KB instead of 2.9 KB, 0.12 s instead of 0.25 s at 115200
    baud). Readers parse each value as a number, so they need no change.
*****************************************************************************/
static void fmt_value(char *out, fixed32_t v) {
    uint32_t f = (uint32_t)v.full;
    if (v.full < 0) {                               /* imaging never produces these */
        *out++ = '-';
        f = (uint32_t)(-(int64_t)v.full);
    }
    /* tenths, rounded: below 2^31 * 10 / 16, so it fits 32 bits */
    uint32_t t  = (uint32_t)(((uint64_t)f * 10u + 8u) >> 4);
    uint32_t ip = t / 10u;
    char     digits[12];
    int      nd = 0;
    do {
        digits[nd++] = (char)('0' + ip % 10u);
        ip /= 10u;
    } while (ip);
    while (nd) {
        *out++ = digits[--nd];
    }
    *out++ = '.';
    *out++ = (char)('0' + t % 10u);
    *out++ = ',';
    *out   = '\0';
}

/******************************************************************************
    'm': imaging block lengths and waits (fw 2.3.0).

        m [i=<samples>] [v=<samples>] [s=<us>] [a=<us>] [w=0|1|2] [p=0|1]
          [k=<samples>] [g=<samples>] [j=<samples>] [e=<samples>] [x=<mV>] [f=<Hz>]
          [t=<lines a second>]

    i   TIA (drive current) samples per measurement (default 64 = 0.4 ms)
    v   AN_A (voltage pair) samples per measurement (default 192 = 1.2 ms)
        i and v: multiples of 32 (5 periods of 25 kHz); all samples of one
        measurement, k + i + g + a*0.16 + j + v, must fit the 2048-sample buffer
    s   microseconds from the electrode switch to the ADC start (default 0)
    a   microseconds of extra AN_A settling after the input switch, on top
        of the j dropped samples (default 0, at most 1000)
    w   DFT window: 0 rectangular, 1 Hann, 2 Hann after removing
        each block's straight-line baseline (fw 2.4.0; default from 2.4.1)
    p   1: after each frame, print '#PROF ...', the microseconds spent per
        phase (pins: mux address writes outside a sequence; mux: sequence
        start; seqwait; DFTs; calculation; printing) and in total
    k   samples dropped after the ADC starts (default 8)
    g   TIA samples converted after the TIA block, before the switch (default 4)
    j   samples dropped after the TIA -> AN_A switch (default 8)
    e   spare samples converted after the AN_A block (default 8, at least 4)
        k, g, j: at most 256; e: 4 to 256 (fw 2.5.0)
    x   drive amplitude, mV peak, 50 to 800 (default 800 from fw 2.6.1; 599 before). The drive
        current into the electrodes scales with it. Applies from the next frame.
    q   1: frames print no values (only '#PROF' with p=1), for timing tests
    f   imaging (and time series) excitation frequency in Hz, 5000 to 35000 in
        steps of 5000 (default 25000, FREQ; fw 2.10.0). Applies from the next frame.
    t   time series lines a second, 1 to 500 (default 100; fw 2.15.0, 25 before).
        Each line is the mean of the measurements made in its 1/t s.

    Prints the settings after any change, or on a bare 'm':
        #MEAS i=32 v=64 s=0 a=0 w=2 p=0 q=0 k=8 g=4 j=8 e=8 x=800 f=25000 t=100 fs=160000
    Settings last until reset. Errors print one '#ERR m ...' line and change
    nothing. Neither line contains ':', so imaging parsers ignore them.
*****************************************************************************/
static void meas_config(const char *args) {
    uint32_t    ni = meas_ni, nv = meas_nv, s_us = meas_s_us, a_us = meas_a_us;
    _Bool       prof = meas_prof;
    _Bool       quiet = meas_quiet;
    uint32_t    win  = meas_win;
    uint32_t    k = meas_k, g = meas_g, j = meas_j, e = meas_e, x = meas_x_mv;
    uint32_t    f = meas_f_hz;
    uint32_t    t = ts_rate_hz;
    char        line[144];
    const char *p = args;

    while (*p) {
        char *end;
        if (*p == ' ') {
            p++;
            continue;
        }
        if (p[0] == 'w' && p[1] == '=' && p[2] >= '0' && p[2] <= '2') {
            win = (uint32_t)(p[2] - '0');
            p += 3;
            continue;
        }
        if (p[0] == 'q' && p[1] == '=' && (p[2] == '0' || p[2] == '1')) {
            quiet = (p[2] == '1');
            p += 3;
            continue;
        }
        if (p[0] == 'p' && p[1] == '=' && (p[2] == '0' || p[2] == '1')) {
            prof = (p[2] == '1');
            p += 3;
            continue;
        }
        if ((p[0] == 'i' || p[0] == 'v' || p[0] == 's' || p[0] == 'a' || p[0] == 'k' ||
             p[0] == 'g' || p[0] == 'j' || p[0] == 'e' || p[0] == 'x' || p[0] == 'f' ||
             p[0] == 't') && p[1] == '=') {
            unsigned long v = strtoul(p + 2, &end, 10);
            if (end == p + 2) { PRINT("#ERR m bad number\r\n"); return; }
            if      (p[0] == 'i') ni   = v;
            else if (p[0] == 'v') nv   = v;
            else if (p[0] == 's') s_us = v;
            else if (p[0] == 'a') a_us = v;
            else if (p[0] == 'k') k    = v;
            else if (p[0] == 'g') g    = v;
            else if (p[0] == 'j') j    = v;
            else if (p[0] == 'e') e    = v;
            else if (p[0] == 'f') f    = v;
            else if (p[0] == 't') t    = v;
            else                  x    = v;
            p = end;
            continue;
        }
        PRINT("#ERR m arguments are i=, v=, s=, a=, w=0|1|2, p=0|1, q=0|1, k=, g=, j=, e=, x=, f=, t=\r\n");
        return;
    }
    if (ni < MEAS_PERIOD || ni > MEAS_N_MAX || (ni % MEAS_PERIOD) ||
        nv < MEAS_PERIOD || nv > MEAS_N_MAX || (nv % MEAS_PERIOD)) {
        PRINT("#ERR m i and v must be multiples of 32\r\n");
        return;
    }
    if (s_us > 100000 || a_us > 1000) { PRINT("#ERR m s must be at most 100000 and a at most 1000\r\n"); return; }
    if (k > 256 || g > 256 || j > 256 || e < 4 || e > 256) {
        PRINT("#ERR m k, g, j must be at most 256 and e 4 to 256\r\n");
        return;
    }
    if (x < 50 || x > MEAS_X_MAX_MV) { PRINT("#ERR m x must be 50 to 800 (mV peak)\r\n"); return; }
    if (f < MEAS_F_MIN || f > MEAS_F_MAX || (f % MEAS_F_STEP)) {
        PRINT("#ERR m f must be 5000 to 35000 in steps of 5000 (Hz)\r\n");
        return;
    }
    if (t < TS_RATE_MIN || t > TS_RATE_MAX) {
        PRINT("#ERR m t must be 1 to 500 (time series lines a second)\r\n");
        return;
    }
    if (meas_total(ni, nv, a_us, k, g, j) > RAW_MAX_SAMPLES) {
        PRINT("#ERR m k + i + g + a*0.16 + j + v must be at most 2048 samples\r\n");
        return;
    }

    meas_ni = ni;  meas_nv = nv;  meas_s_us = s_us;  meas_a_us = a_us;  meas_prof = prof;
    meas_quiet = quiet;
    meas_win = win;
    meas_k = k;  meas_g = g;  meas_j = j;  meas_e = e;  meas_x_mv = x;
    meas_f_hz = f;                  /* used from the next frame (meas_drive_ready) */
    ts_rate_hz = t;
    sprintf(line, "#MEAS i=%lu v=%lu s=%lu a=%lu w=%lu p=%d q=%d k=%lu g=%lu j=%lu e=%lu x=%lu f=%lu t=%lu fs=%d\r\n",
            (unsigned long)meas_ni, (unsigned long)meas_nv,
            (unsigned long)meas_s_us, (unsigned long)meas_a_us, (unsigned long)meas_win,
            (int)meas_prof, (int)meas_quiet, (unsigned long)meas_k, (unsigned long)meas_g,
            (unsigned long)meas_j, (unsigned long)meas_e, (unsigned long)meas_x_mv,
            (unsigned long)meas_f_hz, (unsigned long)ts_rate_hz, RAW_FS);
    PRINT(line);
}


#if defined ( __ICCARM__ )  // IAR compiler...
/* Revert ADI MISRA Suppressions */
#define REVERT_ADI_MISRA_SUPPRESSIONS
#include "misra.h"
#endif
