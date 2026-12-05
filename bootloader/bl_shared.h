/*
 * bl_shared.h - constants shared by the Spectra UART bootloader and the
 * OpenEIT application.
 *
 * Flash map (ADuCM350, 2 KB pages):
 *
 *   0x00000-0x007FF  bootloader page 0: vector table only, 0x7F8/0x7FC erased
 *                    so the boot kernel skips the page-0 CRC
 *   0x00800-0x03FFF  bootloader code (info block first, at 0x800)
 *   0x04000-0x3DFFF  application (vector table at 0x4000)
 *   0x3E000-0x3FFFF  flash-0 parity area: never written
 *   0x40000-0x5FFFF  flash 1: never written by the bootloader. 0x5FFE8-0x5FFF7
 *                    holds the SWD-disable and flash keys; a non-erased word at
 *                    0x5FFE8 locks out the debugger for good.
 */
#ifndef BL_SHARED_H
#define BL_SHARED_H

#include <stdint.h>

#define BL_VERSION          0x00010000u     /* 1.0.0 */

#define BL_BASE             0x00000000u
#define BL_SIZE             0x00004000u
#define BL_INFO_ADDR        0x00000800u
#define BL_INFO_MAGIC       0x4C42534Du     /* bytes 'M','S','B','L' */

#define APP_BASE            0x00004000u
#define APP_END             0x0003E000u     /* exclusive */
#define FLASH_PAGE_SIZE     0x800u

/* The app asks for the bootloader by writing these two words to the top of
 * RAM1 and jumping to the bootloader's reset handler. RAM1 is not used by
 * either image's linker script at this address. */
#define BL_REQ_ADDR         0x20043FF0u
#define BL_REQ_MAGIC        0xB007104Du

/* Lives at BL_INFO_ADDR so the app can tell whether a bootloader is
 * installed before jumping to it. */
typedef struct {
    uint32_t magic;         /* BL_INFO_MAGIC */
    uint32_t version;       /* BL_VERSION */
    uint32_t app_base;      /* APP_BASE */
    uint32_t app_end;       /* APP_END */
} bl_info_t;

/* Timing */
#define BL_COLD_WINDOW_MS   500u        /* after any reset: wait this long for 0x08 */
#define BL_CMD_WINDOW_MS    30000u      /* after the app's 'u' command */
#define BL_IDLE_TIMEOUT_MS  60000u      /* in loader mode with a valid app: reset after this much silence */

#endif /* BL_SHARED_H */
