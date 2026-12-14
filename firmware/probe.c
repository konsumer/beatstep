// Smallest useful test of running our own code on the BeatStep.
//
// It replaces the stock pad handler for CNTRL mode, so it only ever runs when a
// pad is pressed: startup, USB and firmware updates are all still stock.
//
// - pads 1-15: toggle the pad's blue LED
// - pad 16: blue if the 512 bytes we want to save songs in are blank, red if not

#include <stdint.h>

#define PAD_PRESS 4
#define PAD_FIRST 0x70

#define RED 0
#define BLUE 2

// queued by the panel scanner, handled in the main loop
typedef struct {
  int32_t type;
  uint8_t id;
  uint8_t value;
} Event;

// in the stock firmware, see probe.ld
extern void fw_led_set(int led, int color, int on);
extern volatile uint8_t fw_led_state[];  // 2 bits per pad (red, blue), 0 is lit
extern const uint32_t fw_song_flash[128];

static int song_is_blank(void) {
  for (int i = 0; i < 128; i++) {
    if (fw_song_flash[i] != 0xFFFFFFFF) {
      return 0;
    }
  }
  return 1;
}

__attribute__((section(".entry"), used)) void patch_entry(const Event* event) {
  int pad = event->id - PAD_FIRST;
  if (event->type != PAD_PRESS || pad < 0 || pad > 15) {
    return;
  }
  if (pad == 15) {
    int blank = song_is_blank();
    fw_led_set(pad, BLUE, blank);
    fw_led_set(pad, RED, !blank);
    return;
  }
  int lit = !(fw_led_state[pad / 4] & (2 << (pad % 4 * 2)));
  fw_led_set(pad, BLUE, !lit);
}
