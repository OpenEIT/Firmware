/*
 * Spectra bootloader: flash 0x0000-0x3FFF, RAM0 only.
 *
 * Page 0 holds only the (16-entry) vector table, and 0x7F8/0x7FC stay
 * 0xFFFFFFFF so the boot kernel skips the page-0 CRC. Code starts at 0x800
 * with the info block the app looks for.
 */

ENTRY(Reset_Handler)

MEMORY
{
  PAGE0 (rx)  : ORIGIN = 0x00000000, LENGTH = 0x7F8
  SIG   (r)   : ORIGIN = 0x000007F8, LENGTH = 8
  FLASH (rx)  : ORIGIN = 0x00000800, LENGTH = 0x4000 - 0x800
  RAM0  (rwx) : ORIGIN = 0x20000000, LENGTH = 16K
}

_estack = ORIGIN(RAM0) + LENGTH(RAM0);

SECTIONS
{
  .vectors :
  {
    KEEP(*(.vectors))
  } > PAGE0

  .signature :
  {
    LONG(0xFFFFFFFF)   /* 0x7F8 reverse signature */
    LONG(0xFFFFFFFF)   /* 0x7FC page-0 CRC: erased = skip check */
  } > SIG

  .text :
  {
    KEEP(*(.bl_info))           /* must be first: lands at 0x800 */
    *(.text .text.*)
    *(.rodata .rodata.*)
    . = ALIGN(4);
  } > FLASH

  /* .data also carries the RAM-resident flash routines */
  .data : ALIGN(4)
  {
    _sdata = .;
    *(.ramfunc .ramfunc.*)
    *(.data .data.*)
    . = ALIGN(4);
    _edata = .;
  } > RAM0 AT > FLASH
  _sidata = LOADADDR(.data);

  .bss (NOLOAD) : ALIGN(4)
  {
    _sbss = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(4);
    _ebss = .;
  } > RAM0

  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) }

  ASSERT(_ebss + 0x400 <= _estack, "bootloader RAM: no room for a 1 KB stack")
}
