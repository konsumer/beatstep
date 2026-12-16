#include "storage.h"

#include <stddef.h>
#include <string.h>

#include "board.h"

#define PAGE_SIZE 1024
#define SLOT_SIZE 4096  // 2 of these, then the crash page
#define SLOTS 2

// a slot: magic, count (higher is newer), the data, then a hash of all that
typedef struct {
  uint32_t magic;
  uint32_t count;
  uint8_t data[STORAGE_MAX];
} Record;

static int frozen;

void storage_freeze(void) { frozen = 1; }

static uint32_t hash(uint32_t h, const uint8_t* bytes, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    h = (h ^ bytes[i]) * 16777619u;
  }
  return h;
}

static uint32_t check_at(uint32_t size) { return 8 + ((size + 3) & ~3u); }

static const Record* newest(uint32_t magic, uint32_t size) {
  const Record* best = 0;
  for (int i = 0; i < SLOTS; i++) {
    const Record* r = (const Record*)(BOARD_STORAGE_START + i * SLOT_SIZE);
    uint32_t at = check_at(size);
    if (r->magic == magic && *(const uint32_t*)((const uint8_t*)r + at) == hash(2166136261u, (const uint8_t*)r, at) &&
        (!best || r->count > best->count)) {
      best = r;
    }
  }
  return best;
}

int storage_load(uint32_t magic, void* data, uint32_t size) {
  if (size > STORAGE_MAX) {
    return 0;
  }
  const Record* r = newest(magic, size);
  if (!r) {
    return 0;
  }
  memcpy(data, r->data, size);
  return 1;
}

void storage_save(uint32_t magic, const void* data, uint32_t size) {
  if (size > STORAGE_MAX || frozen) {
    return;
  }
  const Record* last = newest(magic, size);
  uint32_t header[2] = {magic, last ? last->count + 1 : 0};
  uint32_t at = check_at(size);
  uint32_t check = hash(hash(2166136261u, (const uint8_t*)header, 8), data, size);
  static const uint8_t pad[3] = {0, 0, 0};
  check = hash(check, pad, at - 8 - size);
  // the record is [header][data][0-3 bytes of 0][check], written a page at a time into the other slot
  uint32_t slot = (last && (uint32_t)last == BOARD_STORAGE_START) ? BOARD_STORAGE_START + SLOT_SIZE : BOARD_STORAGE_START;
  static uint8_t page[PAGE_SIZE];
  for (uint32_t offset = 0; offset < at + 4; offset += PAGE_SIZE) {
    memset(page, 0xFF, sizeof(page));
    uint32_t n = 0;
    for (; n < PAGE_SIZE && offset + n < at + 4; n++) {
      uint32_t i = offset + n;
      page[n] = i < 8          ? ((const uint8_t*)header)[i]
                : i < 8 + size ? ((const uint8_t*)data)[i - 8]
                : i < at       ? 0
                               : ((const uint8_t*)&check)[i - at];
    }
    board_flash_write_page(slot + offset, page, n);
  }
}
