// USB-MIDI device (class compliant, no driver needed)

#pragma once

#include <stdint.h>

void usb_midi_init(void);

// queue a 4-byte USB-MIDI event packet to send to the computer. Dropped if the queue is full.
void usb_midi_write(const uint8_t packet[4]);

// next 4-byte packet from the computer, returns 0 if there isn't one
int usb_midi_read(uint8_t packet[4]);

// 1 once the computer has set it up
int usb_midi_ready(void);

// 1 while there are packets waiting to go out
int usb_midi_sending(void);
