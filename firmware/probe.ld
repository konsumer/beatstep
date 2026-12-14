/* addresses are for stock firmware 1.2.0.3 only */
ENTRY(patch_entry)

fw_led_set = 0x08006DD9;
fw_led_state = 0x20000104;
fw_song_flash = 0x0800FA00;

SECTIONS {
  /* the stock CNTRL pad handler: only called from 0x08005C0A */
  .patch 0x08007CA0 : { patch_start = .; *(.entry) *(.text*) *(.rodata*) }
  ASSERT(. <= 0x0800846E, "patch is bigger than the code it replaces")
  .bad : { *(.data*) *(.bss*) }
  ASSERT(SIZEOF(.bad) == 0, "patch has initialized or static RAM, which nothing sets up")
  /DISCARD/ : { *(.ARM.*) *(.comment) }
}
