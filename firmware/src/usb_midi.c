// USB-MIDI on the STM32F103's full-speed USB device (RM0008 chapter 23). PA8 turns on the D+ pull-up.
//
// Endpoint 0 is control, endpoint 1 is bulk MIDI both ways. Everything happens in the USB interrupt,
// and the main loop talks to it through 2 queues.

#include "usb_midi.h"

#include <string.h>

#include "board.h"
#include "stm32f103.h"

// the same as stock, so Arturia's MIDI Control Center and tools/beatstep.py still find it to update it
#define USB_VID 0x1C75
#define USB_PID 0x0206

// endpoint register bits
#define EP_CTR_RX 0x8000
#define EP_DTOG_RX 0x4000
#define EP_STAT_RX 0x3000
#define EP_SETUP 0x0800
#define EP_TYPE_CONTROL 0x0200
#define EP_RW 0x070F  // type, kind, address: plain read/write
#define EP_CTR_TX 0x0080
#define EP_DTOG_TX 0x0040
#define EP_STAT_TX 0x0030
#define STALL 1
#define NAK 2
#define VALID 3

#define ISTR_CTR 0x8000
#define ISTR_RESET 0x0400
#define ISTR_SUSP 0x0800
#define ISTR_WKUP 0x1000
#define ISTR_DIR 0x0010

// packet memory layout (byte offsets): buffer table, then 64 bytes per buffer
#define PMA_EP0_RX 0x40
#define PMA_EP0_TX 0x80
#define PMA_EP1_RX 0xC0
#define PMA_EP1_TX 0x100
#define RX_64 0x8400  // COUNT_RX: 2 blocks of 32 bytes

#define BT_ADDR_TX(ep) USB_PMA[(ep) * 4 + 0]
#define BT_COUNT_TX(ep) USB_PMA[(ep) * 4 + 1]
#define BT_ADDR_RX(ep) USB_PMA[(ep) * 4 + 2]
#define BT_COUNT_RX(ep) USB_PMA[(ep) * 4 + 3]

static const uint8_t device_descriptor[] = {
    18,
    1,
    0x00,
    0x02,  // USB 2.0 (full speed), like stock
    0,
    0,
    0,
    64,  // class is in the interfaces
    USB_VID & 0xFF,
    USB_VID >> 8,
    USB_PID & 0xFF,
    USB_PID >> 8,
    0x00,
    0x01,  // version 1.0
    1,
    2,
    0,  // manufacturer, product, no serial
    1,
};

// from the USB MIDI 1.0 spec, appendix B: 1 MIDI in & out, each with an embedded and an external jack
static const uint8_t config_descriptor[] = {
    9,
    2,
    101,
    0,
    2,
    1,
    0,
    0x80,
    50,  // 2 interfaces, bus powered, 100mA (like stock)
    // audio control
    9,
    4,
    0,
    0,
    0,
    1,
    1,
    0,
    0,
    9,
    0x24,
    1,
    0x00,
    0x01,
    9,
    0,
    1,
    1,
    // MIDI streaming
    9,
    4,
    1,
    0,
    2,
    1,
    3,
    0,
    0,
    7,
    0x24,
    1,
    0x00,
    0x01,
    65,
    0,
    6,
    0x24,
    2,
    1,
    1,
    0,  // in jack 1, embedded (from the computer)
    6,
    0x24,
    2,
    2,
    2,
    0,  // in jack 2, external
    9,
    0x24,
    3,
    1,
    3,
    1,
    2,
    1,
    0,  // out jack 3, embedded (to the computer), from jack 2
    9,
    0x24,
    3,
    2,
    4,
    1,
    1,
    1,
    0,  // out jack 4, external (the MIDI out), from jack 1
    9,
    5,
    0x01,
    2,
    64,
    0,
    0,
    0,
    0,  // bulk out
    5,
    0x25,
    1,
    1,
    1,
    9,
    5,
    0x81,
    2,
    64,
    0,
    0,
    0,
    0,  // bulk in
    5,
    0x25,
    1,
    1,
    3,
};

static const char* const strings[] = {"", "Arturia", "Arturia BeatStep"};

// queues of 4-byte packets, each written by one side and read by the other
#define TX_SIZE 128
#define RX_SIZE 64
static uint8_t tx_queue[TX_SIZE][4];
static volatile uint8_t tx_head, tx_tail;
static uint8_t rx_queue[RX_SIZE][4];
static volatile uint8_t rx_head, rx_tail;
static volatile uint8_t tx_busy;
static volatile uint8_t configured;

// control transfer in progress
static const uint8_t* ctl_data;
static uint16_t ctl_left;
static uint8_t ctl_zlp, ctl_more, pending_address;
static uint8_t ctl_buffer[64];

static void pma_write(uint32_t offset, const uint8_t* data, uint32_t n) {
  for (uint32_t i = 0; i < n; i += 2) {
    USB_PMA[(offset + i) / 2] = data[i] | (i + 1 < n ? data[i + 1] << 8 : 0);
  }
}

static void pma_read(uint32_t offset, uint8_t* data, uint32_t n) {
  for (uint32_t i = 0; i < n; i += 2) {
    uint32_t word = USB_PMA[(offset + i) / 2];
    data[i] = word & 0xFF;
    if (i + 1 < n) {
      data[i + 1] = (word >> 8) & 0xFF;
    }
  }
}

// STAT and DTOG bits flip when written with 1, CTR bits clear when written with 0
static void ep_tx(int ep, uint32_t stat) {
  uint32_t r = USB_EPR(ep);
  USB_EPR(ep) = (r & EP_RW) | EP_CTR_RX | EP_CTR_TX | ((r ^ (stat << 4)) & EP_STAT_TX);
}

static void ep_rx(int ep, uint32_t stat) {
  uint32_t r = USB_EPR(ep);
  USB_EPR(ep) = (r & EP_RW) | EP_CTR_RX | EP_CTR_TX | ((r ^ (stat << 12)) & EP_STAT_RX);
}

static void ep_init(int ep, uint32_t type, uint32_t rx, uint32_t tx) {
  uint32_t r = USB_EPR(ep);
  uint32_t want = (rx << 12) | (tx << 4);  // and both DTOGs 0
  USB_EPR(ep) = type | ep | EP_CTR_RX | EP_CTR_TX | ((r ^ want) & (EP_STAT_RX | EP_STAT_TX | EP_DTOG_RX | EP_DTOG_TX));
}

static void ep_clear_rx(int ep) { USB_EPR(ep) = (USB_EPR(ep) & EP_RW) | EP_CTR_TX; }
static void ep_clear_tx(int ep) { USB_EPR(ep) = (USB_EPR(ep) & EP_RW) | EP_CTR_RX; }

// send the next (up to) 64 bytes of a control transfer
static void ep0_continue(void) {
  uint16_t n = ctl_left < 64 ? ctl_left : 64;
  pma_write(PMA_EP0_TX, ctl_data, n);
  BT_COUNT_TX(0) = n;
  ctl_data += n;
  ctl_left -= n;
  ctl_more = n == 64 && (ctl_left || ctl_zlp);
  if (n < 64) {
    ctl_zlp = 0;
  }
  if (!ctl_left && n == 64) {
    ctl_zlp = 0;  // the zero-length packet is the next one
  }
  ep_tx(0, VALID);
}

static void ep0_send(const uint8_t* data, uint16_t length, uint16_t asked) {
  if (length > asked) {
    length = asked;
  }
  ctl_data = data;
  ctl_left = length;
  ctl_zlp = length < asked && length % 64 == 0;
  ep0_continue();
}

static uint16_t string_descriptor(int index) {
  if (index == 0) {
    ctl_buffer[2] = 0x09;  // US English
    ctl_buffer[3] = 0x04;
  } else {
    const char* s = strings[index];
    int i = 0;
    for (; s[i] && i < 30; i++) {
      ctl_buffer[2 + i * 2] = s[i];
      ctl_buffer[3 + i * 2] = 0;
    }
    ctl_buffer[0] = 2 + i * 2;
  }
  if (index == 0) {
    ctl_buffer[0] = 4;
  }
  ctl_buffer[1] = 3;
  return ctl_buffer[0];
}

static void configure_ep1(void) {
  BT_ADDR_TX(1) = PMA_EP1_TX;
  BT_COUNT_TX(1) = 0;
  BT_ADDR_RX(1) = PMA_EP1_RX;
  BT_COUNT_RX(1) = RX_64;
  ep_init(1, 0, VALID, NAK);
  tx_busy = 0;
}

static void setup(void) {
  uint8_t s[8];
  pma_read(PMA_EP0_RX, s, 8);
  ep_clear_rx(0);
  uint8_t type = s[0], request = s[1];
  uint16_t value = s[2] | s[3] << 8, length = s[6] | s[7] << 8;
  ctl_more = 0;

  int ok = 1;
  if ((type & 0x60) != 0) {
    ok = 0;                   // no class or vendor requests
  } else if (request == 6) {  // GET_DESCRIPTOR
    int kind = value >> 8, index = value & 0xFF;
    if (kind == 1) {
      ep0_send(device_descriptor, sizeof(device_descriptor), length);
    } else if (kind == 2) {
      ep0_send(config_descriptor, sizeof(config_descriptor), length);
    } else if (kind == 3 && index < 3) {
      ep0_send(ctl_buffer, string_descriptor(index), length);
    } else {
      ok = 0;
    }
  } else if (request == 5) {  // SET_ADDRESS, takes effect after the status stage
    pending_address = value & 0x7F;
    ep0_send(0, 0, 0);
  } else if (request == 9) {  // SET_CONFIGURATION
    configured = value & 0xFF;
    if (configured) {
      configure_ep1();
    }
    ep0_send(0, 0, 0);
  } else if (request == 8) {  // GET_CONFIGURATION
    ctl_buffer[0] = configured;
    ep0_send(ctl_buffer, 1, length);
  } else if (request == 0) {  // GET_STATUS
    ctl_buffer[0] = ctl_buffer[1] = 0;
    ep0_send(ctl_buffer, 2, length);
  } else if (request == 10) {  // GET_INTERFACE
    ctl_buffer[0] = 0;
    ep0_send(ctl_buffer, 1, length);
  } else if (request == 1 || request == 3 || request == 11) {  // CLEAR/SET_FEATURE, SET_INTERFACE
    ep0_send(0, 0, 0);
  } else {
    ok = 0;
  }
  if (!ok) {
    ep_tx(0, STALL);
  }
  ep_rx(0, VALID);
}

static void reset(void) {
  USB_BTABLE = 0;
  BT_ADDR_TX(0) = PMA_EP0_TX;
  BT_COUNT_TX(0) = 0;
  BT_ADDR_RX(0) = PMA_EP0_RX;
  BT_COUNT_RX(0) = RX_64;
  ep_init(0, EP_TYPE_CONTROL, VALID, NAK);
  USB_DADDR = 0x80;
  configured = 0;
  pending_address = 0;
  tx_busy = 0;
}

// send queued packets, if endpoint 1 isn't already busy. Interrupts must be off, or this is the interrupt.
static void kick(void) {
  if (!configured || tx_busy || tx_head == tx_tail) {
    return;
  }
  uint8_t buffer[64];
  int n = 0;
  while (n < 64 && tx_head != tx_tail) {
    memcpy(buffer + n, tx_queue[tx_tail], 4);
    tx_tail = (tx_tail + 1) % TX_SIZE;
    n += 4;
  }
  pma_write(PMA_EP1_TX, buffer, n);
  BT_COUNT_TX(1) = n;
  tx_busy = 1;
  ep_tx(1, VALID);
}

static void ep1_received(void) {
  uint8_t buffer[64];
  int n = BT_COUNT_RX(1) & 0x3FF;
  if (n > 64) {
    n = 64;
  }
  pma_read(PMA_EP1_RX, buffer, n);
  ep_clear_rx(1);
  for (int i = 0; i + 4 <= n; i += 4) {
    uint8_t next = (rx_head + 1) % RX_SIZE;
    if (next != rx_tail && buffer[i]) {
      memcpy(rx_queue[rx_head], buffer + i, 4);
      rx_head = next;
    }
  }
  ep_rx(1, VALID);
}

void USB_LP_IRQHandler(void) {
  uint32_t istr = USB_ISTR;
  if (istr & ISTR_RESET) {
    USB_ISTR = (uint16_t)~ISTR_RESET;
    reset();
  }
  while ((istr = USB_ISTR) & ISTR_CTR) {
    int ep = istr & 0xF;
    uint32_t r = USB_EPR(ep);
    if (ep == 0) {
      if (r & EP_CTR_RX) {
        if (r & EP_SETUP) {
          setup();
        } else {
          ep_clear_rx(0);  // status stage of an IN transfer
          ep_rx(0, VALID);
        }
      } else if (r & EP_CTR_TX) {
        ep_clear_tx(0);
        if (pending_address) {
          USB_DADDR = 0x80 | pending_address;
          pending_address = 0;
        }
        if (ctl_more) {
          ep0_continue();
        }
      }
    } else if (ep == 1) {
      if (r & EP_CTR_RX) {
        ep1_received();
      }
      if (r & EP_CTR_TX) {
        ep_clear_tx(1);
        tx_busy = 0;
        kick();
      }
    } else {
      USB_EPR(ep) = USB_EPR(ep) & EP_RW;  // not ours, shouldn't happen
    }
  }
  if (istr & (ISTR_SUSP | ISTR_WKUP)) {
    USB_ISTR = (uint16_t)~(ISTR_SUSP | ISTR_WKUP);
  }
}

void usb_midi_init(void) {
  // power on and reset the USB block. PA8 is already low, so the computer sees us unplugged.
  RCC_APB1RSTR |= 1u << 23;
  RCC_APB1RSTR &= ~(1u << 23);
  board_delay_us(10000);
  USB_CNTR = 1;  // reset, powered
  board_delay_us(10);
  USB_CNTR = 0;
  USB_ISTR = 0;
  reset();
  USB_CNTR = 0x8000 | 0x0400;  // interrupts for transfers and resets
  NVIC_ISER0 = 1u << IRQ_USB_LP;
  GPIO_BSRR(GPIOA) = 1u << 8;  // pull D+ up: plugged in
}

void usb_midi_write(const uint8_t packet[4]) {
  uint8_t next = (tx_head + 1) % TX_SIZE;
  if (!configured || next == tx_tail) {
    return;
  }
  memcpy(tx_queue[tx_head], packet, 4);
  tx_head = next;
  irq_off();
  kick();
  irq_on();
}

int usb_midi_read(uint8_t packet[4]) {
  if (rx_head == rx_tail) {
    return 0;
  }
  memcpy(packet, rx_queue[rx_tail], 4);
  rx_tail = (rx_tail + 1) % RX_SIZE;
  return 1;
}

int usb_midi_ready(void) { return configured; }

int usb_midi_sending(void) { return tx_busy || tx_head != tx_tail; }
