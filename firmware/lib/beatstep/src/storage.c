#include "storage.h"

#include <stddef.h>
#include <string.h>

#include "board.h"

#define PAGES 2
#define PAGE_SIZE 1024

// a page: magic, count (higher is newer), the data, then a hash of all that
typedef struct {
  uint32_t magic;
  uint32_t count;
  uint8_t data[STORAGE_MAX];
} Record;

static uint32_t hash(const uint8_t* bytes, uint32_t n) {
  uint32_t h = 2166136261u;
  for (uint32_t i = 0; i < n; i++) {
    h = (h ^ bytes[i]) * 16777619u;
  }
  return h;
}

static uint32_t check_at(uint32_t size) { return 8 + ((size + 3) & ~3u); }

static const Record* newest(uint32_t magic, uint32_t size) {
  const Record* best = 0;
  for (int i = 0; i < PAGES; i++) {
    const Record* r = (const Record*)(BOARD_STORAGE_START + i * PAGE_SIZE);
    uint32_t at = check_at(size);
    if (r->magic == magic && *(const uint32_t*)((const uint8_t*)r + at) == hash((const uint8_t*)r, at) &&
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
  if (size > STORAGE_MAX) {
    return;
  }
  static uint32_t page[PAGE_SIZE / 4];
  const Record* last = newest(magic, size);
  Record* r = (Record*)page;
  memset(page, 0xFF, sizeof(page));
  r->magic = magic;
  r->count = last ? last->count + 1 : 0;
  memcpy(r->data, data, size);
  uint32_t at = check_at(size);
  page[at / 4] = hash((const uint8_t*)page, at);
  uint32_t address = (last && (uint32_t)last == BOARD_STORAGE_START) ? BOARD_STORAGE_START + PAGE_SIZE : BOARD_STORAGE_START;
  board_flash_write_page(address, page, at + 4);
}
