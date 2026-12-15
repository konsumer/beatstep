// Everything that touches the BeatStep's hardware, except USB. See docs/hardware.md.

#pragma once

#include <stdint.h>

#define PADS 16
#define KNOBS 16
#define KNOB_RATE 16  // the big LEVEL/RATE knob

// buttons, in the order the panel scan reads them
enum {
  BUTTON_CHAN,
  BUTTON_STORE,
  BUTTON_SYNC,
  BUTTON_PLAY,
  BUTTON_SHIFT,
  BUTTON_RECALL,
  BUTTON_MODE,  // CNTRL/SEQ
  BUTTON_STOP,
  BUTTONS
};

// LEDs above the pads, and in buttons (STOP has none)
typedef struct {
  uint16_t red;       // a bit per pad
  uint16_t blue;      // a bit per pad
  uint8_t buttons;    // a bit per button, see button_led() in board.c
  uint8_t mode_red;   // CNTRL/SEQ is the only button that has 2 colors
  uint8_t mode_blue;  // (BUTTON_MODE in buttons is ignored)
} Leds;

// what changed on the panel since the last call
typedef struct {
  uint8_t pressed;          // a bit per button
  uint8_t released;         // a bit per button
  int8_t knobs[KNOBS + 1];  // detents turned, + is clockwise
} PanelEvents;

void board_init(void);

// milliseconds since startup
uint32_t board_ms(void);

// busy-wait, doesn't need interrupts
void board_delay_us(uint32_t us);

// scan buttons and encoders, call about once a millisecond
void board_panel_scan(PanelEvents* events);

// buttons held right now, a bit per button
uint8_t board_buttons(void);

// latest 12-bit pressure reading of each pad (0 = not pressed)
uint16_t board_pad_raw(int pad);

void board_leds(const Leds* leds);

// MIDI out jack (only queues, call board_poll to send)
void board_din_write(uint8_t byte);
void board_poll(void);

// CV out: 0-65535, about 700 per semitone. Gate out: on/off
void board_cv(uint16_t value);
void board_gate(int on);

// 24 PPQN clock from TIM2
void board_tempo(int bpm);
int board_take_tick(void);  // 1 if a clock tick happened (and takes it)

// flash pages this firmware can save in. It's where stock keeps its first 4 memories (presets).
#define BOARD_STORAGE_START 0x0800D800
#define BOARD_STORAGE_END 0x0800E800

// erase a 1KB page and write it. Refuses anything outside storage (and the bootloader's update flag).
void board_flash_write_page(uint32_t address, const void* data, uint32_t length);

// ask Arturia's bootloader to wait for a firmware update, then restart into it
void board_reboot_to_bootloader(void);
