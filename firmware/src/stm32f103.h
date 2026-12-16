// The few STM32F103 registers this firmware uses (see RM0008)

#pragma once

#include <stdint.h>

#define REG(addr) (*(volatile uint32_t*)(addr))

// RCC
#define RCC_CR REG(0x40021000)
#define RCC_CFGR REG(0x40021004)
#define RCC_AHBENR REG(0x40021014)
#define RCC_APB2ENR REG(0x40021018)
#define RCC_APB1ENR REG(0x4002101C)
#define RCC_APB2RSTR REG(0x4002100C)
#define RCC_APB1RSTR REG(0x40021010)

// flash
#define FLASH_ACR REG(0x40022000)
#define FLASH_KEYR REG(0x40022004)
#define FLASH_SR REG(0x4002200C)
#define FLASH_CR REG(0x40022010)
#define FLASH_AR REG(0x40022014)

// GPIO, port is GPIOA..GPIOD
#define GPIOA 0x40010800
#define GPIOB 0x40010C00
#define GPIOC 0x40011000
#define GPIOD 0x40011400
#define GPIO_CRL(port) REG((port) + 0x00)
#define GPIO_CRH(port) REG((port) + 0x04)
#define GPIO_IDR(port) REG((port) + 0x08)
#define GPIO_ODR(port) REG((port) + 0x0C)
#define GPIO_BSRR(port) REG((port) + 0x10)
#define GPIO_BRR(port) REG((port) + 0x14)

#define AFIO_MAPR REG(0x40010004)

// timers
#define TIM2 0x40000000
#define TIM3 0x40000400
#define TIM_CR1(t) REG((t) + 0x00)
#define TIM_DIER(t) REG((t) + 0x0C)
#define TIM_SR(t) REG((t) + 0x10)
#define TIM_EGR(t) REG((t) + 0x14)
#define TIM_CCMR1(t) REG((t) + 0x18)
#define TIM_CCER(t) REG((t) + 0x20)
#define TIM_PSC(t) REG((t) + 0x28)
#define TIM_ARR(t) REG((t) + 0x2C)
#define TIM_CCR1(t) REG((t) + 0x34)
#define TIM_CCR2(t) REG((t) + 0x38)

// ADC1 and DMA1 channel 1
#define ADC1_SR REG(0x40012400)
#define ADC1_CR1 REG(0x40012404)
#define ADC1_CR2 REG(0x40012408)
#define ADC1_SMPR1 REG(0x4001240C)
#define ADC1_SMPR2 REG(0x40012410)
#define ADC1_SQR1 REG(0x4001242C)
#define ADC1_SQR2 REG(0x40012430)
#define ADC1_SQR3 REG(0x40012434)
#define ADC1_DR_ADDR 0x4001244C
#define DMA1_CCR1 REG(0x40020008)
#define DMA1_CNDTR1 REG(0x4002000C)
#define DMA1_CPAR1 REG(0x40020010)
#define DMA1_CMAR1 REG(0x40020014)

// USART1
#define USART1_SR REG(0x40013800)
#define USART1_DR REG(0x40013804)
#define USART1_BRR REG(0x40013808)
#define USART1_CR1 REG(0x4001380C)

// USB full-speed device, and its packet memory (16-bit words, 32-bit apart)
#define USB_EPR(n) REG(0x40005C00 + 4 * (n))
#define USB_CNTR REG(0x40005C40)
#define USB_ISTR REG(0x40005C44)
#define USB_DADDR REG(0x40005C4C)
#define USB_BTABLE REG(0x40005C50)
#define USB_PMA ((volatile uint32_t*)0x40006000)

// core
#define SYST_CSR REG(0xE000E010)
#define SYST_RVR REG(0xE000E014)
#define SYST_CVR REG(0xE000E018)
#define NVIC_ISER0 REG(0xE000E100)
#define NVIC_ICER0 REG(0xE000E180)
#define NVIC_ICER1 REG(0xE000E184)
#define NVIC_ICPR0 REG(0xE000E280)
#define NVIC_ICPR1 REG(0xE000E284)
#define SCB_ICSR REG(0xE000ED04)
#define SCB_VTOR REG(0xE000ED08)
#define SCB_CCR REG(0xE000ED14)
#define SCB_CFSR REG(0xE000ED28)
#define SCB_HFSR REG(0xE000ED2C)
#define SCB_MMFAR REG(0xE000ED34)
#define SCB_BFAR REG(0xE000ED38)
#define SCB_AIRCR REG(0xE000ED0C)

// interrupt numbers
#define IRQ_USB_LP 20
#define IRQ_TIM2 28

static inline void irq_off(void) { __asm volatile("cpsid i" ::: "memory"); }
static inline void irq_on(void) { __asm volatile("cpsie i" ::: "memory"); }
