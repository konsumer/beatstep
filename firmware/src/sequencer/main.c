// The sequencer firmware: ties seq.c to the BeatStep, with the SDK (lib/beatstep).

#include <stdint.h>

#include "beatstep.h"
#include "seq.h"

#define VERSION_MAJOR 0
#define VERSION_MINOR 1

#define SAVE_MAGIC 0x31514553  // "SEQ1"

static Seq seq;

void seq_out_midi(const uint8_t* bytes, int length) { midi_send(bytes, length); }
void seq_out_gate(int on) { board_gate(on); }
void seq_out_tempo(int bpm) { board_tempo(bpm); }
void seq_out_save(const Song* song) { storage_save(SAVE_MAGIC, song, sizeof(*song)); }

// from the SDK
void app_realtime(uint8_t byte) { seq_realtime(&seq, byte); }
void app_save(void) {
  if (seq.dirty) {
    seq_out_save(&seq.song);
  }
}

// once around the main loop (not inlined, so the emulator can stop here)
__attribute__((noinline)) void app_poll(void) {
  while (board_take_tick()) {
    seq_clock(&seq);
  }
  BeatStepEvents e;
  if (beatstep_poll(&e)) {
    for (int b = 0; b < BUTTONS; b++) {
      if (e.panel.pressed & (1u << b)) {
        seq_button(&seq, b, 1);
      }
      if (e.panel.released & (1u << b)) {
        seq_button(&seq, b, 0);
      }
    }
    for (int k = 0; k <= KNOBS; k++) {
      if (e.panel.knobs[k]) {
        seq_knob(&seq, k, e.panel.knobs[k], e.now);
      }
    }
    for (int i = 0; i < PADS; i++) {
      if (e.pads.hit & (1u << i)) {
        seq_pad(&seq, i, e.pads.velocity[i], e.now);
      }
      if (e.pads.released & (1u << i)) {
        seq_pad_release(&seq, i);
      }
    }
    seq_poll(&seq, e.now);
  }
  Leds leds;
  seq_leds(&seq, &leds);
  board_leds(&leds);
}

int main(void) {
  beatstep_init(VERSION_MAJOR, VERSION_MINOR);
  board_stage(11);
  static Song song;
  seq_init(&seq, storage_load(SAVE_MAGIC, &song, sizeof(song)) ? &song : 0);
  board_stage(12);
  for (;;) {
    app_poll();
  }
}
