// Vector table and reset handler. Arturia's bootloader (0x08000000-0x08001FFF) jumps here, to the
// start of the app at 0x08002000, so the vector table is the first thing in the image.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "stm32f103.h"

extern uint32_t _stack_top, _data_load, _data_start, _data_end, _bss_start, _bss_end;
extern int main(void);

void Reset_Handler(void);
void SysTick_Handler(void);
void TIM2_IRQHandler(void);
void USB_LP_IRQHandler(void);

static void Default_Handler(void) {
  for (;;) {
  }
}

__attribute__((section(".vectors"), used)) static void (*const vectors[16 + 43])(void) = {
    [0] = (void (*)(void))&_stack_top,
    [1] = Reset_Handler,
    [2] = Default_Handler,   // NMI
    [3] = Default_Handler,   // hard fault
    [4] = Default_Handler,   // memory fault
    [5] = Default_Handler,   // bus fault
    [6] = Default_Handler,   // usage fault
    [11] = Default_Handler,  // SVC
    [14] = Default_Handler,  // PendSV
    [15] = SysTick_Handler,
    [16 + IRQ_USB_LP] = USB_LP_IRQHandler,
    [16 + IRQ_TIM2] = TIM2_IRQHandler,
};

void Reset_Handler(void) {
  // the bootloader may have left interrupts on, with its own handlers
  irq_off();
  NVIC_ICER0 = 0xFFFFFFFF;
  SYST_CSR = 0;
  SCB_VTOR = (uint32_t)vectors;

  uint32_t* src = &_data_load;
  for (uint32_t* dst = &_data_start; dst < &_data_end;) {
    *dst++ = *src++;
  }
  for (uint32_t* dst = &_bss_start; dst < &_bss_end;) {
    *dst++ = 0;
  }
  irq_on();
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
