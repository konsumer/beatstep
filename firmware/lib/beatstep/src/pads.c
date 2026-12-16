// Pads: a hit is a rise in pressure above what the pad reads at rest. Its velocity is the peak in the
// first few ms.

#include "pads.h"

#include <string.h>

#define PAD_PRESS 400    // above rest (12-bit ADC) that counts as a hit
#define PAD_RELEASE 250  // and as let go
#define PAD_FULL 3500    // a hit this hard is velocity 127
#define PAD_ATTACK_MS 3  // how long to look for the peak of a hit

static struct {
  uint16_t rest;
  uint16_t peak;
  uint8_t state;  // 0 up, 1 finding the peak, 2 down
  uint8_t timer;
} pads[PADS];
static int ready;
static uint16_t down;

uint16_t pads_down(void) { return down; }

void pads_poll(PadEvents* events) {
  memset(events, 0, sizeof(*events));
  for (int i = 0; i < PADS; i++) {
    int raw = board_pad_raw(i);
    if (!ready) {
      pads[i].rest = raw;
      continue;
    }
    switch (pads[i].state) {
      case 0:
        if (raw > pads[i].rest + PAD_PRESS) {
          pads[i].state = 1;
          pads[i].peak = raw;
          pads[i].timer = 0;
        } else {
          pads[i].rest += (raw - pads[i].rest) / 16;  // follow slow drift
        }
        break;
      case 1:
        if (raw > pads[i].peak) {
          pads[i].peak = raw;
        }
        if (++pads[i].timer >= PAD_ATTACK_MS) {
          int v = (pads[i].peak - pads[i].rest - PAD_PRESS) * 127 / (PAD_FULL - PAD_PRESS);
          events->hit |= 1u << i;
          events->velocity[i] = v < 1 ? 1 : v > 127 ? 127
                                                    : v;
          down |= 1u << i;
          pads[i].state = 2;
        }
        break;
      default:
        if (raw < pads[i].rest + PAD_RELEASE) {
          events->released |= 1u << i;
          down &= ~(1u << i);
          pads[i].state = 0;
        }
    }
  }
  ready = 1;
}
