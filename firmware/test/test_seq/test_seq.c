// Runs the sequencer on this computer: pio test -e native

#include <string.h>
#include <unity.h>

#include "seq.h"

// what the sequencer sent
static uint8_t midi[4096];
static int midi_length;
static int gate, tempo, saves;
static Song saved;

void seq_out_midi(const uint8_t* bytes, int length) {
  memcpy(midi + midi_length, bytes, length);
  midi_length += length;
}
void seq_out_gate(int on) { gate = on; }
void seq_out_tempo(int bpm) { tempo = bpm; }
void seq_out_save(const Song* song) {
  saved = *song;
  saves++;
}

// notes started in what was sent since the last call, as a bitmask of tracks, skipping clock bytes
static uint32_t take_notes(int status) {
  uint32_t notes = 0;
  for (int i = 0; i < midi_length;) {
    uint8_t b = midi[i];
    if (b >= 0xF8 || b == 0xFA || b == 0xFB || b == 0xFC) {
      i++;
      continue;
    }
    if ((b & 0xF0) == status && midi[i + 2] > 0) {
      notes |= 1u << (midi[i + 1] - FIRST_NOTE);
    }
    i += 3;
  }
  midi_length = 0;
  return notes;
}

static int count(uint8_t byte) {
  int n = 0;
  for (int i = 0; i < midi_length; i++) {
    n += midi[i] == byte;
  }
  return n;
}

static Seq s;

static void start(void) {
  midi_length = 0;
  saves = 0;
  seq_init(&s, 0);
}

static void tap(int button) {
  seq_button(&s, button, 1);
  seq_button(&s, button, 0);
}

static void pad(int p) {
  seq_pad(&s, p, 100, 0);
  seq_pad_release(&s, p);
}

static void hold_pad(int button, int p) {
  seq_button(&s, button, 1);
  pad(p);
  seq_button(&s, button, 0);
}

// clock a step, and returns the tracks it started
static uint32_t step(void) {
  midi_length = 0;
  for (int i = 0; i < TICKS_PER_STEP; i++) {
    seq_clock(&s);
  }
  return take_notes(0x90);
}

static void test_defaults(void) {
  start();
  TEST_ASSERT_TRUE(tempo == 120);
  TEST_ASSERT_TRUE(s.song.channel == 9);
  TEST_ASSERT_TRUE(s.song.velocity[0] == 100);
  Leds l;
  seq_leds(&s, &l);
  TEST_ASSERT_TRUE(l.red == 0 && l.blue == 0);
  TEST_ASSERT_TRUE(l.mode_blue && !l.mode_red);
}

static void test_toggle_steps_and_preview(void) {
  start();
  seq_pad(&s, 3, 90, 0);
  TEST_ASSERT_TRUE(s.song.steps[0][0] == 1u << 3);
  // previews track 1 with the pad's velocity, until it's let go
  TEST_ASSERT_TRUE(midi_length == 3 && midi[0] == 0x99 && midi[1] == FIRST_NOTE && midi[2] == 90);
  midi_length = 0;
  seq_pad_release(&s, 3);
  TEST_ASSERT_TRUE(midi_length == 3 && midi[0] == 0x89);
  midi_length = 0;
  pad(3);
  TEST_ASSERT_TRUE(s.song.steps[0][0] == 0);
  TEST_ASSERT_TRUE(midi_length == 0);  // turning a step off doesn't play it
  Leds l;
  pad(0);
  pad(15);
  seq_leds(&s, &l);
  TEST_ASSERT_TRUE(l.red == ((1u << 0) | (1u << 15)));
}

static void test_play_in_time_and_loop(void) {
  start();
  pad(0);
  pad(8);
  hold_pad(BUTTON_STOP, 2);  // track 3
  pad(4);
  midi_length = 0;
  tap(BUTTON_PLAY);
  TEST_ASSERT_TRUE(midi_length == 1 && midi[0] == 0xFA);
  TEST_ASSERT_TRUE(step() == 1u << 0);
  TEST_ASSERT_TRUE(step() == 0);
  TEST_ASSERT_TRUE(step() == 0);
  TEST_ASSERT_TRUE(step() == 0);
  TEST_ASSERT_TRUE(step() == 1u << 2);
  for (int i = 5; i < 8; i++) {
    TEST_ASSERT_TRUE(step() == 0);
  }
  TEST_ASSERT_TRUE(step() == 1u << 0);
  for (int i = 9; i < 16; i++) {
    step();
  }
  TEST_ASSERT_TRUE(step() == 1u << 0);  // looped
}

static void test_clock_out_and_gate(void) {
  start();
  pad(0);
  seq_clock(&s);
  TEST_ASSERT_TRUE(count(0xF8) == 1);  // clock runs while stopped
  midi_length = 0;
  tap(BUTTON_PLAY);
  seq_clock(&s);
  TEST_ASSERT_TRUE(gate == 1);
  seq_clock(&s);
  seq_clock(&s);
  TEST_ASSERT_TRUE(gate == 1);
  midi_length = 0;
  seq_clock(&s);  // tick 3: notes and gate end
  TEST_ASSERT_TRUE(gate == 0);
  TEST_ASSERT_TRUE(count(0x89) == 1 && count(0xF8) == 1);
}

static void test_notes_end(void) {
  start();
  pad(0);
  tap(BUTTON_PLAY);
  midi_length = 0;
  seq_clock(&s);
  seq_clock(&s);
  seq_clock(&s);
  seq_clock(&s);
  int offs = 0;
  for (int i = 0; i < midi_length; i++) {
    offs += midi[i] == 0x89;
  }
  TEST_ASSERT_TRUE(offs == 1);
}

static void test_pause_continue_stop(void) {
  start();
  tap(BUTTON_PLAY);
  step();
  step();
  midi_length = 0;
  tap(BUTTON_PLAY);
  TEST_ASSERT_TRUE(!s.playing && count(0xFC) == 1);
  TEST_ASSERT_TRUE(s.step == 2);
  midi_length = 0;
  tap(BUTTON_PLAY);
  TEST_ASSERT_TRUE(count(0xFB) == 1);  // continue
  tap(BUTTON_STOP);
  TEST_ASSERT_TRUE(!s.playing && s.step == 0 && s.tick == 0);
  midi_length = 0;
  tap(BUTTON_PLAY);
  TEST_ASSERT_TRUE(count(0xFA) == 1);  // from the start
}

static void test_stop_used_as_modifier_doesnt_stop(void) {
  start();
  tap(BUTTON_PLAY);
  hold_pad(BUTTON_STOP, 5);
  TEST_ASSERT_TRUE(s.playing);
  TEST_ASSERT_TRUE(s.song.track == 5);
}

static void test_tracks_patterns_channels(void) {
  start();
  pad(0);
  seq_button(&s, BUTTON_STOP, 1);
  pad(6);
  Leds l;
  seq_leds(&s, &l);
  TEST_ASSERT_TRUE(l.blue == 1u << 6 && l.red == 0);
  seq_button(&s, BUTTON_STOP, 0);
  pad(1);
  TEST_ASSERT_TRUE(s.song.steps[0][6] == 1u << 1);

  hold_pad(BUTTON_SHIFT, 9);
  TEST_ASSERT_TRUE(s.song.pattern == 9);
  seq_leds(&s, &l);
  TEST_ASSERT_TRUE(l.red == 0);  // a new pattern is empty

  hold_pad(BUTTON_CHAN, 0);
  TEST_ASSERT_TRUE(s.song.channel == 0);
  midi_length = 0;
  pad(4);
  TEST_ASSERT_TRUE(midi[0] == 0x90);
}

static void test_copy_and_clear(void) {
  start();
  pad(2);
  hold_pad(BUTTON_STOP, 1);
  pad(3);
  hold_pad(BUTTON_STORE, 4);  // copy pattern 1 to 5, and go there
  TEST_ASSERT_TRUE(s.song.pattern == 4);
  TEST_ASSERT_TRUE(s.song.steps[4][0] == 1u << 2 && s.song.steps[4][1] == 1u << 3);
  hold_pad(BUTTON_RECALL, 0);  // clear track 1 of pattern 5
  TEST_ASSERT_TRUE(s.song.steps[4][0] == 0 && s.song.steps[4][1] == 1u << 3);
  TEST_ASSERT_TRUE(s.song.steps[0][0] == 1u << 2);  // pattern 1 is the same
}

static void test_live_mode(void) {
  start();
  tap(BUTTON_MODE);
  TEST_ASSERT_TRUE(s.live);
  midi_length = 0;
  seq_pad(&s, 7, 64, 0);
  TEST_ASSERT_TRUE(midi[0] == 0x99 && midi[1] == FIRST_NOTE + 7 && midi[2] == 64);
  TEST_ASSERT_TRUE(s.song.steps[0][0] == 0);  // doesn't edit
  midi_length = 0;
  seq_pad_release(&s, 7);
  TEST_ASSERT_TRUE(midi[0] == 0x89 && midi[1] == FIRST_NOTE + 7);
  Leds l;
  seq_leds(&s, &l);
  TEST_ASSERT_TRUE(l.mode_red && !l.mode_blue);
}

static void test_knobs(void) {
  start();
  seq_knob(&s, 3, -5, 0);
  TEST_ASSERT_TRUE(s.song.velocity[3] == 80);
  seq_knob(&s, 3, 100, 0);
  TEST_ASSERT_TRUE(s.song.velocity[3] == 127);
  seq_knob(&s, KNOB_RATE, 1, 10);  // the first turn isn't fast, even right after starting
  TEST_ASSERT_TRUE(tempo == 121);
  seq_knob(&s, KNOB_RATE, 1, 1000);
  TEST_ASSERT_TRUE(tempo == 122);
  seq_knob(&s, KNOB_RATE, 1, 1010);  // fast
  TEST_ASSERT_TRUE(tempo == 127);
  seq_knob(&s, KNOB_RATE, -100, 2000);
  TEST_ASSERT_TRUE(tempo == MIN_BPM);
  pad(0);
  tap(BUTTON_PLAY);
  TEST_ASSERT_TRUE(s.song.velocity[0] == 100);
  midi_length = 0;
  seq_clock(&s);
  TEST_ASSERT_TRUE(midi[1] == 0x99 && midi[3] == 100);
}

static void test_saves_when_stopped(void) {
  start();
  pad(0);
  seq_poll(&s, 1000);
  TEST_ASSERT_TRUE(saves == 0);
  seq_poll(&s, SAVE_DELAY_MS);
  TEST_ASSERT_TRUE(saves == 1 && saved.steps[0][0] == 1);
  seq_poll(&s, 10000);
  TEST_ASSERT_TRUE(saves == 1);
  seq_pad(&s, 1, 100, 20000);
  tap(BUTTON_PLAY);
  seq_poll(&s, 30000);
  TEST_ASSERT_TRUE(saves == 0 + 1);  // not while playing
  tap(BUTTON_PLAY);
  seq_poll(&s, 30000);
  TEST_ASSERT_TRUE(saves == 2);

  Seq again;
  seq_init(&again, &saved);
  TEST_ASSERT_TRUE(again.song.steps[0][0] == 3);
}

static void test_external_clock(void) {
  start();
  pad(0);
  tap(BUTTON_SYNC);
  TEST_ASSERT_TRUE(s.external);
  midi_length = 0;
  seq_clock(&s);  // internal clock does nothing now
  TEST_ASSERT_TRUE(midi_length == 0);
  seq_realtime(&s, 0xFA);
  seq_realtime(&s, 0xF8);
  TEST_ASSERT_TRUE(take_notes(0x90) == 1);
  for (int i = 0; i < 5 + 6 * 15; i++) {
    seq_realtime(&s, 0xF8);
  }
  midi_length = 0;
  seq_realtime(&s, 0xF8);
  TEST_ASSERT_TRUE(take_notes(0x90) == 1);  // looped after 16 steps of 6 clocks
  seq_realtime(&s, 0xFC);
  TEST_ASSERT_TRUE(!s.playing);
  Leds l;
  seq_leds(&s, &l);
  TEST_ASSERT_TRUE(l.buttons & (1u << BUTTON_SYNC));
}

static void test_bad_save_is_ignored(void) {
  Song junk;
  memset(&junk, 0xFF, sizeof(junk));
  seq_init(&s, &junk);
  TEST_ASSERT_TRUE(s.song.bpm == 120 && s.song.steps[0][0] == 0);
}

void setUp(void) {}
void tearDown(void) {}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_defaults);
  RUN_TEST(test_toggle_steps_and_preview);
  RUN_TEST(test_play_in_time_and_loop);
  RUN_TEST(test_clock_out_and_gate);
  RUN_TEST(test_notes_end);
  RUN_TEST(test_pause_continue_stop);
  RUN_TEST(test_stop_used_as_modifier_doesnt_stop);
  RUN_TEST(test_tracks_patterns_channels);
  RUN_TEST(test_copy_and_clear);
  RUN_TEST(test_live_mode);
  RUN_TEST(test_knobs);
  RUN_TEST(test_saves_when_stopped);
  RUN_TEST(test_external_clock);
  RUN_TEST(test_bad_save_is_ignored);
  return UNITY_END();
}
