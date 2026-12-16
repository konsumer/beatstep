// The sequencer firmware: ties seq.c to the BeatStep, with the SDK (lib/beatstep).

#include <stdint.h>

#include "beatstep.h"
#include "seq.h"

#define VERSION_MAJOR 0
#define VERSION_MINOR 5

#define SAVE_MAGIC 0x32514553  // "SEQ2"

static Seq seq;

void seq_out_midi(const uint8_t* bytes, int length) { midi_send(bytes, length); }
void seq_out_gate(int on) { board_gate(on); }
void seq_out_tempo(int bpm) { board_tempo(bpm); }
void seq_out_save(const Song* song) { storage_save(SAVE_MAGIC, song, sizeof(*song)); }

// The computer can get and set a track of a pattern (tools/songs.py push and pull), see docs/midi.md:
//   F0 7D 42 53 10 pp tt F7             get: answers F0 7D 42 53 10 pp tt [the track's bytes as nibbles] F7
//   F0 7D 42 53 11 pp tt [nibbles] F7   set: answers F0 7D 42 53 11 pp tt F7
#define CMD_TRACK_GET 0x10
#define CMD_TRACK_SET 0x11

void app_sysex(const uint8_t* m, int length) {
  if (length < 8 || m[1] != 0x7D || m[2] != 0x42 || m[3] != 0x53 || m[5] >= PATTERNS || m[6] >= TRACKS) {
    return;
  }
  uint8_t out[8 + TRACK_BYTES * 2] = {0xF0, 0x7D, 0x42, 0x53, m[4], m[5], m[6]};
  uint8_t bytes[TRACK_BYTES];
  if (m[4] == CMD_TRACK_GET && length == 8) {
    seq_track_get(&seq, m[5], m[6], bytes);
    for (int i = 0; i < TRACK_BYTES; i++) {
      out[7 + i * 2] = bytes[i] & 0x0F;
      out[8 + i * 2] = bytes[i] >> 4;
    }
    out[7 + TRACK_BYTES * 2] = 0xF7;
    midi_send_usb(out, sizeof(out));
  } else if (m[4] == CMD_TRACK_SET && length == 8 + TRACK_BYTES * 2) {
    for (int i = 0; i < TRACK_BYTES; i++) {
      bytes[i] = (m[7 + i * 2] & 0x0F) | m[8 + i * 2] << 4;
    }
    seq_track_set(&seq, m[5], m[6], bytes, board_ms());
    out[7] = 0xF7;
    midi_send_usb(out, 8);
  }
}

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
  seq_init(&seq, storage_load(SAVE_MAGIC, &seq.song, sizeof(seq.song)) ? &seq.song : 0);
  board_stage(12);
  for (;;) {
    app_poll();
  }
}
