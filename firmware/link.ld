/* STM32F103 with 64KB flash and 20KB RAM, under Arturia's bootloader */
ENTRY(Reset_Handler)

MEMORY {
  /* the app is 0x08002000-0x0800D7FF, and the last 2 bytes are a checksum that tools/beatstep.py adds when packing the .led */
  FLASH (rx) : ORIGIN = 0x08002000, LENGTH = 0xB7FE
  RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 20K
}

_stack_top = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS {
  .text : {
    KEEP(*(.vectors))
    *(.text*)
    *(.rodata*)
    . = ALIGN(4);
  } > FLASH

  .data : {
    _data_start = .;
    *(.data*)
    . = ALIGN(4);
    _data_end = .;
  } > RAM AT > FLASH
  _data_load = LOADADDR(.data);

  .bss (NOLOAD) : {
    _bss_start = .;
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _bss_end = .;
  } > RAM

  /DISCARD/ : { *(.ARM.*) *(.comment) }
}
