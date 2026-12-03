/*
 * GNU ld linker script for the ADuCM350 (Cortex-M3), mirroring the IAR
 * ADuCM350BBCZ.icf layout used by the known-good IAR build.
 *
 * Flash rules enforced by the boot kernel / flash controller (AN-1263, UG-587):
 *   0x00000000-0x000007F7  page 0: vector table only (as the IAR build does)
 *   0x000007F8             reverse signature  -> 0xFFFFFFFF
 *   0x000007FC             page-0 CRC32 signature. 0xFFFFFFFF = "skip check".
 *                          Anything else must be the correct CRC or the kernel
 *                          will NOT jump to user code.
 *   0x0005FFE8             JTAG/SWD disable key. MUST stay 0xFFFFFFFF or the
 *                          part locks out the debugger. Never place code here.
 *   0x0005FFEC-0x0005FFF7  flash access keys / write protect. Leave erased.
 *
 * RAM: two non-contiguous 16 KB banks.
 *   0x20000000 RAM0 (hibernate-retained)   - data, bss, heap, stack
 *   0x20040000 RAM1 (volatile)             - optional .volatile_ram section
 */

ENTRY(ResetISR)

MEMORY
{
  PAGE0  (rx)  : ORIGIN = 0x00000000, LENGTH = 0x7F8
  SIG    (r)   : ORIGIN = 0x000007F8, LENGTH = 8
  FLASH  (rx)  : ORIGIN = 0x00000800, LENGTH = 0x3E000 - 0x800   /* bank0, below parity0 area */
  RAM0   (rwx) : ORIGIN = 0x20000000, LENGTH = 16K
  RAM1   (rwx) : ORIGIN = 0x20040000, LENGTH = 16K
}

__stack_size__ = 0x800;   /* IAR used 0x400; give GCC -O0 builds some headroom */
__heap_size__  = 0x200;

SECTIONS
{
  .vectors :
  {
    KEEP(*(.vectors))
    . = ALIGN(4);
  } > PAGE0

  /* Both words erased-value: tells the boot kernel to skip the page-0 CRC. */
  .signature :
  {
    LONG(0xFFFFFFFF)   /* 0x7F8 reverse signature */
    LONG(0xFFFFFFFF)   /* 0x7FC forward signature (CRC32) */
  } > SIG

  .text :
  {
    *(.text .text.* .gnu.linkonce.t.*)
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    KEEP(*(.init)) KEEP(*(.fini))
    . = ALIGN(4);
  } > FLASH

  .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > FLASH
  .ARM.exidx : { __exidx_start = .; *(.ARM.exidx* .gnu.linkonce.armexidx.*); __exidx_end = .; } > FLASH

  /* Initialised data: VMA in RAM0, LMA in flash. Symbol names are the ones
     sdk/src/startup.c ResetISR() expects in its __GNUC__ branch. */
  .data : ALIGN(4)
  {
    _data = .;
    *(.data .data.* .gnu.linkonce.d.*)
    . = ALIGN(4);
    _edata = .;
  } > RAM0 AT > FLASH
  _etext = LOADADDR(.data);

  .bss (NOLOAD) : ALIGN(4)
  {
    _bss = .;
    __bss_start__ = .;
    *(.bss .bss.* .gnu.linkonce.b.*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
    __bss_end__ = .;
  } > RAM0

  .noinit (NOLOAD) : ALIGN(4) { *(.noinit .noinit.*) } > RAM0

  .heap (NOLOAD) : ALIGN(8)
  {
    end = .; __end__ = .;
    . += __heap_size__;
    __heap_end__ = .;
  } > RAM0

  /* Stack at the top of RAM0, like the IAR CSTACK block. */
  .stack ORIGIN(RAM0) + LENGTH(RAM0) - __stack_size__ (NOLOAD) :
  {
    __stack_start__ = .;
    . += __stack_size__;
    __stack_end__ = .;
  } > RAM0

  .volatile_ram (NOLOAD) : ALIGN(4) { *(.volatile_ram .volatile_ram.*) } > RAM1

  ASSERT(__heap_end__ <= __stack_start__, "RAM0 overflow: data+bss+heap collide with stack")

}
