// The SDK's main loop: USB-MIDI in and out, the SysEx it answers itself, and the panel and pads.

#include "beatstep.h"

#include <string.h>

// SysEx: 0x7D is the ID for non-commercial use
#define SYSEX_ID 0x7D, 0x42, 0x53  // "BS"
#define CMD_VERSION 0x01
#define CMD_READ 0x02
#define CMD_RESTART 0x03
#define CMD_MONITOR 0x04  // F0 7D 42 53 04 on/off F7, see docs/midi.md
#define CMD_KNOB 0x05     // what monitoring sends for each knob turned
#define CMD_FILL 0x06     // F0 7D 42 53 06 o0 o1 [bytes as nibbles] F7: put bytes in the page buffer
#define CMD_WRITE 0x07    // F0 7D 42 53 07 a0-a4 F7: write the page buffer to a storage page

static uint8_t version_major, version_minor;
static int monitoring;
static uint32_t last_ms;

__attribute__((weak)) void app_midi(const uint8_t* message, int length) {
  for (int i = 0; i < length; i++) {
    board_din_write(message[i]);
  }
}
__attribute__((weak)) void app_realtime(uint8_t byte) { (void)byte; }
__attribute__((weak)) void app_sysex(const uint8_t* message, int length) {
  (void)message;
  (void)length;
}
__attribute__((weak)) void app_save(void) {}

// MIDI out

static void usb_packet(uint8_t cin, const uint8_t* bytes, int length) {
  uint8_t p[4] = {cin, 0, 0, 0};
  memcpy(p + 1, bytes, length);
  usb_midi_write(p);
}

void midi_send_usb(const uint8_t* message, int length) {
  uint8_t status = message[0];
  if (status == 0xF0) {
    // SysEx: 3 bytes a packet, the last one says how many it has
    int i = 0;
    for (; length - i > 3; i += 3) {
      usb_packet(0x04, message + i, 3);
    }
    usb_packet(0x04 + (length - i), message + i, length - i);
  } else if (status >= 0xF8) {
    usb_packet(0x0F, message, 1);
  } else {
    usb_packet(status >> 4, message, length);
  }
}

void midi_send(const uint8_t* message, int length) {
  for (int i = 0; i < length; i++) {
    board_din_write(message[i]);
  }
  midi_send_usb(message, length);
}

void beatstep_restart(int to_bootloader) {
  app_save();
  uint32_t start = board_ms();
  while (usb_midi_sending() && board_ms() - start < 200) {
  }
  board_restart(to_bootloader);
}

// SysEx from the computer

static uint8_t sysex[8 + 64 * 2 + 1];
static int sysex_length;  // -1 while ignoring one that's too long

static int sysex_is(const uint8_t* bytes, int length) { return sysex_length == length && !memcmp(sysex, bytes, length); }
static int ours(int length, int cmd) {
  return sysex_length == length && sysex[1] == 0x7D && sysex[2] == 0x42 && sysex[3] == 0x53 && sysex[4] == cmd;
}

// reads flash or RAM, so you can back up what's on it, or look at what it's doing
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
  midi_send_usb(out, 12 + n * 2);
}

// writing storage, for tools/beatstep.py restore: like the bootloader, a 1KB buffer, then a page write
static uint8_t page[1024];
static int page_used;

static void fill_page(void) {
  int offset = sysex[5] | sysex[6] << 7;
  int n = (sysex_length - 8) / 2;
  if ((sysex_length - 8) % 2 || n < 1 || offset + n > (int)sizeof(page)) {
    return;
  }
  if (!page_used) {
    memset(page, 0xFF, sizeof(page));
    page_used = 1;
  }
  for (int i = 0; i < n; i++) {
    page[offset + i] = (sysex[7 + i * 2] & 0x0F) | sysex[8 + i * 2] << 4;
  }
  const uint8_t out[] = {0xF0, SYSEX_ID, CMD_FILL, sysex[5], sysex[6], 0xF7};
  midi_send_usb(out, sizeof(out));
}

static void write_page(void) {
  uint32_t address = 0;
  for (int i = 0; i < 5; i++) {
    address |= (uint32_t)sysex[5 + i] << (7 * i);
  }
  int ok = 0;
  if (address % sizeof(page) == 0 && address >= BOARD_STORAGE_START && address < BOARD_STORAGE_END) {
    if (!page_used) {
      memset(page, 0xFF, sizeof(page));
    }
    storage_freeze();  // what's running must not save over it
    board_flash_write_page(address, page, sizeof(page));
    ok = !memcmp((const void*)address, page, sizeof(page));
  }
  page_used = 0;
  uint8_t out[12];
  memcpy(out, sysex, 10);
  out[10] = ok;
  out[11] = 0xF7;
  midi_send_usb(out, sizeof(out));
}

static void on_sysex(void) {
  // stock's "get ready for an update": Arturia's MIDI Control Center and tools/beatstep.py send it
  static const uint8_t update[] = {0xF0, 0x5A, 0x57, 0x6E, 0x28, 0x3C, 0x4E, 0x3C, 0xF7};
  static const uint8_t version[] = {0xF0, SYSEX_ID, CMD_VERSION, 0xF7};
  static const uint8_t restart[] = {0xF0, SYSEX_ID, CMD_RESTART, 0xF7};

  if (sysex_is(update, sizeof(update))) {
    static const uint8_t replug[] = {0xF0, 0x15, 0xF7};  // stock says "replug me", we restart ourselves
    midi_send_usb(replug, sizeof(replug));
    beatstep_restart(1);
  } else if (sysex_is(restart, sizeof(restart))) {
    midi_send_usb(restart, sizeof(restart));
    beatstep_restart(0);
  } else if (ours(7, CMD_MONITOR)) {
    monitoring = sysex[5];
  } else if (sysex_length == 6 && sysex[1] == 0x7E && sysex[3] == 0x06 && sysex[4] == 0x01) {
    // identity: the same device as stock, with this firmware's version (last part first)
    const uint8_t identity[] = {0xF0, 0x7E, 0x00, 0x06, 0x02, 0x00, 0x20, 0x6B, 0x02, 0x00, 0x06, 0x00,
                                0x00, 0x00, version_minor, version_major, 0xF7};
    midi_send_usb(identity, sizeof(identity));
  } else if (sysex_is(version, sizeof(version))) {
    const uint8_t out[] = {0xF0, SYSEX_ID, CMD_VERSION, version_major, version_minor, 0xF7};
    midi_send_usb(out, sizeof(out));
  } else if (ours(12, CMD_READ)) {
    read_memory();
  } else if (ours(sysex_length, CMD_FILL) && sysex_length >= 10) {
    fill_page();
  } else if (ours(11, CMD_WRITE)) {
    write_page();
  } else {
    app_sysex(sysex, sysex_length);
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
    app_realtime(p[1]);
  } else if (cin == 0x04 || cin == 0x07) {
    sysex_add(p + 1, 3);
  } else if (cin == 0x05 || cin == 0x06) {
    sysex_add(p + 1, cin - 0x04);
  } else if (cin >= 0x08 && cin <= 0x0E) {
    app_midi(p + 1, (cin == 0x0C || cin == 0x0D) ? 2 : 3);
  }
}

// monitoring: what tools/beatstep.py monitor shows

static void monitor(const BeatStepEvents* e) {
  // F0 7D 42 53 04 [6 rows, as 2 nibbles each] [ms, 3 x 7 bits] F7, when the raw panel changes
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
      out[17 + i] = (e->now >> (7 * i)) & 0x7F;
    }
    out[20] = 0xF7;
    midi_send_usb(out, sizeof(out));
  }
  // F0 7D 42 53 05 knob clicks(+64) F7, for each knob turned
  for (int k = 0; k <= KNOBS; k++) {
    if (e->panel.knobs[k]) {
      const uint8_t out[] = {0xF0, SYSEX_ID, CMD_KNOB, (uint8_t)k, (uint8_t)(64 + e->panel.knobs[k]), 0xF7};
      midi_send_usb(out, sizeof(out));
    }
  }
}

void beatstep_init(uint8_t major, uint8_t minor) {
  version_major = major;
  version_minor = minor;
  board_init();
  usb_midi_init();
}

int beatstep_poll(BeatStepEvents* events) {
  uint8_t packet[4];
  while (usb_midi_read(packet)) {
    midi_in(packet);
  }
  board_poll();
  uint32_t now = board_ms();
  if (now == last_ms) {
    return 0;
  }
  last_ms = now;
  events->now = now;
  board_panel_scan(&events->panel);
  pads_poll(&events->pads);
  if (monitoring) {
    monitor(events);
  }
  return 1;
}
