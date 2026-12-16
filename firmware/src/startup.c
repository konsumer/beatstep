// Vector table and reset handler. Arturia's bootloader (0x08000000-0x08001FFF) jumps here, to the
// start of the app at 0x08002000, so the vector table is the first thing in the image.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "board.h"
#include "stm32f103.h"

extern uint32_t _stack_top, _data_load, _data_start, _data_end, _bss_start, _bss_end;
extern int main(void);

void Reset_Handler(void);
void SysTick_Handler(void);
void TIM2_IRQHandler(void);
void USB_LP_IRQHandler(void);

// A crash: keep what happened in flash, and restart into Arturia's bootloader, so it can be flashed again.
// frame is what the CPU saved: r0-r3, r12, lr, pc, psr.
__attribute__((used)) static void crash(const uint32_t* frame) {
  static BoardCrash c;
  c.magic = 0x48535243;
  c.pc = frame[6];
  c.lr = frame[5];
  c.psr = frame[7];
  c.cfsr = SCB_CFSR;
  c.hfsr = SCB_HFSR;
  c.mmfar = SCB_MMFAR;
  c.bfar = SCB_BFAR;
  c.icsr = SCB_ICSR;
  c.stage = board_boot.stage;
  board_flash_write_page(BOARD_CRASH_PAGE, &c, sizeof(c));
  board_restart(1);
}

__attribute__((naked)) static void Default_Handler(void) {
  __asm volatile(
      "tst lr, #4\n"
      "ite eq\n"
      "mrseq r0, msp\n"
      "mrsne r0, psp\n"
      "b crash\n");
}

// Unused interrupts go to Default_Handler, like a crash, rather than to address 0.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
__attribute__((section(".vectors"), used)) static void (*const vectors[16 + 43])(void) = {
    [2 ... 16 + 42] = Default_Handler,
    // Arturia's bootloader only starts an app whose first word is a stack pointer it likes: Arturia's own
    // (0x20001DB8) works, the top of RAM (0x20005000) doesn't. Reset_Handler sets the real one right away.
    [0] = (void (*)(void))0x20001DB8,
    [1] = Reset_Handler,
    [7 ... 10] = 0,  // reserved
    [13] = 0,        // reserved
    [15] = SysTick_Handler,
    [16 + IRQ_USB_LP] = USB_LP_IRQHandler,
    [16 + IRQ_TIM2] = TIM2_IRQHandler,
};
#pragma GCC diagnostic pop

static void reset(void);

// the vector table's stack pointer is only for the bootloader (see above): set the real one
__attribute__((naked)) void Reset_Handler(void) {
  __asm volatile(
      "ldr r0, =_stack_top\n"
      "mov sp, r0\n"
      "b reset\n");
}

__attribute__((used)) static void reset(void) {
  // the bootloader leaves its interrupts on, with its own handlers: they must not run any more
  irq_off();
  board_stage(1);
  SCB_CCR &= ~((1u << 3) | (1u << 4));  // don't trap unaligned access or dividing by 0, in case the bootloader does
  NVIC_ICER0 = 0xFFFFFFFF;
  NVIC_ICER1 = 0xFFFFFFFF;
  NVIC_ICPR0 = 0xFFFFFFFF;
  NVIC_ICPR1 = 0xFFFFFFFF;
  SYST_CSR = 0;
  board_stage(2);
  SCB_VTOR = (uint32_t)vectors;
  board_stage(3);

  uint32_t* src = &_data_load;
  for (uint32_t* dst = &_data_start; dst < &_data_end;) {
    *dst++ = *src++;
  }
  for (uint32_t* dst = &_bss_start; dst < &_bss_end;) {
    *dst++ = 0;
  }
  board_boot.magic = 0x544F4F42;
  board_stage(4);
  irq_on();
  board_stage(5);
  main();
  for (;;) {
  }
}

// the compiler may emit calls to these
void* memcpy(void* dst, const void* src, size_t n) {
  uint8_t* d = dst;
  const uint8_t* s = src;
  while (n--) {
    *d++ = *s++;
  }
  return dst;
}

void* memset(void* dst, int c, size_t n) {
  uint8_t* d = dst;
  while (n--) {
    *d++ = (uint8_t)c;
  }
  return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
  const uint8_t *x = a, *y = b;
  for (; n--; x++, y++) {
    if (*x != *y) {
      return *x - *y;
    }
  }
  return 0;
}

// struct copies call the ARM EABI versions
void __aeabi_memcpy(void* dst, const void* src, size_t n) { memcpy(dst, src, n); }
void __aeabi_memcpy4(void* dst, const void* src, size_t n) { memcpy(dst, src, n); }
void __aeabi_memclr(void* dst, size_t n) { memset(dst, 0, n); }
void __aeabi_memclr4(void* dst, size_t n) { memset(dst, 0, n); }
