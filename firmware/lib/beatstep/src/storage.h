// Saving: keeps one record of yours in flash, in 2 places written in turn, so losing power while saving never
// loses it. It's where stock keeps its memories (presets).

#pragma once

#include <stdint.h>

#define STORAGE_MAX 4084  // bytes in a record

// Loads the newest record saved with magic (any number you pick, to tell your records from others). Returns 1
// if there was one, 0 if not (data is left alone).
int storage_load(uint32_t magic, void* data, uint32_t size);

// Saves a record. It stops the CPU for about 40ms for each 1KB (erasing flash), so don't do it while playing.
void storage_save(uint32_t magic, const void* data, uint32_t size);

// Stops saving until it restarts: after something else wrote the storage, like tools/beatstep.py restore.
void storage_freeze(void);
