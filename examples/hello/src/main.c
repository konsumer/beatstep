// Hello, BeatStep: pads light up and play notes, knobs send CC, buttons light while held.

#include "beatstep.h"

static Leds leds;

static void send(uint8_t status, uint8_t a, uint8_t b) {
  const uint8_t m[] = {status, a, b};
  midi_send(m, 3);  // over USB, and out of the MIDI jack
}

// once around the main loop (not inlined, so the emulator can tell when it's done a pass)
__attribute__((noinline)) void app_poll(void) {
  BeatStepEvents e;
  if (!beatstep_poll(&e)) {
    return;
  }
  for (int i = 0; i < PADS; i++) {
    if (e.pads.hit >> i & 1) {
      send(0x90, 36 + i, e.pads.velocity[i]);
    }
    if (e.pads.released >> i & 1) {
      send(0x80, 36 + i, 0);
    }
  }
  for (int k = 0; k < KNOBS; k++) {
    if (e.panel.knobs[k]) {
      send(0xB0, 1 + k, 64 + e.panel.knobs[k]);  // relative: above 64 is clockwise
    }
  }
  leds.blue = pads_down();
  leds.buttons = board_buttons();
  board_leds(&leds);
}

int main(void) {
  beatstep_init(0, 1);
  for (;;) {
    app_poll();
  }
}
