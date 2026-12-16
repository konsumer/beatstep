// Hardware test: a tiny firmware that checks each part of the BeatStep, instead of the sequencer.
//
//   pio run -e hwtest -t upload
//
// While it starts, pads light up red one at a time, for each step it gets through (see board_stage). If it
// hangs, count the red pads. Once it's running:
//
//   CNTRL/SEQ   blinks blue once a second: it's running, and its clock and timer work
//   pads        light blue while pressed, and send notes (36 and up, channel 10, with velocity)
//   buttons     light while held, and send CC 20-27 (STOP has no light)
//   knobs       toggle the red light of the pad under them, and send CC 1-16 (65 = right, 63 = left)
//   LEVEL/RATE  toggles CNTRL/SEQ red, and sends CC 17
//   Gate out    on while a pad is pressed
//
// MIDI goes out over USB and the MIDI out jack.

#include <stdint.h>

#include "beatstep.h"

static Leds leds;

static void send(uint8_t status, uint8_t a, uint8_t b) {
  const uint8_t m[3] = {status, a, b};
  midi_send(m, 3);
}

// once around the main loop (not inlined, so the emulator can stop here)
__attribute__((noinline)) void app_poll(void) {
  BeatStepEvents e;
  if (!beatstep_poll(&e)) {
    return;
  }
  for (int b = 0; b < BUTTONS; b++) {
    if (e.panel.pressed >> b & 1) {
      send(0xB9, 20 + b, 127);
    }
    if (e.panel.released >> b & 1) {
      send(0xB9, 20 + b, 0);
    }
  }
  for (int k = 0; k <= KNOBS; k++) {
    if (e.panel.knobs[k]) {
      send(0xB9, 1 + k, 64 + (e.panel.knobs[k] > 0 ? 1 : -1));
      if (k < KNOBS) {
        leds.red ^= 1u << k;
      } else {
        leds.mode_red ^= 1;
      }
    }
  }
  for (int i = 0; i < PADS; i++) {
    if (e.pads.hit >> i & 1) {
      send(0x99, 36 + i, e.pads.velocity[i]);
    }
    if (e.pads.released >> i & 1) {
      send(0x89, 36 + i, 0);
    }
  }
  board_gate(pads_down() != 0);

  leds.blue = pads_down();
  leds.buttons = board_buttons();
  leds.mode_blue = e.now / 500 % 2;
  board_leds(&leds);
}

int main(void) {
  beatstep_init(0, 0);
  board_stage(11);
  board_stage(12);
  board_delay_us(300000);
  for (;;) {
    app_poll();
  }
}
