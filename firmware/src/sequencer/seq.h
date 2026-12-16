// The drum sequencer, without any hardware: test/test_seq runs it on a computer.
//
// 16 patterns of 16 tracks of 16 steps. Track n plays note 36 + n (C1 is a kick, in General MIDI drums).

#pragma once

#include <stdint.h>

#include "board.h"

#define PATTERNS 16
#define TRACKS 16
#define STEPS 16

#define FIRST_NOTE 36
#define MIN_BPM 30
#define MAX_BPM 300
#define TICKS_PER_STEP 6  // MIDI clock is 24 per beat, a step is a 1/16
#define GATE_TICKS 3
#define SAVE_DELAY_MS 2000

// everything that's saved
typedef struct {
  uint16_t steps[PATTERNS][TRACKS];  // a bit per step
  uint8_t velocity[TRACKS];
  uint16_t bpm;
  uint8_t channel;  // 0-15
  uint8_t pattern;
  uint8_t track;
  uint8_t reserved[3];
} Song;

typedef struct {
  Song song;
  uint8_t held;       // buttons, a bit each
  uint8_t used_held;  // a pad was pressed while a button was held
  uint8_t playing;
  uint8_t external;  // follow MIDI clock from USB
  uint8_t live;      // CNTRL mode: pads play their track
  uint8_t step;
  uint8_t tick;
  uint16_t sounding;  // tracks with a note on
  uint8_t sounding_channel;
  uint16_t previewing;  // pads with a note on, that go off when released
  uint16_t pads_down;
  uint8_t dirty;
  uint32_t edited_at;
  uint32_t rate_at;
  uint8_t rate_turned;
} Seq;

// start with a saved song, or an empty one if song is 0
void seq_init(Seq* s, const Song* song);

void seq_pad(Seq* s, int pad, int velocity, uint32_t now);
void seq_pad_release(Seq* s, int pad);
void seq_button(Seq* s, int button, int down);
void seq_knob(Seq* s, int knob, int delta, uint32_t now);

// a tick of the internal clock (24 per beat)
void seq_clock(Seq* s);

// a MIDI realtime byte from USB: clock, start, continue, stop
void seq_realtime(Seq* s, uint8_t byte);

// saves a while after the last change, but only while stopped
void seq_poll(Seq* s, uint32_t now);

void seq_leds(const Seq* s, Leds* leds);

// the sequencer calls these
void seq_out_midi(const uint8_t* bytes, int length);
void seq_out_gate(int on);
void seq_out_tempo(int bpm);
void seq_out_save(const Song* song);
