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
// What happened during start-up, for debugging: read it over USB with tools/beatstep.py read
#define BOOT_HSI (1u << 0)
#define BOOT_SWITCH_HSI (1u << 1)
#define BOOT_PLL_OFF (1u << 2)
#define BOOT_HSE (1u << 3)  // the 8MHz crystal didn't start: running from the internal clock
#define BOOT_PLL (1u << 4)
#define BOOT_SWITCH_PLL (1u << 5)
typedef struct {
  uint32_t magic;     // 'BOOT'
  uint32_t stage;     // last board_stage()
  uint32_t timeouts;  // BOOT_*
  uint32_t rcc_cr, rcc_cfgr, rcc_cr_after, rcc_cfgr_after;
} BoardBoot;
extern BoardBoot board_boot;

// Start-up got to step n. Built with -DBOOT_STAGES, this lights the first n pads red, without needing
// anything set up, so if it hangs you can see where: 1-5 start-up code, 6-10 board_init, 11-12 the app.
void board_stage(int n);

// milliseconds since startup
uint32_t board_ms(void);

// busy-wait, doesn't need interrupts
void board_delay_us(uint32_t us);

// scan buttons and encoders, call about once a millisecond
void board_panel_scan(PanelEvents* events);
// reads the knobs: call it as often as you can (board_poll does), they turn faster than 1ms
void board_knobs_poll(void);

// what the last scan read from each row of the panel matrix, a bit per column (1 = closed), for debugging
void board_panel_raw(uint8_t rows[6]);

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

// flash pages this firmware can save in: everything after the app, up to the bootloader's update flag. It's
// where stock keeps its memories (presets). tools/beatstep.py backup and restore read and write all of it.
#define BOARD_STORAGE_START 0x0800D800
#define BOARD_STORAGE_END 0x0800FC00

// The last crash, kept in flash (the last storage page) for tools/beatstep.py read --start 0x0800F800
#define BOARD_CRASH_PAGE 0x0800F800
typedef struct {
  uint32_t magic;  // 'CRSH'
  uint32_t pc, lr, psr;
  uint32_t cfsr, hfsr, mmfar, bfar, icsr;
  uint32_t stage;
} BoardCrash;

// erase a 1KB page and write it. Refuses anything outside storage (and the bootloader's update flag).
void board_flash_write_page(uint32_t address, const void* data, uint32_t length);

// restart. With to_bootloader, Arturia's bootloader waits for a firmware update instead of starting the app.
void board_restart(int to_bootloader);
