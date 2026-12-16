// Pads: hits with velocity, from the pressure sensors under them. Call pads_poll once a millisecond
// (beatstep_poll does).

#pragma once

#include <stdint.h>

#include "board.h"

typedef struct {
  uint16_t hit;            // a bit per pad hit since the last call
  uint16_t released;       // a bit per pad let go
  uint8_t velocity[PADS];  // 1-127, for each pad in hit
} PadEvents;

void pads_poll(PadEvents* events);

// pads held down right now, a bit per pad
uint16_t pads_down(void);
