/*
 * GNU ld script for the OpenEIT / Spectra app when it runs under the Spectra
 * UART bootloader. Selected by `make BOOTLOADER=1` in gcc/.
 *
 * Same as gcc/ADuCM350.ld except the image starts at 0x4000 (the bootloader
 * owns 0x0000-0x3FFF, including page 0 and its signature words) and there is
 * no .signature section. SystemInit() points VTOR at __vector_table, so the
 * startup code needs no change.
 *
 *   0x04000-0x3DFFF  app (vector table first; 0x4000 is 512-byte aligned as
 *                    VTOR requires for this 77-entry table)
 *   0x3E000-        flash-0 parity area / flash 1: not used
 *   0x20043FF0      top 16 bytes of RAM1: bootloader request words
 */

ENTRY(ResetISR)

MEMORY
{
  APP    (rx)  : ORIGIN = 0x00004000, LENGTH = 0x3E000 - 0x4000
  RAM0   (rwx) : ORIGIN = 0x20000000, LENGTH = 16K
  RAM1   (rwx) : ORIGIN = 0x20040000, LENGTH = 16K - 16
}

__stack_size__ = 0x800;
__heap_size__  = 0x200;

SECTIONS
{
  .vectors :
  {
    KEEP(*(.vectors))
    . = ALIGN(4);
  } > APP

  .text :
  {
    *(.text .text.* .gnu.linkonce.t.*)
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    KEEP(*(.init)) KEEP(*(.fini))
    . = ALIGN(4);
  } > APP

  .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > APP
  .ARM.exidx : { __exidx_start = .; *(.ARM.exidx* .gnu.linkonce.armexidx.*); __exidx_end = .; } > APP

  .data : ALIGN(4)
  {
    _data = .;
    *(.data .data.* .gnu.linkonce.d.*)
    . = ALIGN(4);
    _edata = .;
  } > RAM0 AT > APP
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

  .stack ORIGIN(RAM0) + LENGTH(RAM0) - __stack_size__ (NOLOAD) :
  {
    __stack_start__ = .;
    . += __stack_size__;
    __stack_end__ = .;
  } > RAM0

  .volatile_ram (NOLOAD) : ALIGN(4) { *(.volatile_ram .volatile_ram.*) } > RAM1

  ASSERT(__heap_end__ <= __stack_start__, "RAM0 overflow: data+bss+heap collide with stack")
  ASSERT(__vector_table == 0x4000, "vector table must sit at 0x4000")
}
