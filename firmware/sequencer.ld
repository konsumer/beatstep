/* addresses are for stock firmware 1.2.0.3 only */
ENTRY(seq_init)

/* functions (the 1 at the end is for thumb) */
fw_seq_init = 0x080095C5;
fw_clock_callback = 0x080033BD;
fw_play_order = 0x0800B5F9;
fw_show_step = 0x0800B4A1;
fw_is_playing = 0x08003231;
fw_seq_channel = 0x080076D5;
fw_seq_pad = 0x080084A1;
fw_show_channel = 0x080051F1;
fw_blink = 0x08006CCD;
fw_events = 0x08005BA5;
fw_pads_off = 0x08002645;
fw_led_set = 0x08006DD9;
fw_midi_send = 0x08004E2B;
fw_flash_save = 0x08004FD5;

/* data */
fw_mode = 0x20000168;
fw_ticks = 0x2000015C;
fw_flash_buffer = 0x200004C8;
fw_song_flash = 0x0800FA00;

/* build.js changes the `bl` instruction at each of these addresses to call our function instead */
hook_0800B7E0 = seq_init;         /* was fw_seq_init */
hook_0800B81A = seq_loop;         /* was fw_events */
hook_0800B812 = seq_blink;        /* was fw_blink */
hook_08005C1E = seq_pad;          /* was fw_seq_pad */
hook_08005CA2 = seq_knob;         /* was 0x08006BC8 */
hook_08005252 = seq_step_lit;     /* was 0x08009664, when redrawing the pads */
hook_0800293C = seq_show_track;   /* was fw_show_channel */
hook_080028BE = seq_show_pattern; /* was fw_pads_off, for STORE */
hook_080028DA = seq_show_pattern; /* was fw_pads_off, for RECALL */

SECTIONS {
  /* stock leaves the end of the app blank. The last page is left alone, because it has the checksum */
  .patch 0x0800CA60 : { patch_start = .; *(.text*) *(.rodata*) }
  ASSERT(. <= 0x0800D400, "patch is too big")
  /* stock's RAM ends at 0x20001DB8, which is where its stack starts (and grows down from) */
  .bss 0x20001DC0 (NOLOAD) : { *(.bss*) *(COMMON) }
  ASSERT(. <= 0x20002800, "too much RAM")
  .bad : { *(.data*) }
  ASSERT(SIZEOF(.bad) == 0, "patch has initialized RAM, which nothing sets up")
  /DISCARD/ : { *(.ARM.*) *(.comment) }
}
