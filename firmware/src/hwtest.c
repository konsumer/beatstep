// Hardware test: a tiny firmware that checks each part of the BeatStep, instead of the sequencer.
//
//   pio run -e hwtest -t upload
//
// While it starts, pads light up red one at a time, for each step it gets through (see board_stage). If it
// hangs, count the red pads. Once it's running:
//
//   CNTRL/SEQ   blinks blue once a second: it's running, and its clock and timer work
//   pads        light blue while pressed, and send notes (36 and up, channel 10)
//   buttons     light while held, and send CC 20-27 (STOP has no light)
//   knobs       toggle the red light of the pad under them, and send CC 1-16 (65 = right, 63 = left)
//   LEVEL/RATE  toggles CNTRL/SEQ red, and sends CC 17
//   Gate out    on while a pad is pressed
//
// MIDI goes out over USB and the MIDI out jack. It answers the update request like the real firmware,
// so tools/beatstep.py can flash it again without holding any buttons.

#include <stdint.h>
#include <string.h>

#include "board.h"
#include "usb_midi.h"

#define PAD_PRESS 400  // above what the pad reads at rest

static void usb_send(const uint8_t* bytes, int length) {
  uint8_t p[4] = {0, 0, 0, 0};
  if (bytes[0] == 0xF0) {
    int i = 0;
    for (; length - i > 3; i += 3) {
      p[0] = 0x04;
      memcpy(p + 1, bytes + i, 3);
      usb_midi_write(p);
    }
    memset(p, 0, 4);
    p[0] = 0x04 + (length - i);
    memcpy(p + 1, bytes + i, length - i);
  } else {
    p[0] = bytes[0] >> 4;
    memcpy(p + 1, bytes, length);
  }
  usb_midi_write(p);
}

static void send(uint8_t status, uint8_t a, uint8_t b) {
  const uint8_t m[3] = {status, a, b};
  for (int i = 0; i < 3; i++) {
    board_din_write(m[i]);
  }
  usb_send(m, 3);
}

// SysEx from the computer: just enough to flash it again, and to be recognized
static uint8_t sysex[16];
static int sysex_length;

static void restart(const uint8_t* reply, int length, int to_bootloader) {
  usb_send(reply, length);
  uint32_t start = board_ms();
  while (usb_midi_sending() && board_ms() - start < 200) {
  }
  board_restart(to_bootloader);
}

// F0 7D 42 53 02 [address, 5 x 7 bits] [n] F7: reads n bytes of flash or RAM, as nibbles (like main.c)
static void read_memory(void) {
  uint32_t address = 0;
  for (int i = 0; i < 5; i++) {
    address |= (uint32_t)sysex[5 + i] << (7 * i);
  }
  int n = sysex[10];
  if (n < 1 || n > 64 ||
      !((address >= 0x08000000 && address + n <= 0x08010000) || (address >= 0x20000000 && address + n <= 0x20005000))) {
    return;
  }
  // the reply is the request, then the bytes as nibbles (low first)
  uint8_t out[11 + 128 + 1];
  memcpy(out, sysex, 11);
  for (int i = 0; i < n; i++) {
    uint8_t byte = *(const uint8_t*)(address + i);
    out[11 + i * 2] = byte & 0x0F;
    out[12 + i * 2] = byte >> 4;
  }
  out[11 + n * 2] = 0xF7;
  usb_send(out, 12 + n * 2);
}

static void on_sysex(void) {
  static const uint8_t update[] = {0xF0, 0x5A, 0x57, 0x6E, 0x28, 0x3C, 0x4E, 0x3C, 0xF7};
  static const uint8_t restart_request[] = {0xF0, 0x7D, 0x42, 0x53, 0x03, 0xF7};
  if (sysex_length == sizeof(update) && !memcmp(sysex, update, sizeof(update))) {
    static const uint8_t replug[] = {0xF0, 0x15, 0xF7};
    restart(replug, sizeof(replug), 1);
  } else if (sysex_length == sizeof(restart_request) && !memcmp(sysex, restart_request, sizeof(restart_request))) {
    restart(restart_request, sizeof(restart_request), 0);
  } else if (sysex_length == 12 && sysex[1] == 0x7D && sysex[2] == 0x42 && sysex[3] == 0x53 && sysex[4] == 0x02) {
    read_memory();
  } else if (sysex_length == 6 && sysex[1] == 0x7E && sysex[3] == 0x06 && sysex[4] == 0x01) {
    static const uint8_t identity[] = {0xF0, 0x7E, 0x00, 0x06, 0x02, 0x00, 0x20, 0x6B, 0x02,
                                       0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF7};
    usb_send(identity, sizeof(identity));
  }
}

static void usb_in(void) {
  uint8_t p[4];
  while (usb_midi_read(p)) {
    int cin = p[0] & 0x0F, n = cin == 0x04 || cin == 0x07 ? 3 : cin == 0x05 ? 1
                                                            : cin == 0x06   ? 2
                                                                            : 0;
    for (int i = 0; i < n; i++) {
      if (p[1 + i] == 0xF0) {
        sysex_length = 0;
      }
      if (sysex_length < (int)sizeof(sysex)) {
        sysex[sysex_length++] = p[1 + i];
      }
      if (p[1 + i] == 0xF7) {
        on_sysex();
      }
    }
  }
}

static uint16_t rest[PADS];
static Leds leds;
static uint16_t down;
static uint32_t last_scan;

// once around the main loop (not inlined, so scripts/emulate.py can call it)
__attribute__((noinline)) void app_poll(void) {
  usb_in();
  board_poll();
  uint32_t now = board_ms();
  if (now == last_scan) {
    return;
  }
  last_scan = now;

  PanelEvents ev;
  board_panel_scan(&ev);
  for (int b = 0; b < BUTTONS; b++) {
    if (ev.pressed >> b & 1) {
      send(0xB9, 20 + b, 127);
    }
    if (ev.released >> b & 1) {
      send(0xB9, 20 + b, 0);
    }
  }
  for (int k = 0; k <= KNOBS; k++) {
    if (ev.knobs[k]) {
      send(0xB9, 1 + k, 64 + (ev.knobs[k] > 0 ? 1 : -1));
      if (k < KNOBS) {
        leds.red ^= 1u << k;
      } else {
        leds.mode_red ^= 1;
      }
    }
  }
  for (int i = 0; i < PADS; i++) {
    uint16_t raw = board_pad_raw(i);
    int was = down >> i & 1;
    if (!was && raw > rest[i] + PAD_PRESS) {
      down |= 1u << i;
      send(0x99, 36 + i, 100);
    } else if (was && raw < rest[i] + PAD_PRESS / 2) {
      down &= ~(1u << i);
      send(0x89, 36 + i, 0);
    }
  }
  board_gate(down != 0);

  leds.blue = down;
  leds.buttons = board_buttons();
  leds.mode_blue = now / 500 % 2;
  board_leds(&leds);
}

int main(void) {
  board_init();
  usb_midi_init();
  board_stage(11);
  for (int i = 0; i < PADS; i++) {
    rest[i] = board_pad_raw(i);
  }
  board_stage(12);
  board_delay_us(300000);
  for (;;) {
    app_poll();
  }
}
