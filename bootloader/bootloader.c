/*
 * Spectra UART bootloader for the ADuCM350 (Spectra V3 / V4 / OpenEIT).
 *
 * Lives in flash 0x0000-0x3FFF; the application lives at 0x4000 (see
 * bl_shared.h). Talks a superset of the ADuCM350 ROM serial-download
 * protocol (AN-1262) on UART0 (P0.6 TX / P0.7 RX) at 115200 8N1, so the same
 * host tool drives both this bootloader and the V4 ROM loader.
 *
 * Entry:
 *   - after any reset: listens for 0x08 for BL_COLD_WINDOW_MS, then boots the
 *     app. If the app is missing or half-written it stays in the loader.
 *   - from the app ('u' command): the app writes BL_REQ_MAGIC to BL_REQ_ADDR
 *     and jumps here; the loader then listens for BL_CMD_WINDOW_MS.
 *
 * Packets (host -> loader), as AN-1262:
 *   0x07 0x0E  N  CMD  V31..24 V23..16 V15..8 V7..0  DATA[N-5]  CS
 *   CS = -(N + CMD + V bytes + DATA) mod 256.  Reply ACK 0x06 / BEL 0x07.
 *
 *   'E' N=6  V=address, DATA[0]=pages (0 = whole app area). Page-aligned,
 *            inside [APP_BASE, APP_END) only.
 *   'W' N=5+x  V=address, DATA=x bytes (x multiple of 4, address 4-aligned),
 *            inside [APP_BASE, APP_END). Target words must be erased (or
 *            already hold the same value). Read back after writing.
 *   'C' N=9  V=address, DATA=length (32-bit big-endian). Reply ACK followed
 *            by the CRC-32 (zlib/IEEE) of that flash range, big-endian.
 *            (Bootloader extension; not in the ROM loader.)
 *   'R' N=5  reset (the app then starts after the cold window).
 *   'V'      AN-1262 signature verify: not implemented here, replies BEL.
 *
 * The bootloader never erases or writes below APP_BASE, never touches
 * flash 1 (0x40000+, where the SWD-disable key lives) or the flash-0 parity
 * area, and never writes the watchdog configuration (only kicks it), so the
 * app can still disable the watchdog as it does today.
 */

#include <stdint.h>
#include <stdbool.h>
#include "device.h"
#include "bl_shared.h"

/* ------------------------------------------------------------------------- */
/* Linker symbols                                                             */

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;

void Reset_Handler(void);
void Fault_Handler(void);
static void bl_start(void) __attribute__((noreturn, used));

/* ------------------------------------------------------------------------- */
/* Vector table (core exceptions only; the bootloader uses no interrupts)     */

__attribute__((section(".vectors"), used))
const void *const bl_vectors[16] = {
    &_estack,
    (void *)Reset_Handler,
    (void *)Fault_Handler,      /* NMI        */
    (void *)Fault_Handler,      /* HardFault  */
    (void *)Fault_Handler,      /* MemManage  */
    (void *)Fault_Handler,      /* BusFault   */
    (void *)Fault_Handler,      /* UsageFault */
    0, 0, 0, 0,
    (void *)Fault_Handler,      /* SVCall     */
    (void *)Fault_Handler,      /* DebugMon   */
    0,
    (void *)Fault_Handler,      /* PendSV     */
    (void *)Fault_Handler,      /* SysTick    */
};

/* Info block at 0x800: lets the app check that a bootloader is installed. */
__attribute__((section(".bl_info"), used))
const bl_info_t bl_info = { BL_INFO_MAGIC, BL_VERSION, APP_BASE, APP_END };

/* 24-byte sync reply, laid out like the ROM loader's:
 * 15 bytes product, 3 bytes version, 4 reserved, CR, LF. */
static const char bl_id[24] = "SPECTRA-BL     100    \r\n";

/* Entered on reset, and by a jump from the app. Interrupts off, fresh
 * stack, then C. */
__attribute__((naked))
void Reset_Handler(void)
{
    __asm volatile (
        "cpsid i            \n"
        "ldr   r0, =_estack \n"
        "msr   msp, r0      \n"
        "b     bl_start     \n"
        ".ltorg             \n");
}

void Fault_Handler(void)
{
    NVIC_SystemReset();
}

/* ------------------------------------------------------------------------- */
/* Time base: SysTick at 16 MHz, polled                                       */

#define CORE_HZ 16000000u
static volatile uint32_t ms_now;
static uint32_t last_kick;

static void wdt_kick(void)
{
    /* Only kick. Writing T3CON here would lock the watchdog configuration
     * and stop the app's adi_WDT_SetEnable(false) from working. */
    pADI_WDT->T3CLRI = T3CLRI_VALUE_CLR;
}

static void tick(void)
{
    if (SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) {
        ms_now++;
    }
    if ((uint32_t)(ms_now - last_kick) >= 250u) {
        last_kick = ms_now;
        wdt_kick();
    }
}

/* ------------------------------------------------------------------------- */
/* Clocks, UART                                                               */

static void clocks_init(void)
{
    /* Same reset sequence as SystemInit(): back to the internal 16 MHz
     * oscillator from whatever the app was using (HFXTAL / SPLL). */
    pADI_PWR->OSCKEY = 0xCB14u;
    pADI_PWR->OSCCTRL |= (1u << BITP_PWR_OSCCTRL_HFOSCEN);
    while (!(pADI_PWR->OSCCTRL & (1u << BITP_PWR_OSCCTRL_HFOSCOK))) { }
    pADI_SYSCLK->CLKCON0 &= ~BITM_SYSCLK_CLKCON0_CLKMUX;
    pADI_SYSCLK->CLKCON0 = 0x0000u;
    pADI_SYSCLK->CLKCON3 = 0x0088u;
    pADI_SYSCLK->CLKCON4 = 0x008Fu;
    pADI_SYSCLK->CLKCON5 = 0x0180u;     /* UART clock gate on */
    /* HCLK and PCLK = 16 MHz / 1 (reset value 0x1010 divides both by 16) */
    pADI_SYSCLK->CLKCON1 = (1u << BITP_SYSCLK_CLKCON1_PCLKDIVCNT) | 1u;
}

#define GPCON_UART_MASK  (0xFu << 12)                 /* P0.6, P0.7 */
#define GPCON_UART_FUNC  ((2u << 12) | (2u << 14))    /* UART0 TX, RX */

static void uart_init(void)
{
    pADI_GPIO0->GPCON = (pADI_GPIO0->GPCON & ~GPCON_UART_MASK) | GPCON_UART_FUNC;

    pADI_UART->COMCON = COMCON_DISABLE;
    pADI_UART->COMIEN = 0u;
    pADI_UART->COMLCR = COMLCR_WLS_8BITS;              /* 8N1 */
    /* 115200 from a 16 MHz UART clock, ADI's table: DIV 3, M 1, N 915 */
    pADI_UART->COMDIV = 3u;
    pADI_UART->COMFBR = COMFBR_ENABLE | (1u << BITP_UART_COMFBR_DIVM) | 915u;
    pADI_UART->COMCON = 0u;                           /* enable */
    while (pADI_UART->COMLSR & BITM_UART_COMLSR_DR) {
        (void)pADI_UART->COMRX;                       /* drop stale bytes */
    }
}

static void uart_putc(uint8_t c)
{
    while (!(pADI_UART->COMLSR & BITM_UART_COMLSR_THRE)) { tick(); }
    pADI_UART->COMTX = c;
}

static void uart_drain(void)
{
    while (!(pADI_UART->COMLSR & BITM_UART_COMLSR_TEMT)) { tick(); }
}

/* Returns the byte, or -1 if nothing arrived within timeout_ms. */
static int uart_getc(uint32_t timeout_ms)
{
    uint32_t start = ms_now;
    for (;;) {
        if (pADI_UART->COMLSR & BITM_UART_COMLSR_DR) {
            return (int)(pADI_UART->COMRX & 0xFFu);
        }
        tick();
        if ((uint32_t)(ms_now - start) >= timeout_ms) {
            return -1;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Flash. These run from RAM so nothing is fetched from flash 0 while it is   */
/* being erased or programmed.                                                */

#define RAMFUNC __attribute__((section(".ramfunc"), noinline, long_call))

#define FEE_BUSY (BITM_FEE_FEESTA_CMDBUSY | BITM_FEE_FEESTA_WRBUSY)

static ADI_FEE_TypeDef *fee_for(uint32_t addr)
{
    return (addr < 0x40000u) ? pADI_FEE0 : pADI_FEE1;
}

RAMFUNC static uint16_t fee_erase_page(ADI_FEE_TypeDef *fee, uint32_t rel)
{
    uint16_t st;
    uint32_t n;

    do { st = fee->FEESTA; } while (st & FEE_BUSY);   /* also clears stale done bits */
    fee->FEEADR0L = (uint16_t)rel;
    fee->FEEADR0H = (uint16_t)(rel >> 16);
    fee->FEEKEY = 0xF456u;
    fee->FEEKEY = 0xF123u;
    fee->FEECMD = 1u;                                   /* ERASEPAGE */
    for (n = 0; n < 20000000u; n++) {
        st = fee->FEESTA;
        if (st & BITM_FEE_FEESTA_CMDDONE) {
            return st;
        }
    }
    return 0xFFFFu;                                     /* timed out */
}

/* Writes nwords words. Returns 0 on success, 1 if a target word was not
 * erased, 2 on a controller timeout. */
RAMFUNC static int fee_write_words(ADI_FEE_TypeDef *fee, volatile uint32_t *dst,
                                   const uint32_t *src, uint32_t nwords)
{
    uint32_t i, n;
    uint16_t st;
    int rc = 0;

    do { st = fee->FEESTA; } while (st & BITM_FEE_FEESTA_WRBUSY);
    fee->FEECON0 = BITM_FEE_FEECON0_WREN;
    for (i = 0; i < nwords; i++) {
        uint32_t cur = dst[i];
        if (cur == src[i]) {
            continue;                       /* already there (retried packet) */
        }
        if (cur != 0xFFFFFFFFu) {
            rc = 1;
            break;
        }
        do { st = fee->FEESTA; } while (st & BITM_FEE_FEESTA_WRBUSY);
        dst[i] = src[i];
        for (n = 0; n < 1000000u; n++) {
            st = fee->FEESTA;
            if (st & BITM_FEE_FEESTA_WRDONE) {
                break;
            }
        }
        if (n == 1000000u) {
            rc = 2;
            break;
        }
    }
    do { st = fee->FEESTA; } while (st & BITM_FEE_FEESTA_WRBUSY);
    fee->FEECON0 = 0u;
    return rc;
}

static bool in_app(uint32_t addr, uint32_t len)
{
    return addr >= APP_BASE && addr <= APP_END && len <= (APP_END - addr);
}

static bool erase_pages(uint32_t addr, uint32_t pages)
{
    uint32_t p, i;
    for (p = 0; p < pages; p++, addr += FLASH_PAGE_SIZE) {
        ADI_FEE_TypeDef *fee = fee_for(addr);
        uint32_t rel = addr - ((fee == pADI_FEE0) ? 0u : 0x40000u);
        uint16_t st = fee_erase_page(fee, rel);
        wdt_kick();
        if (st == 0xFFFFu || (st & BITM_FEE_FEESTA_CMDRES) != 0u) {
            return false;
        }
        for (i = 0; i < FLASH_PAGE_SIZE; i += 4) {
            if (*(volatile uint32_t *)(addr + i) != 0xFFFFFFFFu) {
                return false;
            }
        }
    }
    return true;
}

static bool write_flash(uint32_t addr, const uint8_t *data, uint32_t len)
{
    uint32_t words[64];                 /* 250-byte packets -> at most 62 words */
    uint32_t i, n = len / 4u;
    for (i = 0; i < n; i++) {
        words[i] = (uint32_t)data[4 * i]
                 | ((uint32_t)data[4 * i + 1] << 8)
                 | ((uint32_t)data[4 * i + 2] << 16)
                 | ((uint32_t)data[4 * i + 3] << 24);
    }
    if (fee_write_words(fee_for(addr), (volatile uint32_t *)addr, words, n) != 0) {
        return false;
    }
    for (i = 0; i < n; i++) {
        if (((volatile uint32_t *)addr)[i] != words[i]) {
            return false;
        }
    }
    return true;
}

/* CRC-32 as zlib.crc32() / binascii.crc32(): reflected 0xEDB88320,
 * init and final XOR 0xFFFFFFFF. Nibble table keeps it small. */
static uint32_t crc32_flash(uint32_t addr, uint32_t len)
{
    static const uint32_t t[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    uint32_t crc = 0xFFFFFFFFu;
    const volatile uint8_t *p = (const volatile uint8_t *)addr;
    while (len--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ t[crc & 0xFu];
        crc = (crc >> 4) ^ t[crc & 0xFu];
        if ((len & 0x3FFu) == 0u) {
            tick();
        }
    }
    return ~crc;
}

/* ------------------------------------------------------------------------- */
/* App hand-off                                                               */

static bool app_valid(void)
{
    uint32_t sp = *(volatile uint32_t *)(APP_BASE);
    uint32_t pc = *(volatile uint32_t *)(APP_BASE + 4u);
    bool sp_ok = (sp > 0x20000000u && sp <= 0x20004000u) ||
                 (sp > 0x20040000u && sp <= 0x20044000u);
    bool pc_ok = (pc & 1u) && (pc & ~1u) >= APP_BASE + 8u && (pc & ~1u) < APP_END;
    return sp_ok && pc_ok && (sp & 3u) == 0u;
}

static void __attribute__((noreturn)) reset_now(void)
{
    volatile uint32_t *req = (volatile uint32_t *)BL_REQ_ADDR;
    req[0] = 0u;
    req[1] = 0u;
    uart_drain();
    NVIC_SystemReset();
    for (;;) { }
}

/* Only used straight after a reset, so peripherals are in reset state
 * apart from what this file touched; put those back first. */
static void __attribute__((noreturn)) boot_app(void)
{
    uint32_t sp = *(volatile uint32_t *)(APP_BASE);
    uint32_t pc = *(volatile uint32_t *)(APP_BASE + 4u);

    uart_drain();
    pADI_UART->COMCON = COMCON_DISABLE;
    pADI_GPIO0->GPCON &= ~GPCON_UART_MASK;
    SysTick->CTRL = 0u;
    SysTick->LOAD = 0u;
    SysTick->VAL  = 0u;
    pADI_SYSCLK->CLKCON1 = 0x1010u;                 /* reset value */
    SCB->VTOR = APP_BASE;                           /* the app's SystemInit sets it too */
    __DSB();
    __ISB();
    __enable_irq();                                 /* NVIC is all disabled */
    __asm volatile (
        "msr msp, %0 \n"
        "bx  %1      \n"
        : : "r"(sp), "r"(pc) : "memory");
    for (;;) { }
}

/* ------------------------------------------------------------------------- */
/* Protocol                                                                   */

#define ACK 0x06u
#define BEL 0x07u

static uint8_t pkt[258];   /* N + 255 payload + CS */

static void send_id(void)
{
    uint32_t i;
    for (i = 0; i < sizeof bl_id; i++) {
        uart_putc((uint8_t)bl_id[i]);
    }
}

/* Waits up to window_ms (0 = forever) for the 0x08 sync byte. */
static bool wait_for_sync(uint32_t window_ms)
{
    uint32_t start = ms_now;
    for (;;) {
        int c = uart_getc(10u);
        if (c == 0x08) {
            return true;
        }
        if (window_ms != 0u && (uint32_t)(ms_now - start) >= window_ms) {
            return false;
        }
    }
}

/* Reads one packet into pkt[] (pkt[0] = N, pkt[1..N] = CMD,V,DATA,
 * pkt[N+1] = CS). Returns N, 0 on a bad checksum, -1 on idle timeout.
 * A 0x08 seen between packets re-sends the ID. */
static int read_packet(uint32_t idle_ms)
{
    int c, n, i;
    uint8_t sum;

    for (;;) {
        c = uart_getc(idle_ms);
        if (c < 0) {
            return -1;
        }
        if (c == 0x08) {
            send_id();
            continue;
        }
        if (c != 0x07) {
            continue;
        }
        c = uart_getc(200u);
        if (c != 0x0E) {
            continue;
        }
        n = uart_getc(200u);
        if (n < 5) {
            continue;
        }
        pkt[0] = (uint8_t)n;
        sum = (uint8_t)n;
        for (i = 1; i <= n + 1; i++) {          /* N payload bytes + checksum */
            c = uart_getc(200u);
            if (c < 0) {
                break;
            }
            pkt[i] = (uint8_t)c;
            sum = (uint8_t)(sum + (uint8_t)c);
        }
        if (c < 0) {
            continue;                           /* truncated: resync on next 0x07 */
        }
        return (sum == 0u) ? n : 0;
    }
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static void loader(void)
{
    for (;;) {
        int n = read_packet(BL_IDLE_TIMEOUT_MS);
        uint8_t cmd;
        uint32_t val;
        bool ok = false;

        if (n < 0) {
            if (app_valid()) {             /* nothing from the host for a while */
                reset_now();
            }
            continue;
        }
        if (n == 0) {
            uart_putc(BEL);
            continue;
        }

        cmd = pkt[1];
        val = be32(&pkt[2]);

        switch (cmd) {
        case 'E': {
            uint32_t pages = (n == 6) ? pkt[6] : 0xFFFFFFFFu;
            if (pages == 0u) {                  /* "mass erase" = whole app area */
                ok = erase_pages(APP_BASE, (APP_END - APP_BASE) / FLASH_PAGE_SIZE);
            } else if (pages != 0xFFFFFFFFu && (val % FLASH_PAGE_SIZE) == 0u &&
                       in_app(val, pages * FLASH_PAGE_SIZE)) {
                ok = erase_pages(val, pages);
            }
            uart_putc(ok ? ACK : BEL);
            break;
        }
        case 'W': {
            uint32_t len = (uint32_t)n - 5u;
            if (len > 0u && (len & 3u) == 0u && (val & 3u) == 0u && in_app(val, len)) {
                ok = write_flash(val, &pkt[6], len);
            }
            uart_putc(ok ? ACK : BEL);
            break;
        }
        case 'C': {
            uint32_t len = (n == 9) ? be32(&pkt[6]) : 0xFFFFFFFFu;
            if (len <= 0x5F800u && val <= 0x5F800u - len) {
                uint32_t crc = crc32_flash(val, len);
                uart_putc(ACK);
                uart_putc((uint8_t)(crc >> 24));
                uart_putc((uint8_t)(crc >> 16));
                uart_putc((uint8_t)(crc >> 8));
                uart_putc((uint8_t)crc);
            } else {
                uart_putc(BEL);
            }
            break;
        }
        case 'R':
            uart_putc(ACK);
            reset_now();
            break;
        default:                                /* includes AN-1262 'V' */
            uart_putc(BEL);
            break;
        }
    }
}

static void bl_start(void)
{
    uint32_t *src, *dst, i;
    volatile uint32_t *req = (volatile uint32_t *)BL_REQ_ADDR;
    bool requested, valid;

    /* Coming from the app, its interrupts and DMA may still be live. */
    for (i = 0; i < 8u; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFu;
        NVIC->ICPR[i] = 0xFFFFFFFFu;
    }
    SysTick->CTRL = 0u;
    pADI_DMA->DMACFG = 0u;
    SCB->VTOR = BL_BASE;
    __DSB();
    __ISB();

    for (src = &_sidata, dst = &_sdata; dst < &_edata; ) {
        *dst++ = *src++;
    }
    for (dst = &_sbss; dst < &_ebss; ) {
        *dst++ = 0u;
    }

    wdt_kick();
    clocks_init();
    SysTick->LOAD = (CORE_HZ / 1000u) - 1u;
    SysTick->VAL  = 0u;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    uart_init();

    requested = (req[0] == BL_REQ_MAGIC) && (req[1] == ~BL_REQ_MAGIC);
    req[0] = 0u;
    req[1] = 0u;
    valid = app_valid();

    if (!valid) {
        wait_for_sync(0u);                      /* nothing to boot: wait for a host */
    } else if (!wait_for_sync(requested ? BL_CMD_WINDOW_MS : BL_COLD_WINDOW_MS)) {
        if (requested) {
            reset_now();                        /* from the app: start it from a clean reset */
        }
        boot_app();
    }

    send_id();
    loader();
    reset_now();
}
