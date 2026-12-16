// BeatStep hardware. Found by disassembling Arturia's firmware 1.2.0.3, see docs/hardware.md.

#include "board.h"

#include <string.h>

#include "stm32f103.h"

// Arturia's bootloader waits for an update when this is at the start of the last flash page
#define UPDATE_FLAG_PAGE 0x0800FC00
static const uint8_t update_flag[8] = {0x55, 0x5A, 0xA5, 0xAA, 0x59, 0x95, 0x3A, 0xA3};

static volatile uint32_t ms;
static volatile uint32_t ticks;
static uint32_t ticks_taken;

void SysTick_Handler(void) { ms++; }

void TIM2_IRQHandler(void) {
  TIM_SR(TIM2) = 0;
  ticks++;
}

uint32_t board_ms(void) { return ms; }

void board_delay_us(uint32_t us) {
  for (uint32_t n = us * 18; n; n--) {
    __asm volatile("nop");
  }
}

BoardBoot board_boot;

// wait for (reg & mask) == value, for a while. Records a timeout in board_boot.timeouts.
static int wait_for(volatile uint32_t* reg, uint32_t mask, uint32_t value, uint32_t bit) {
  for (uint32_t i = 0; i < 2000000; i++) {
    if ((*reg & mask) == value) {
      return 1;
    }
  }
  board_boot.timeouts |= bit;
  return 0;
}

// 8MHz crystal, PLL x9: 72MHz core, 36MHz APB1, 48MHz USB, 12MHz ADC
static void clock_init(void) {
  board_boot.rcc_cr = RCC_CR;  // how the bootloader left the clocks
  board_boot.rcc_cfgr = RCC_CFGR;
  // the bootloader may already be running on the PLL, which can't change while it's in use. Go to the
  // internal 8MHz clock first (turning it on, in case it's off).
  RCC_CR |= 1u << 0;
  wait_for(&RCC_CR, 1u << 1, 1u << 1, BOOT_HSI);
  RCC_CFGR &= ~3u;
  wait_for(&RCC_CFGR, 0xC, 0, BOOT_SWITCH_HSI);
  RCC_CR &= ~(1u << 24);
  wait_for(&RCC_CR, 1u << 25, 0, BOOT_PLL_OFF);
  FLASH_ACR = 0x12;  // 2 wait states, prefetch
  RCC_CR |= 1u << 16;
  if (wait_for(&RCC_CR, 1u << 17, 1u << 17, BOOT_HSE)) {
    RCC_CFGR = (7u << 18) | (1u << 16) | (2u << 14) | (4u << 8);
  } else {
    // no crystal: the internal clock / 2 x 12 is 48MHz, for the core and USB
    RCC_CR &= ~(1u << 16);
    RCC_CFGR = (1u << 22) | (10u << 18) | (2u << 14) | (4u << 8);
  }
  RCC_CR |= 1u << 24;
  if (wait_for(&RCC_CR, 1u << 25, 1u << 25, BOOT_PLL)) {
    RCC_CFGR |= 2;
    wait_for(&RCC_CFGR, 0xC, 0x8, BOOT_SWITCH_PLL);
  }
  board_boot.rcc_cr_after = RCC_CR;
  board_boot.rcc_cfgr_after = RCC_CFGR;

  DMA1_CCR1 = 0;
  // AFIO, GPIOA-E, ADC1/2, TIM1, SPI1, USART1. Then TIM2-4, SPI2, USART2/3, I2C1/2, USB, CAN
  RCC_APB2RSTR = 0x5E7D;
  RCC_APB2RSTR = 0;
  RCC_APB1RSTR = 0x02E64007;
  RCC_APB1RSTR = 0;

  RCC_AHBENR |= 1u << 0;  // DMA1
  // AFIO, GPIOA-D, ADC1, USART1
  RCC_APB2ENR |= (1u << 0) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 9) | (1u << 14);
  // TIM2, TIM3, USB
  RCC_APB1ENR |= (1u << 0) | (1u << 1) | (1u << 23);

  SYST_RVR = 72000 - 1;
  SYST_CVR = 0;
  SYST_CSR = 7;
}

static void gpio_init(void) {
  // keep SWD (on JP1) but free the JTAG-only pins, and put TIM3 CH1/CH2 on PC6/PC7
  AFIO_MAPR = (2u << 24) | (3u << 10);

  // PA0-7 pads (analog), PA8 USB pull-up, PA9 MIDI out, PA10 + PA15 LED latches, PA11/12 USB
  GPIO_BSRR(GPIOA) = (1u << 10) | (1u << 15) | (1u << (8 + 16));
  GPIO_CRL(GPIOA) = 0x00000000;
  GPIO_CRH(GPIOA) = 0x344443B3;

  // PB0/1 pads, PB2 high (as stock), PB5 + PB8 LED latches, PB9 gate, PB10-15 panel rows
  GPIO_BSRR(GPIOB) = (0x3Fu << 10) | (1u << 2) | (1u << 5) | (1u << 8) | (1u << (9 + 16));
  GPIO_CRL(GPIOB) = 0x33333300;
  GPIO_CRH(GPIOB) = 0x33333333;

  // PC0-5 pads, PC6/7 CV (PWM), PC8-15 panel columns and the LED data bus
  GPIO_BSRR(GPIOC) = 0xFF00;
  GPIO_CRL(GPIOC) = 0xBB000000;
  GPIO_CRH(GPIOC) = 0x88888888;

  // PD2 LED latch
  GPIO_BSRR(GPIOD) = 1u << 2;
  GPIO_CRL(GPIOD) = 0x44444344;
}

// pad pressure, written by DMA from the ADC, which scans every pad over and over
static volatile uint16_t pad_raw[PADS];

static void pads_init(void) {
  DMA1_CCR1 = 0;
  DMA1_CPAR1 = ADC1_DR_ADDR;
  DMA1_CMAR1 = (uint32_t)pad_raw;
  DMA1_CNDTR1 = PADS;
  // 16-bit, increment memory, circular, high priority
  DMA1_CCR1 = (2u << 12) | (1u << 10) | (1u << 8) | (1u << 7) | (1u << 5) | 1;

  // pad n is ADC channel 15-n: PC5..PC0, PB1, PB0, PA7..PA0
  uint32_t sqr[3] = {0, 0, 15u << 20};
  for (int rank = 0; rank < PADS; rank++) {
    sqr[rank / 6] |= (uint32_t)(15 - rank) << (5 * (rank % 6));
  }
  ADC1_SQR3 = sqr[0];
  ADC1_SQR2 = sqr[1];
  ADC1_SQR1 = sqr[2];
  ADC1_SMPR1 = 0x00FFFFFF;  // the slowest sample time, the pads are high impedance
  ADC1_SMPR2 = 0x3FFFFFFF;
  ADC1_CR1 = 1u << 8;  // scan

  ADC1_CR2 = 1;  // on
  board_delay_us(10);
  ADC1_CR2 |= 1u << 3;  // reset calibration
  while (ADC1_CR2 & (1u << 3)) {
  }
  ADC1_CR2 |= 1u << 2;  // calibrate
  while (ADC1_CR2 & (1u << 2)) {
  }
  // continuous, DMA, software trigger
  ADC1_CR2 = 1 | (1u << 1) | (1u << 8) | (7u << 17) | (1u << 20);
  ADC1_CR2 |= 1u << 22;
}

uint16_t board_pad_raw(int pad) { return pad_raw[pad]; }

static void timers_init(void) {
  // CV: 2 PWM outputs, high and low byte of the value, mixed by the analog side
  TIM_PSC(TIM3) = 0;
  TIM_ARR(TIM3) = 0xFE;
  TIM_CCMR1(TIM3) = 0x6868;
  TIM_CCER(TIM3) = 0x11;
  TIM_EGR(TIM3) = 1;
  TIM_CR1(TIM3) = 0x81;

  // MIDI clock: TIM2 counts at 100kHz
  TIM_PSC(TIM2) = 720 - 1;
  board_tempo(120);
  TIM_EGR(TIM2) = 1;
  TIM_SR(TIM2) = 0;
  TIM_DIER(TIM2) = 1;
  TIM_CR1(TIM2) = 0x81;
  NVIC_ISER0 = 1u << IRQ_TIM2;
}

void board_tempo(int bpm) { TIM_ARR(TIM2) = 250000 / bpm - 1; }

int board_take_tick(void) {
  if (ticks == ticks_taken) {
    return 0;
  }
  ticks_taken++;
  return 1;
}

void board_cv(uint16_t value) {
  TIM_CCR1(TIM3) = value >> 8;
  TIM_CCR2(TIM3) = value & 0xFF;
}

void board_gate(int on) { GPIO_BSRR(GPIOB) = on ? 1u << 9 : 1u << (9 + 16); }

// MIDI out jack

static uint8_t din[256];
static uint8_t din_head, din_tail;

static void din_init(void) {
  USART1_BRR = 72000000 / 31250;
  USART1_CR1 = (1u << 13) | (1u << 3);
}

void board_din_write(uint8_t byte) {
  if ((uint8_t)(din_head + 1) != din_tail) {
    din[din_head++] = byte;
  }
}

void board_poll(void) {
  board_knobs_poll();
  if (din_head != din_tail && (USART1_SR & (1u << 7))) {
    USART1_DR = din[din_tail++];
  }
}

// Panel: a matrix of 6 rows (PB10-15, pulled low one at a time) by 8 columns (PC8-15, low when closed).
// Rows 0-3 have 4 encoders each, row 4 has the LEVEL/RATE encoder, row 5 has the buttons.

static const uint8_t row_group[4] = {1, 3, 0, 2};
static uint8_t buttons_raw, buttons_now, buttons_count;
static uint8_t rows_raw[6];

void board_panel_raw(uint8_t rows[6]) { memcpy(rows, rows_raw, 6); }

static uint8_t scan_row(int row) {
  GPIO_BSRR(GPIOB) = ((0x3Fu << 10) & ~(1u << (10 + row))) | (1u << (10 + row + 16));
  board_delay_us(3);
  uint8_t bits = ~(GPIO_IDR(GPIOC) >> 8) & 0xFF;
  GPIO_BSRR(GPIOB) = 0x3Fu << 10;
  return bits;
}

// Encoders: contacts A and B, as a state (A << 1 | B); clockwise goes 0 -> 2 -> 3 -> 1 -> 0. Their contacts
// are noisy: closed ones keep reading open for a moment (never the other way), for up to a few milliseconds
// on LEVEL/RATE and sometimes over 10ms on the small knobs, but mostly 1-2ms, often both contacts at once (the
// common one bouncing). Turned fast, a small knob's states last 3ms or more. So they're read as often as
// possible, and a contact counts as closed as soon as it reads closed for KNOB_CLOSE_US, but as open only once
// it has read open for a while. A jump of both contacts at once is ignored, so a dropout always undoes itself
// (whatever it adds, coming back takes away). Each step of the cycle counts, KNOB_STEPS of them make a click,
// and a click the other way within KNOB_REVERSE_MS of one is noise (nobody turns back that fast).
#define KNOB_CLOSE_US 150
#define KNOB_OPEN_US 2000
#define RATE_OPEN_US 5000
#define KNOB_STEPS 2
#define KNOB_REVERSE_MS 40
static struct {
  uint8_t state;    // debounced
  uint8_t pending;  // contacts that read differently from state
  int8_t steps;
  int8_t last;        // the last click: +1, -1, or 0
  uint32_t since[2];  // when each contact started reading differently (B, A)
  uint32_t clicked;   // when, in us
} knob[KNOBS + 1];
static int8_t knob_clicks[KNOBS + 1];

static uint32_t micros(void) {
  uint32_t m, v;
  do {
    m = ms;
    v = SYST_CVR;
  } while (m != ms);
  return m * 1000 + (72000 - 1 - v) / 72;
}

static void knob_sample(int k, int a, int b, uint32_t now) {
  static const int8_t step[4][4] = {
      // from (rows) to (columns): +1 clockwise, -1 not, 0 if it skipped a state
      {0, -1, 1, 0},
      {1, 0, 0, -1},
      {-1, 0, 0, 1},
      {0, 1, -1, 0},
  };
  uint8_t raw = a << 1 | b;
  uint8_t s = knob[k].state;
  for (int c = 0; c < 2; c++) {
    uint8_t bit = 1u << c;
    if ((raw & bit) == (knob[k].state & bit)) {
      knob[k].pending &= ~bit;
    } else if (!(knob[k].pending & bit)) {
      knob[k].pending |= bit;
      knob[k].since[c] = now;
    } else if (now - knob[k].since[c] >= ((raw & bit) ? KNOB_CLOSE_US : k == KNOB_RATE ? RATE_OPEN_US
                                                                                       : KNOB_OPEN_US)) {
      knob[k].pending &= ~bit;
      s ^= bit;
    }
  }
  if (s == knob[k].state || !step[knob[k].state][s]) {
    return;  // nothing changed, or both contacts did at once
  }
  knob[k].steps += step[knob[k].state][s];
  knob[k].state = s;
  if (knob[k].steps >= KNOB_STEPS || knob[k].steps <= -KNOB_STEPS) {
    int8_t dir = knob[k].steps > 0 ? 1 : -1;
    knob[k].steps = 0;
    if (knob[k].last == -dir && now - knob[k].clicked < KNOB_REVERSE_MS * 1000) {
      return;
    }
    knob[k].last = dir;
    knob[k].clicked = now;
    knob_clicks[k] += dir;
  }
}

void board_knobs_poll(void) {
  GPIO_BSRR(GPIOC) = 0xFF00;  // pull-ups (the LED bus changes them)
  uint32_t now = micros();
  for (int row = 0; row < 5; row++) {
    uint8_t bits = rows_raw[row] = scan_row(row);
    if (row == 4) {
      knob_sample(KNOB_RATE, (bits >> 1) & 1, bits & 1, now);
      break;
    }
    for (int pair = 0; pair < 4; pair++) {
      knob_sample(row_group[row] * 4 + 3 - pair, (bits >> (pair * 2)) & 1, (bits >> (pair * 2 + 1)) & 1, now);
    }
  }
}

void board_panel_scan(PanelEvents* events) {
  memset(events, 0, sizeof(*events));
  board_knobs_poll();
  memcpy(events->knobs, knob_clicks, sizeof(knob_clicks));
  memset(knob_clicks, 0, sizeof(knob_clicks));

  // buttons count once they read the same 3 times in a row
  GPIO_BSRR(GPIOC) = 0xFF00;
  uint8_t bits = rows_raw[5] = scan_row(5);
  if (bits != buttons_raw) {
    buttons_raw = bits;
    buttons_count = 0;
  } else if (buttons_count < 3 && ++buttons_count == 3) {
    events->pressed = bits & ~buttons_now;
    events->released = buttons_now & ~bits;
    buttons_now = bits;
  }
}

uint8_t board_buttons(void) { return buttons_now; }

// LEDs: 5 octal latches on the PC8-15 bus, each with its own clock pin. 0 lights an LED.
// Latches 0-3 have 4 pads each, 2 bits per pad (red, blue). Latch 4 has the buttons.

static const struct {
  uint32_t port;
  uint32_t pin;
} latch[5] = {{GPIOB, 5}, {GPIOA, 10}, {GPIOA, 15}, {GPIOD, 2}, {GPIOB, 8}};

// bit in latch 4 for each button
static const int8_t button_led[BUTTONS] = {
    [BUTTON_CHAN] = 1,
    [BUTTON_STORE] = 2,
    [BUTTON_SYNC] = 4,
    [BUTTON_PLAY] = 7,
    [BUTTON_SHIFT] = 0,
    [BUTTON_RECALL] = 3,
    [BUTTON_MODE] = -1,
    [BUTTON_STOP] = -1,
};
#define MODE_RED_BIT 5
#define MODE_BLUE_BIT 6

static uint8_t latched[5];
static int leds_written;

void board_leds(const Leds* leds) {
  uint8_t bytes[5] = {0, 0, 0, 0, 0};
  for (int pad = 0; pad < PADS; pad++) {
    int bit = (pad % 4) * 2;
    bytes[pad / 4] |= (((leds->red >> pad) & 1) << bit) | (((leds->blue >> pad) & 1) << (bit + 1));
  }
  for (int b = 0; b < BUTTONS; b++) {
    if (button_led[b] >= 0 && (leds->buttons >> b) & 1) {
      bytes[4] |= 1u << button_led[b];
    }
  }
  bytes[4] |= (leds->mode_red ? 1u << MODE_RED_BIT : 0) | (leds->mode_blue ? 1u << MODE_BLUE_BIT : 0);
  for (int i = 0; i < 5; i++) {
    bytes[i] = ~bytes[i];
  }
  if (leds_written && !memcmp(bytes, latched, 5)) {
    return;
  }
  leds_written = 1;
  memcpy(latched, bytes, 5);

  GPIO_CRH(GPIOC) = 0x11111111;
  for (int i = 0; i < 5; i++) {
    GPIO_BRR(latch[i].port) = 1u << latch[i].pin;
    GPIO_BSRR(GPIOC) = ((uint32_t)bytes[i] << 8) | ((uint32_t)(uint8_t)~bytes[i] << 24);
    board_delay_us(1);
    GPIO_BSRR(latch[i].port) = 1u << latch[i].pin;  // latched on the rising edge
  }
  GPIO_CRH(GPIOC) = 0x88888888;
  GPIO_BSRR(GPIOC) = 0xFF00;
}

// flash

static void flash_wait(void) {
  while (FLASH_SR & 1) {
  }
  FLASH_SR = 0x34;  // clear done & error flags
}

// the only flash this firmware ever writes: its own storage, and the bootloader's update flag.
// Never the bootloader (0x08000000-0x08001FFF), so updating always works like stock.
static int writable(uint32_t address, uint32_t length) {
  if (address % 1024 || length > 1024) {
    return 0;
  }
  return address == UPDATE_FLAG_PAGE || (address >= BOARD_STORAGE_START && address < BOARD_STORAGE_END);
}

void board_flash_write_page(uint32_t address, const void* data, uint32_t length) {
  if (!writable(address, length)) {
    return;
  }
  const uint8_t* bytes = data;
  RCC_CR |= 1u << 0;  // the flash needs the internal clock on to erase and program
  while (!(RCC_CR & (1u << 1))) {
  }
  if (FLASH_CR & 0x80) {  // unlocking it again when it's not locked is a fault
    FLASH_KEYR = 0x45670123;
    FLASH_KEYR = 0xCDEF89AB;
  }
  FLASH_CR = 2;  // page erase
  FLASH_AR = address;
  FLASH_CR = 2 | 0x40;
  flash_wait();
  FLASH_CR = 1;  // program
  for (uint32_t i = 0; i < length; i += 2) {
    uint16_t half = bytes[i] | (i + 1 < length ? bytes[i + 1] << 8 : 0xFF00);
    *(volatile uint16_t*)(address + i) = half;
    flash_wait();
  }
  FLASH_CR = 0x80;  // lock
}

void board_restart(int to_bootloader) {
  irq_off();
  if (to_bootloader) {
    static uint8_t page[1024];
    memcpy(page, (const void*)UPDATE_FLAG_PAGE, sizeof(page));
    memcpy(page, update_flag, sizeof(update_flag));
    board_flash_write_page(UPDATE_FLAG_PAGE, page, sizeof(page));
  }
  GPIO_BRR(GPIOA) = 1u << 8;  // disconnect from USB, so the computer sees it go
  board_delay_us(50000);
  SCB_AIRCR = 0x05FA0004;
  for (;;) {
  }
}

// Light the first n pads red, without needing anything else set up: shows how far start-up got.
void board_stage(int n) {
  board_boot.stage = n;
#ifdef BOOT_STAGES
  RCC_APB2ENR |= (1u << 0) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5);
  AFIO_MAPR = (2u << 24) | (3u << 10);                                   // frees PA15 from JTAG
  GPIO_BSRR(GPIOB) = 1u << 2;                                            // PB2 high, as stock
  GPIO_CRL(GPIOB) = (GPIO_CRL(GPIOB) & ~(0xF0Fu << 8)) | (0x303u << 8);  // PB2, PB5
  GPIO_CRH(GPIOB) = (GPIO_CRH(GPIOB) & ~0xFu) | 0x3u;                    // PB8
  GPIO_CRH(GPIOA) = (GPIO_CRH(GPIOA) & ~0xF0000F00u) | 0x30000300u;      // PA10, PA15
  GPIO_CRL(GPIOD) = (GPIO_CRL(GPIOD) & ~(0xFu << 8)) | (0x3u << 8);      // PD2
  GPIO_CRH(GPIOC) = 0x33333333;                                          // PC8-15
  for (int i = 0; i < 5; i++) {
    uint8_t bits = 0xFF;  // 0 lights an LED
    for (int pad = i * 4; pad < i * 4 + 4 && i < 4; pad++) {
      if (pad < n) {
        bits &= ~(1u << ((pad % 4) * 2));
      }
    }
    GPIO_BRR(latch[i].port) = 1u << latch[i].pin;
    GPIO_BSRR(GPIOC) = ((uint32_t)bits << 8) | ((uint32_t)(uint8_t)~bits << 24);
    board_delay_us(1);
    GPIO_BSRR(latch[i].port) = 1u << latch[i].pin;
  }
  GPIO_CRH(GPIOC) = 0x88888888;  // back to the panel's columns, pulled up
  GPIO_BSRR(GPIOC) = 0xFF00;
#endif
}

void board_init(void) {
  clock_init();
  board_stage(6);
  gpio_init();
  board_stage(7);
  pads_init();
  board_stage(8);
  timers_init();
  board_stage(9);
  din_init();
  board_stage(10);
}
