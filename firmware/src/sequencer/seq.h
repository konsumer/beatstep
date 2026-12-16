// The drum sequencer, without any hardware: test/test_seq runs it on a computer.
//
// 16 patterns of 16 tracks of 16 steps. Track n plays note 36 + n to start with (C1 is a kick, in General MIDI
// drums). Each step has its own velocity and ratchet (hits in the step).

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

#define LEVELS 8
#define DEFAULT_LEVEL 4  // velocity 100
#define FIRST_CC 20      // CNTRL mode: knobs send CC 20-35 (undefined in MIDI, so free to map)
#define RATCHETS 4       // 1, 2, 3 or 6 hits in a step: each splits it into whole clock ticks

// everything that's saved
typedef struct {
  uint16_t steps[PATTERNS][TRACKS];               // a bit per step
  uint8_t levels[PATTERNS][TRACKS][STEPS / 2];    // velocity level of each step (0-7), 4 bits each
  uint8_t ratchets[PATTERNS][TRACKS][STEPS / 4];  // ratchet of each step (0-3), 2 bits each
  uint8_t notes[TRACKS];
  uint16_t bpm;
  uint8_t channel;  // 0-15
  uint8_t pattern;
  uint8_t track;
  uint8_t reserved[3];
} Song;

// when a knob was last turned, to go further when it's turned quickly
typedef struct {
  uint32_t at;
  uint8_t turned;
} Turn;

// a step or note played to hear it, timed in ms
typedef struct {
  int8_t track;  // -1: none
  uint8_t note, velocity, hits, done, on;
  uint32_t start, interval;
} Preview;

typedef struct {
  Song song;          // first, so seq_init can keep it
  uint8_t held;       // buttons, a bit each
  uint8_t used_held;  // a pad was pressed while a button was held
  uint8_t playing;
  uint8_t external;  // follow MIDI clock from USB
  uint8_t live;      // CNTRL mode: pads play their track
  uint8_t step;
  uint8_t tick;
  uint16_t sounding;  // tracks with a note on
  uint8_t sounding_channel;
  uint8_t sounding_note[TRACKS];
  uint16_t previewing;  // CNTRL mode: pads with a note on, that go off when released
  uint8_t previewing_note[TRACKS];
  Preview preview;
  uint16_t pads_down;
  uint8_t dirty;
  uint32_t edited_at;
  Turn rate_turn;
  uint8_t cc[TRACKS];  // CNTRL mode: each knob's CC value
  Turn cc_turn[TRACKS];
} Seq;

// start with a saved song (which can be s->song itself), or an empty one if song is 0
void seq_init(Seq* s, const Song* song);

// a step's settings
int seq_level(const Song* g, int pattern, int track, int step);
int seq_ratchet(const Song* g, int pattern, int track, int step);  // 0-3
int seq_velocity(int level);
int seq_hits(int ratchet);  // 1, 2, 3 or 6

void seq_pad(Seq* s, int pad, int velocity, uint32_t now);
void seq_pad_release(Seq* s, int pad);
void seq_button(Seq* s, int button, int down);
void seq_knob(Seq* s, int knob, int delta, uint32_t now);

// one track of one pattern, as bytes, for the computer to get and set (see main.c): its note (all patterns
// share it), steps (2 bytes, little-endian), levels (8 bytes) and ratchets (4 bytes), packed like in Song
#define TRACK_BYTES 15
void seq_track_get(const Seq* s, int pattern, int track, uint8_t* bytes);
void seq_track_set(Seq* s, int pattern, int track, const uint8_t* bytes, uint32_t now);

// a tick of the internal clock (24 per beat)
void seq_clock(Seq* s);

// a MIDI realtime byte from USB: clock, start, continue, stop
void seq_realtime(Seq* s, uint8_t byte);

// every ms: plays previews, and saves a while after the last change, but only while stopped
void seq_poll(Seq* s, uint32_t now);

void seq_leds(const Seq* s, Leds* leds);

// the sequencer calls these
void seq_out_midi(const uint8_t* bytes, int length);
void seq_out_gate(int on);
void seq_out_tempo(int bpm);
void seq_out_save(const Song* song);
