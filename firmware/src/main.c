// Ties the sequencer to the hardware: panel, pads, MIDI (USB and the MIDI out jack), and saving.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "board.h"
#include "seq.h"
#include "usb_midi.h"

#define VERSION_MAJOR 0
#define VERSION_MINOR 1

// pad pressure (12-bit ADC) that counts as a hit, and as let go, above what it reads at rest
#define PAD_PRESS 400
#define PAD_RELEASE 250
#define PAD_FULL 3500    // a hit this hard is velocity 127
#define PAD_ATTACK_MS 3  // how long to look for the peak of a hit

// SysEx: 0x7D is the ID for non-commercial use
#define SYSEX_ID 0x7D, 0x42, 0x53  // "BS"
#define CMD_VERSION 0x01
#define CMD_READ 0x02
#define CMD_RESTART 0x03
#define CMD_MONITOR 0x04  // F0 7D 42 53 04 on/off F7: send the panel's raw rows whenever they change

static Seq seq;
static int monitoring;

// MIDI out

static void usb_packet(uint8_t cin, const uint8_t* bytes, int length) {
  uint8_t p[4] = {cin, 0, 0, 0};
  memcpy(p + 1, bytes, length);
  usb_midi_write(p);
}

// to the computer only
static void usb_send(const uint8_t* bytes, int length) {
  uint8_t status = bytes[0];
  if (status == 0xF0) {
    // SysEx: 3 bytes a packet, the last one says how many it has
    int i = 0;
    for (; length - i > 3; i += 3) {
      usb_packet(0x04, bytes + i, 3);
    }
    usb_packet(0x04 + (length - i), bytes + i, length - i);
  } else if (status >= 0xF8) {
    usb_packet(0x0F, bytes, 1);
  } else {
    usb_packet(status >> 4, bytes, length);
  }
}

// to the computer and the MIDI out jack
static void midi_send(const uint8_t* bytes, int length) {
  for (int i = 0; i < length; i++) {
    board_din_write(bytes[i]);
  }
  usb_send(bytes, length);
}

void seq_out_midi(const uint8_t* bytes, int length) { midi_send(bytes, length); }
void seq_out_gate(int on) { board_gate(on); }
void seq_out_tempo(int bpm) { board_tempo(bpm); }

// saving: 2 pages, written in turn, so a song is never lost by losing power while saving

#define SAVE_MAGIC 0x31514553  // "SEQ1"
#define SAVE_PAGES 2

typedef struct {
  uint32_t magic;
  uint32_t count;
  Song song;
  uint32_t check;
} Saved;

static uint32_t check(const Saved* saved) {
  const uint8_t* bytes = (const uint8_t*)saved;
  uint32_t h = 2166136261u;
  for (uint32_t i = 0; i < offsetof(Saved, check); i++) {
    h = (h ^ bytes[i]) * 16777619u;
  }
  return h;
}

static const Saved* newest_save(void) {
  const Saved* best = 0;
  for (int i = 0; i < SAVE_PAGES; i++) {
    const Saved* saved = (const Saved*)(BOARD_STORAGE_START + i * 1024);
    if (saved->magic == SAVE_MAGIC && saved->check == check(saved) && (!best || saved->count > best->count)) {
      best = saved;
    }
  }
  return best;
}

void seq_out_save(const Song* song) {
  const Saved* last = newest_save();
  static Saved saved;
  saved.magic = SAVE_MAGIC;
  saved.count = last ? last->count + 1 : 0;
  saved.song = *song;
  saved.check = check(&saved);
  uint32_t page = (last && (uint32_t)last == BOARD_STORAGE_START) ? BOARD_STORAGE_START + 1024 : BOARD_STORAGE_START;
  board_flash_write_page(page, &saved, sizeof(saved));
}

// SysEx from the computer

static uint8_t sysex[24];
static int sysex_length;  // -1 while ignoring one that's too long

static int sysex_is(const uint8_t* bytes, int length) { return sysex_length == length && !memcmp(sysex, bytes, length); }

// reads flash, so you can back up what's on it
static void read_flash(void) {
  uint32_t address = 0;
  for (int i = 0; i < 5; i++) {
    address |= (uint32_t)sysex[5 + i] << (7 * i);
  }
  int n = sysex[10];
  if (n < 1 || n > 64 || !((address >= 0x08000000 && address + n <= 0x08010000) || (address >= 0x20000000 && address + n <= 0x20005000))) {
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

// answer, save anything that isn't saved yet, and restart
static void restart(const uint8_t* reply, int length, int to_bootloader) {
  usb_send(reply, length);
  if (seq.dirty) {
    seq_out_save(&seq.song);
  }
  uint32_t start = board_ms();
  while (usb_midi_sending() && board_ms() - start < 200) {
  }
  board_restart(to_bootloader);
}

static void on_sysex(void) {
  // stock's "get ready for an update": Arturia's MIDI Control Center and tools/beatstep.py send it
  static const uint8_t update[] = {0xF0, 0x5A, 0x57, 0x6E, 0x28, 0x3C, 0x4E, 0x3C, 0xF7};
  static const uint8_t version[] = {0xF0, SYSEX_ID, CMD_VERSION, 0xF7};
  static const uint8_t restart_request[] = {0xF0, SYSEX_ID, CMD_RESTART, 0xF7};

  if (sysex_is(update, sizeof(update))) {
    static const uint8_t replug[] = {0xF0, 0x15, 0xF7};
    restart(replug, sizeof(replug), 1);
  } else if (sysex_length == 7 && sysex[1] == 0x7D && sysex[2] == 0x42 && sysex[3] == 0x53 &&
             sysex[4] == CMD_MONITOR) {
    monitoring = sysex[5];
  } else if (sysex_is(restart_request, sizeof(restart_request))) {
    restart(restart_request, sizeof(restart_request), 0);
  } else if (sysex_length == 6 && sysex[1] == 0x7E && sysex[3] == 0x06 && sysex[4] == 0x01) {
    // identity, the same device as stock but an older version, so MIDI Control Center offers to update it
    static const uint8_t identity[] = {0xF0, 0x7E, 0x00, 0x06, 0x02, 0x00, 0x20, 0x6B, 0x02, 0x00, 0x06, 0x00,
                                       0x00, 0x00, VERSION_MINOR, VERSION_MAJOR, 0xF7};  // 0.1.0.0, last part first
    usb_send(identity, sizeof(identity));
  } else if (sysex_is(version, sizeof(version))) {
    const uint8_t out[] = {0xF0, SYSEX_ID, CMD_VERSION, VERSION_MAJOR, VERSION_MINOR, 0xF7};
    usb_send(out, sizeof(out));
  } else if (sysex_length == 12 && sysex[1] == 0x7D && sysex[2] == 0x42 && sysex[3] == 0x53 && sysex[4] == CMD_READ) {
    read_flash();
  }
}

static void sysex_add(const uint8_t* bytes, int n) {
  for (int i = 0; i < n; i++) {
    if (bytes[i] == 0xF0) {
      sysex_length = 0;
    }
    if (sysex_length < 0) {
      continue;
    }
    if (sysex_length == sizeof(sysex)) {
      sysex_length = -1;
      continue;
    }
    sysex[sysex_length++] = bytes[i];
    if (bytes[i] == 0xF7) {
      on_sysex();
      sysex_length = -1;
    }
  }
}

static void midi_in(const uint8_t p[4]) {
  int cin = p[0] & 0x0F;
  if (cin == 0x0F && p[1] >= 0xF8) {
    seq_realtime(&seq, p[1]);
  } else if (cin == 0x04 || cin == 0x07) {
    sysex_add(p + 1, 3);
  } else if (cin == 0x05 || cin == 0x06) {
    sysex_add(p + 1, cin - 0x04);
  } else if (cin >= 0x08 && cin <= 0x0E) {
    // notes etc from the computer go out of the MIDI out jack
    int length = (cin == 0x0C || cin == 0x0D) ? 2 : 3;
    for (int i = 0; i < length; i++) {
      board_din_write(p[1 + i]);
    }
  }
}

// pads: hits are a rise in pressure above what the pad reads at rest

static struct {
  uint16_t rest;
  uint16_t peak;
  uint8_t state;  // 0 up, 1 finding the peak, 2 down
  uint8_t timer;
} pads[PADS];
static int pads_ready;

static void pads_poll(uint32_t now) {
  for (int i = 0; i < PADS; i++) {
    int raw = board_pad_raw(i);
    if (!pads_ready) {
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
          seq_pad(&seq, i, v < 1 ? 1 : v > 127 ? 127
                                               : v,
                  now);
          pads[i].state = 2;
        }
        break;
      default:
        if (raw < pads[i].rest + PAD_RELEASE) {
          seq_pad_release(&seq, i);
          pads[i].state = 0;
        }
    }
  }
  pads_ready = 1;
}

static uint32_t last_ms;

// once around the main loop (not inlined, so scripts/emulate.py can call it)
__attribute__((noinline)) void app_poll(void) {
  while (board_take_tick()) {
    seq_clock(&seq);
  }
  uint8_t packet[4];
  while (usb_midi_read(packet)) {
    midi_in(packet);
  }
  uint32_t now = board_ms();
  if (now != last_ms) {
    last_ms = now;
    PanelEvents events;
    board_panel_scan(&events);
    if (monitoring) {
      // F0 7D 42 53 04 [6 rows, as 2 nibbles each] [ms, 3 x 7 bits] F7
      static uint8_t last[6];
      uint8_t rows[6];
      board_panel_raw(rows);
      if (memcmp(rows, last, 6)) {
        memcpy(last, rows, 6);
        uint8_t out[6 + 12 + 3] = {0xF0, SYSEX_ID, CMD_MONITOR};
        for (int i = 0; i < 6; i++) {
          out[5 + i * 2] = rows[i] & 0x0F;
          out[6 + i * 2] = rows[i] >> 4;
        }
        for (int i = 0; i < 3; i++) {
          out[17 + i] = (now >> (7 * i)) & 0x7F;
        }
        out[20] = 0xF7;
        usb_send(out, sizeof(out));
      }
    }
    for (int b = 0; b < BUTTONS; b++) {
      if (events.pressed & (1u << b)) {
        seq_button(&seq, b, 1);
      }
      if (events.released & (1u << b)) {
        seq_button(&seq, b, 0);
      }
    }
    for (int k = 0; k <= KNOBS; k++) {
      if (events.knobs[k] && monitoring) {
        // F0 7D 42 53 05 knob clicks(+64) F7
        const uint8_t out[] = {0xF0, SYSEX_ID, CMD_MONITOR + 1, (uint8_t)k, (uint8_t)(64 + events.knobs[k]), 0xF7};
        usb_send(out, sizeof(out));
      }
      if (events.knobs[k]) {
        seq_knob(&seq, k, events.knobs[k], now);
      }
    }
    pads_poll(now);
    seq_poll(&seq, now);
  }
  Leds leds;
  seq_leds(&seq, &leds);
  board_leds(&leds);
  board_poll();
}

int main(void) {
  board_init();
  usb_midi_init();
  board_stage(11);
  const Saved* saved = newest_save();
  seq_init(&seq, saved ? &saved->song : 0);
  board_stage(12);
  for (;;) {
    app_poll();
  }
}
