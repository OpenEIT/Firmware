/*
 * bl_entry.c - application side of the Spectra bootloader.
 *
 * Built into the app by gcc/Makefile. Spectra.c calls bl_enter() for the
 * 'u' serial command.
 */
#include <stdint.h>
#include "device.h"
#include "bl_entry.h"
#include "bl_shared.h"

/* The bootloader sits at address 0. Hide the constant from the optimiser:
 * GCC treats a load from a literal address below 4 KB as a NULL dereference
 * and replaces it with a trap. */
static inline const volatile uint32_t *flash_ptr(uint32_t addr)
{
    __asm volatile ("" : "+r"(addr));
    return (const volatile uint32_t *)addr;
}

/* True when this app was linked for the bootloader (vector table at
 * APP_BASE) and a bootloader is installed at 0x0. A standalone build at
 * 0x0 answers false, so 'u' cannot jump into the app itself. */
int bl_present(void)
{
    const volatile uint32_t *info = flash_ptr(BL_INFO_ADDR);   /* bl_info_t */
    return SCB->VTOR == APP_BASE &&
           info[0] == BL_INFO_MAGIC &&                         /* magic    */
           info[2] == APP_BASE;                                /* app_base */
}

void bl_enter(void)
{
    volatile uint32_t *req = (volatile uint32_t *)BL_REQ_ADDR;
    const volatile uint32_t *vec = flash_ptr(BL_BASE);
    uint32_t sp = vec[0];
    uint32_t pc = vec[1];
    uint32_t i, idle = 0;

    /* Let the interrupt-driven UART driver finish sending the reply: wait
     * until the transmitter has been idle for a little over one character
     * time (~87 us at 115200), giving up after roughly 100 ms. */
    for (i = 0; i < 2000000u && idle < 4000u; i++) {
        idle = (pADI_UART->COMLSR & BITM_UART_COMLSR_TEMT) ? idle + 1u : 0u;
    }

    __disable_irq();
    for (i = 0; i < 8u; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFu;
        NVIC->ICPR[i] = 0xFFFFFFFFu;
    }
    SysTick->CTRL = 0u;
    pADI_DMA->DMACFG = 0u;              /* stop any AFE/UART DMA into RAM */

    req[0] = BL_REQ_MAGIC;
    req[1] = ~BL_REQ_MAGIC;
    __DSB();

    __asm volatile (
        "msr msp, %0 \n"
        "bx  %1      \n"
        : : "r"(sp), "r"(pc) : "memory");
    for (;;) { }
}
