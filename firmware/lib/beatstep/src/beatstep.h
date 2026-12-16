// The BeatStep SDK: write your own firmware for the original Arturia BeatStep.
//
//   #include "beatstep.h"
//
//   int main(void) {
//     beatstep_init(0, 1);  // your firmware's version
//     for (;;) {
//       BeatStepEvents e;
//       if (beatstep_poll(&e)) {
//         // once a millisecond: e.panel has buttons and knobs, e.pads has pad hits
//       }
//     }
//   }
//
// beatstep_poll answers the SysEx that tools/beatstep.py and Arturia's MIDI Control Center use (update,
// restart, identity, version, read, monitor: see docs/midi.md), so your firmware can always be flashed again
// without holding any buttons. The rest of the MIDI it gets goes to the app_ functions below.

#pragma once

#include <stdint.h>

#include "board.h"
#include "pads.h"
#include "storage.h"
#include "usb_midi.h"

typedef struct {
  uint32_t now;       // board_ms()
  PanelEvents panel;  // buttons pressed and released, knobs turned
  PadEvents pads;     // pads hit (with velocity) and released
} BeatStepEvents;

// Sets up the hardware and USB. major.minor is your firmware's version: the MIDI identity reply has it as
// major.minor.0.0, which Arturia's software takes as older than its own, so it always offers to update.
void beatstep_init(uint8_t major, uint8_t minor);

// Call it as often as you can, once around your main loop. Returns 1 once a millisecond, with what happened
// on the panel and pads since the last time.
int beatstep_poll(BeatStepEvents* events);

// MIDI to the computer (USB) and the MIDI out jack, or only the computer. A whole message, SysEx included.
void midi_send(const uint8_t* message, int length);
void midi_send_usb(const uint8_t* message, int length);

// Restarts, after app_save. With to_bootloader, Arturia's bootloader waits for a firmware update.
void beatstep_restart(int to_bootloader);

// Define these to get MIDI from the computer. They're called from beatstep_poll.
void app_midi(const uint8_t* message, int length);   // notes, CC etc. If you don't define it, they go out the MIDI out jack
void app_realtime(uint8_t byte);                     // clock F8, start FA, continue FB, stop FC
void app_sysex(const uint8_t* message, int length);  // SysEx the SDK doesn't answer itself (up to 137 bytes). F0 7D 42 53 with 10-7F after it are yours

// Define it to save anything that isn't saved yet, before the SDK restarts (for an update, say).
void app_save(void);
